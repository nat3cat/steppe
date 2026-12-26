// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/audition_player.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "app/audition_load.h"
#include "disk/disk_reader.h"
#include "disk/page_sources.h"
#include "supple/base/chars.h"
#include "supple/engine/media_cache.h"
#include "supple/engine/realtime.h"
#include "supple/model/objects.h"

namespace supple::engine {
namespace fs = std::filesystem;

namespace {
// Of a file, in memory before it plays and as long as it does, so that a slow disk
// has this long to bring what follows.
constexpr double kEntrySeconds = 2;

// The cap bounds the source audio and the resampled voice alike, so it
// counts at the higher of the source's and the device's rates (the
// resampler's round(n * device / source) frames stay within it).
std::int64_t auditionCap(std::int64_t maxFrames, double sourceRate, double deviceRate) {
    return static_cast<std::int64_t>(
        std::floor(static_cast<double>(std::max<std::int64_t>(0, maxFrames)) *
                   std::min(1.0, sourceRate / deviceRate)));
}

Error engineStopped() {
    return Error("engine.stopped", "the engine is not running", {}, "engine.start first");
}
}  // namespace

Result<std::shared_ptr<const AuditionVoice>> auditionVoice(audio::AudioData data, double rate,
                                                           bool loop) {
    if (data.channels.size() > 2) data.channels.resize(2);
    if (data.sampleRate != rate) {
        auto resampled = audio::resample(data, rate);
        if (!resampled) return std::move(resampled).error();
        data = std::move(*resampled);
    }
    auto voice = std::make_shared<AuditionVoice>();
    voice->loop = loop;
    if (!data.channels.empty()) voice->left = std::move(data.channels[0]);
    if (data.channels.size() > 1) voice->right = std::move(data.channels[1]);
    return std::shared_ptr<const AuditionVoice>(std::move(voice));
}

Result<std::shared_ptr<const AuditionVoice>> loadAudition(const AuditionFile& file,
                                                          const std::function<bool()>& stop) {
    auto stream = file.stream;
    if (!stream) {
        auto pages = detail::ListenPages::open(file.path);
        if (!pages) return std::move(pages).error();
        const double rate = (*pages)->sampleRate();
        const auto playable = [&](std::int64_t frames) {
            return static_cast<double>(frames) * std::max(1., file.rate / rate) <=
                   static_cast<double>(model::kMaxMediaFrames);
        };
        std::int64_t frames = file.frames;
        // A FLAC file made in a pipe does not say, and a damaged one may say anything.
        if (frames == 0 || !playable(frames)) {
            const auto counted = audio::decodeAudio(
                file.path, {.begin = [](double, int, std::int64_t) { return okStatus(); },
                            .frames = [](std::span<const float>) { return okStatus(); },
                            .stop = stop});
            if (!counted) return counted.error();
            frames = counted->frames;
        }
        if (!playable(frames))
            return Error("audition.file", file.path.string() + ": the file is too long to play", {},
                         "split it into shorter files");
        (*pages)->lasts(frames);
        const std::size_t channels = (*pages)->channels();
        std::unique_ptr<detail::PageSource> source = std::move(*pages);
        if (rate != file.rate) {
            auto resampled = std::make_unique<detail::ResampledPages>(std::move(source), channels,
                                                                      frames, rate, file.rate);
            frames = resampled->frames();
            source = std::move(resampled);
        }
        stream = std::make_shared<detail::DiskStream>(file.reader, std::move(source), channels,
                                                      frames, true);
    }
    const auto start = std::clamp<std::int64_t>(std::llround(file.start * file.rate), 0,
                                                std::max<std::int64_t>(stream->frames() - 1, 0));
    const auto entry = static_cast<std::int64_t>(kEntrySeconds * file.rate);
    auto voice = std::make_shared<AuditionVoice>();
    voice->stream = stream;
    voice->streamFrames = static_cast<std::size_t>(stream->frames());
    voice->start = static_cast<std::size_t>(start);
    voice->entry = std::make_shared<detail::DiskPins>();
    voice->entry->hold(stream, start, entry);
    while (!file.reader->waitFor([&] { return stream->ready(start, entry); },
                                 std::chrono::milliseconds(20)))
        if (stop()) return Error("audio.cancelled", "the read was cancelled");
    // What there is plays; service() says when it ended early.
    if (!stream->holds(start, 1)) return *stream->failure();
    return std::shared_ptr<const AuditionVoice>(std::move(voice));
}

Result<PreparedAudition> prepareAudition(audio::AudioData audio, double deviceRate,
                                         std::int64_t maxFrames, bool loop) {
    const auto usable = [](double rate) { return std::isfinite(rate) && rate > 0; };
    if (!usable(audio.sampleRate) || !usable(deviceRate))
        return Error("audition.audio", "the audio's or the device's sample rate is not usable", {},
                     "give positive, finite rates; the device's is the running engine's");
    // The callback reads both channels up to the first's length.
    const std::size_t frames = audio.frames();
    if (audio.channels.empty() ||
        std::any_of(audio.channels.begin(), audio.channels.end(),
                    [&](const auto& channel) { return channel.size() != frames; }))
        return Error("audition.audio", "the audio has no channels, or channels of unequal length",
                     {}, "give planar audio with the same frame count in each channel");
    const std::int64_t cap = auditionCap(maxFrames, audio.sampleRate, deviceRate);
    if (loop && (audio.truncated || static_cast<std::int64_t>(frames) > cap))
        return Error("audition.loop", "the audio is too long to loop: only its start would repeat",
                     {}, "play it once, or loop a shorter section");
    PreparedAudition out;
    out.deviceRate = deviceRate;
    out.info.sampleRate = audio.sampleRate;
    out.info.channels = static_cast<int>(audio.channels.size());
    out.info.truncated = static_cast<std::int64_t>(frames) > cap;
    if (out.info.truncated)
        for (auto& channel : audio.channels) channel.resize(static_cast<std::size_t>(cap));
    out.info.seconds = audio.seconds();
    auto voice = auditionVoice(std::move(audio), deviceRate, loop);
    if (!voice) return std::move(voice).error();
    out.voice = std::move(*voice);
    return out;
}

class AuditionPlayer::Loader : public AuditionLoadJob {
  public:
    using AuditionLoadJob::AuditionLoadJob;
};

AuditionPlayer::AuditionPlayer(const AppEnv& env, const MediaCache& media)
    : env_(env), media_(media) {}
AuditionPlayer::~AuditionPlayer() = default;

void AuditionPlayer::engineStarted(Engine& engine) { engine_ = &engine; }

void AuditionPlayer::engineStopping() {
    stop();
    engine_ = nullptr;
}

Result<AuditionInfo> AuditionPlayer::play(const fs::path& file, double start) {
    if (!engine_) return engineStopped();
    // Another place in the file heard last needs no second look, which for some
    // formats reads all of it.
    const auto stamp = FileStamp::of(file).value_or(FileStamp{});
    const bool again = heard_ && heard_->path == file && heard_->stamp == stamp;
    auto info = again ? Result<audio::FileInfo>(heard_->info) : audio::inspect(file);
    if (!info)
        return Error("audition.file", file.string() + ": " + info.error().message, "/path",
                     "give a WAV, AIFF, FLAC, MP3 or Ogg file: an absolute path, or a name in the "
                     "project's media folder");
    const double seconds = static_cast<double>(info->frames) / info->sampleRate;
    if (!(start >= 0) || (start > 0 && info->frames > 0 && start >= seconds))
        return Error("audition.start", "the file has no audio at the start asked for", "/start",
                     "give seconds from the start of the file, less than its length of " +
                         numberText(seconds) + " s");
    auto open = again ? stream_ : nullptr;
    stop();
    heard_ = Heard{file, stamp, *info};
    rate_ = engine_->config().sampleRate;
    info_.path = file.string();
    info_.sampleRate = info->sampleRate;
    info_.channels = info->channels;
    info_.seconds = seconds;
    start_ = start;
    if (!disk_) disk_ = media_.reader();
    if (!loader_) loader_ = std::make_unique<Loader>(env_.wake, loadAudition);
    if (open && open->failed()) open.reset();  // the disk may be back
    request_ = loader_->request({file, info->frames, start, rate_, disk_, std::move(open)});
    decoding_ = true;
    ++plays_;
    return info_;
}

Result<AuditionInfo> AuditionPlayer::play(const PreparedAudition& prepared, std::string label) {
    if (!engine_) return engineStopped();
    // The device it was resampled for (it may have restarted at another rate).
    const double deviceRate = engine_->config().sampleRate;
    if (!prepared.voice || prepared.deviceRate != deviceRate)
        return Error("audition.rate", "the audio was not prepared for the device's sample rate", {},
                     "prepare it again at the running engine's rate");
    stop();
    AuditionInfo info = prepared.info;
    info.path = std::move(label);
    rate_ = deviceRate;
    voice_ = engine_->audition(prepared.voice);
    if (voice_ != 0) info_ = info;  // 0: no frames, nothing plays
    ++plays_;
    return info;
}

void AuditionPlayer::stop() {
    ++serial_;
    if (loader_) loader_->cancel();
    request_ = 0;
    decoding_ = false;
    silence();
}

void AuditionPlayer::silence() {
    info_ = {};
    start_ = 0;
    stream_.reset();
    if (engine_ && voice_ != 0) engine_->audition(nullptr);
    voice_ = 0;
}

void AuditionPlayer::releaseFile() {
    if (!decoding_) return;  // the disk reader has the file
    stop();
    loader_->pause();
    loader_->resume();
}

void AuditionPlayer::moved(const fs::path& from, const fs::path& to) {
    if (heard_) detail::follow(heard_->path, from, to);
    if (fs::path path = info_.path; stream_ && detail::follow(path, from, to))
        info_.path = path.string();
}

void AuditionPlayer::service() {
    if (auto done = loader_ ? loader_->take() : std::nullopt;
        done && decoding_ && done->generation == request_) {
        decoding_ = false;
        if (!done->result) {
            unreadable(done->result.error());
            info_ = {};
            return;
        }
        // Only for the device it was opened for: a restart in between drops it.
        const auto& voice = *done->result;
        if (engine_ && engine_->config().sampleRate == rate_) {
            voice_ = engine_->audition(voice);
            stream_ = voice->stream;
            // What the file did not say, or not truly.
            const double seconds = static_cast<double>(voice->frames()) / rate_;
            if (heard_->info.frames == 0 || std::abs(seconds - info_.seconds) > 1) {
                info_.seconds = seconds;
                heard_->info.frames = std::llround(seconds * heard_->info.sampleRate);
            }
        }
        if (voice_ == 0) silence();  // or an empty file: nothing plays
        return;
    }
    if (voice_ == 0 || at()) return;
    // It has come to its end, and its file is let go of.
    if (const auto failure = stream_ ? stream_->failure() : std::nullopt) unreadable(*failure);
    silence();
}

void AuditionPlayer::unreadable(const Error& error) {
    env_.emit("audition.error",
              json::Value::object(
                  {{"path", info_.path}, {"code", error.code}, {"message", error.message}}));
}

std::optional<double> AuditionPlayer::at() const {
    if (!engine_ || voice_ == 0 || rate_ <= 0) return {};
    const AuditionState state = engine_->auditionState();
    if (state.serial == voice_) return static_cast<double>(state.position) / rate_;
    if (state.taken < voice_) return start_;  // published and not yet taken by the callback
    return {};
}

AuditionStatus AuditionPlayer::status() const {
    AuditionStatus s;
    s.decoding = decoding_;
    const auto playing = at();
    s.playing = s.decoding || playing;
    if (!s.playing) return s;
    s.path = info_.path;
    s.play = plays_;
    s.seconds = info_.seconds;
    s.position = playing.value_or(start_);
    if (playing && info_.scoreBeatAt) {
        const double beat = info_.scoreBeatAt(s.position);
        if (std::isfinite(beat) && beat >= 0) s.scoreBeat = beat;
    }
    return s;
}
}  // namespace supple::engine

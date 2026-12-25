// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/audition_player.h"
#include <algorithm>
#include <cmath>
#include "app/audition_load.h"
#include "supple/engine/realtime.h"

namespace supple::engine {
namespace fs = std::filesystem;

namespace {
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
    auto data = audio::readAudioHead(file.path,
                                     {.maxFrames = file.maxFrames, .maxChannels = 2, .stop = stop});
    if (!data) return std::move(data).error();
    if (data->sampleRate != file.rate && stop())
        return Error("audio.cancelled", "the read was cancelled");
    return auditionVoice(std::move(*data), file.rate);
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

AuditionPlayer::AuditionPlayer(const AppEnv& env) : env_(env) {}
AuditionPlayer::~AuditionPlayer() = default;

void AuditionPlayer::engineStarted(Engine& engine) { engine_ = &engine; }

void AuditionPlayer::engineStopping() {
    stop();
    engine_ = nullptr;
}

Result<AuditionInfo> AuditionPlayer::play(const fs::path& file) {
    if (!engine_) return engineStopped();
    auto inspected = audio::inspect(file);
    if (!inspected)
        return Error("audition.file", file.string() + ": " + inspected.error().message, "/path",
                     "give a WAV, AIFF, FLAC, MP3 or Ogg file: an absolute path, or a name in the "
                     "project's media folder");
    stop();
    rate_ = engine_->config().sampleRate;
    const std::int64_t cap =
        auditionCap(env_.options.auditionMaxFrames, inspected->sampleRate, rate_);
    info_.path = file.string();
    info_.sampleRate = inspected->sampleRate;
    info_.channels = inspected->channels;
    info_.truncated = inspected->frames > cap;
    info_.seconds = static_cast<double>(std::min(inspected->frames, cap)) / inspected->sampleRate;
    if (!loader_) loader_ = std::make_unique<Loader>(env_.wake, loadAudition);
    request_ = loader_->request({file, cap, rate_});
    decoding_ = true;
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
    return info;
}

void AuditionPlayer::stop() {
    ++serial_;
    if (loader_) loader_->cancel();
    request_ = 0;
    decoding_ = false;
    info_ = {};
    if (engine_ && voice_ != 0) engine_->audition(nullptr);
    voice_ = 0;
}

void AuditionPlayer::releaseFile() {
    if (!decoding_) return;  // a decoded voice is in memory
    stop();
    loader_->pause();
    loader_->resume();
}

void AuditionPlayer::service() {
    if (!loader_) return;
    auto done = loader_->take();
    if (!done || !decoding_ || done->generation != request_) return;
    decoding_ = false;
    if (!done->result) {
        const Error& error = done->result.error();
        env_.emit("audition.error",
                  json::Value::object(
                      {{"path", info_.path}, {"code", error.code}, {"message", error.message}}));
        info_ = {};
        return;
    }
    // Only for the device it was resampled for: a restart in between drops it.
    if (engine_ && engine_->config().sampleRate == rate_)
        voice_ = engine_->audition(std::move(*done->result));
    if (voice_ == 0) info_ = {};  // or an empty file: nothing plays
}

AuditionStatus AuditionPlayer::status() const {
    AuditionStatus s;
    s.decoding = decoding_;
    bool playing = false;
    std::int64_t position = 0;
    if (engine_ && voice_ != 0) {
        const AuditionState state = engine_->auditionState();
        // Published and not yet taken by the callback, or playing.
        playing = state.taken < voice_ || state.serial == voice_;
        if (state.serial == voice_) position = state.position;
    }
    s.playing = s.decoding || playing;
    if (!s.playing) return s;
    s.path = info_.path;
    s.seconds = info_.seconds;
    if (playing && rate_ > 0) s.position = static_cast<double>(position) / rate_;
    if (playing && info_.scoreBeatAt) {
        const double beat = info_.scoreBeatAt(s.position);
        if (std::isfinite(beat) && beat >= 0) s.scoreBeat = beat;
    }
    return s;
}
}  // namespace supple::engine

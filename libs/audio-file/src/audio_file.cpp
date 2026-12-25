// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/audio/audio_file.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "decoder.h"
#include "supple/base/files.h"

namespace supple::audio {

namespace fs = std::filesystem;

std::vector<const float*> AudioData::pointers() const {
    std::vector<const float*> p;
    for (const auto& c : channels) p.push_back(c.data());
    return p;
}

Container detect(std::span<const std::uint8_t> h) {
    auto is = [&](const char* tag, std::size_t at = 0) {
        const std::size_t n = std::strlen(tag);
        return h.size() >= at + n && std::memcmp(h.data() + at, tag, n) == 0;
    };
    if ((is("RIFF") || is("RF64") || is("BW64")) && is("WAVE", 8)) return Container::Wav;
    if (is("FORM") && (is("AIFF", 8) || is("AIFC", 8))) return Container::Aiff;
    if (is("fLaC")) return Container::Flac;
    if (is("OggS")) return Container::Vorbis;
    if (is("ID3")) return Container::Mp3;
    if (h.size() >= 2 && h[0] == 0xff && (h[1] & 0xe0) == 0xe0) return Container::Mp3;
    return Container::Unknown;
}

namespace {

// Tests: every whole-file decode (audio_file.h).
std::atomic<std::uint64_t> g_decodes{0};

}  // namespace

std::uint64_t decodeCountForTests() { return g_decodes.load(std::memory_order_relaxed); }
void resetDecodeCountForTests() { g_decodes.store(0, std::memory_order_relaxed); }

namespace {
// A run of interleaved frames, appended to planar channels (the first of them
// that `out` has).
void appendPlanar(std::vector<std::vector<float>>& out, const float* interleaved, std::size_t from,
                  std::size_t to, std::size_t channels) {
    for (std::size_t c = 0; c < out.size(); ++c)
        for (std::size_t i = from; i < to; ++i) out[c].push_back(interleaved[i * channels + c]);
}
auto namedBy(const fs::path& path) {
    return [name = pathToUtf8(path.filename())](Error e) {
        if (e.code != "audio.open") e.message = name + ": " + e.message;
        return e;
    };
}
// Frames decoded at a time.
constexpr std::uint64_t kChunk = 16384;

Error unreadable() {
    return Error("audio.read", "cannot read the file", {}, "check that the file is readable");
}

Result<DecodedAudio> decode(detail::Decoder& decoder, const DecodeSink& sink) {
    DecodedAudio out;
    out.sampleRate = decoder.rate;
    out.channels = static_cast<int>(decoder.channels);
    if (sink.begin)
        SUPPLE_TRY(
            sink.begin(out.sampleRate, out.channels, static_cast<std::int64_t>(decoder.declared)));
    const std::uint64_t step = decoder.step() ? decoder.step() : kChunk;
    std::vector<float> run(step * decoder.channels);
    for (;;) {
        if (sink.stop && sink.stop()) return Error("audio.cancelled", "the read was cancelled");
        const std::uint64_t got = decoder.read(step, run.data());
        if (got == 0) break;
        SUPPLE_TRY(sink.frames(std::span<const float>(run).first(got * decoder.channels)));
        out.frames += static_cast<std::int64_t>(got);
    }
    if (decoder.failed()) return unreadable();
    out.truncated = decoder.truncated ||
                    (decoder.container != Container::Flac && decoder.container != Container::Mp3 &&
                     static_cast<std::uint64_t>(out.frames) < decoder.declared);
    return out;
}

// All of it, planar.
Result<AudioData> decodeWhole(detail::Decoder& decoder) {
    AudioData out;
    auto decoded = decode(
        decoder, {.begin =
                      [&](double rate, int channels, std::int64_t) {
                          out.sampleRate = rate;
                          out.channels.resize(static_cast<std::size_t>(channels));
                          for (auto& channel : out.channels)
                              channel.reserve(static_cast<std::size_t>(decoder.likely()));
                          return okStatus();
                      },
                  .frames =
                      [&](std::span<const float> run) {
                          appendPlanar(out.channels, run.data(), 0,
                                       run.size() / out.channels.size(), out.channels.size());
                          return okStatus();
                      },
                  .stop = {}});
    if (!decoded) return std::move(decoded).error();
    out.truncated = decoded->truncated;
    return out;
}
}  // namespace

Result<DecodedAudio> decodeAudio(const fs::path& path, const DecodeSink& sink) {
    g_decodes.fetch_add(1, std::memory_order_relaxed);
    auto opened = detail::Decoder::open(path);
    if (!opened) return namedBy(path)(std::move(opened).error());
    // The sink's own errors are not about the file.
    std::optional<Error> refused;
    const auto kept = [&](Status status) {
        if (!status) refused = status.error();
        return status;
    };
    auto decoded =
        decode(**opened,
               {.begin =
                    [&](double rate, int channels, std::int64_t frames) {
                        return sink.begin ? kept(sink.begin(rate, channels, frames)) : okStatus();
                    },
                .frames = [&](std::span<const float> run) { return kept(sink.frames(run)); },
                .stop = sink.stop});
    if (refused) return std::move(*refused);
    if (!decoded) return namedBy(path)(std::move(decoded).error());
    return decoded;
}

Result<AudioData> readAudio(const fs::path& path) {
    g_decodes.fetch_add(1, std::memory_order_relaxed);
    auto opened = detail::Decoder::open(path);
    if (!opened) return namedBy(path)(std::move(opened).error());
    auto out = decodeWhole(**opened);
    return out ? std::move(out) : Result<AudioData>(namedBy(path)(std::move(out).error()));
}

Result<AudioData> readAudio(std::span<const std::uint8_t> bytes) {
    g_decodes.fetch_add(1, std::memory_order_relaxed);
    auto opened = detail::Decoder::open(bytes);
    if (!opened) return std::move(opened).error();
    return decodeWhole(**opened);
}

Result<AudioData> readAudioHead(const fs::path& path, const HeadOptions& options, bool* cut) {
    if (options.firstFrame < 0)
        return Error("audio.range", "the first frame to read must not be negative", {},
                     "pass 0 for the start of the file");
    g_decodes.fetch_add(1, std::memory_order_relaxed);
    const auto named = namedBy(path);
    auto opened = detail::Decoder::open(path);
    if (!opened) return named(std::move(opened).error());
    detail::Decoder& decoder = **opened;
    const std::size_t channels = decoder.channels;
    AudioData out;
    out.sampleRate = decoder.rate;
    out.channels.resize(
        std::min(channels, static_cast<std::size_t>(std::max(1, options.maxChannels))));
    const auto limit = static_cast<std::uint64_t>(std::max<std::int64_t>(0, options.maxFrames));
    const auto first = static_cast<std::uint64_t>(options.firstFrame);
    if (decoder.likely() > first)
        for (auto& channel : out.channels)
            channel.reserve(static_cast<std::size_t>(std::min(decoder.likely() - first, limit)));
    std::uint64_t skip = first;  // frames still to drop before the window
    bool ended = false;          // the decoder has no more frames
    bool spare = false;          // frames past the window were decoded with it
    if (decoder.fixedFrames && skip > 0) {
        ended = skip > decoder.declared;
        if (!ended && !decoder.seek(skip))
            return named(Error("audio.read", "cannot read the file"));
        skip = 0;
    }
    // A FLAC window is decoded from the start in the steps readAudio takes: its
    // own seek goes by the positions in the frame headers, but readAudio closes
    // the gap a damaged frame leaves (Decoder::step).
    const std::uint64_t step = decoder.step();
    std::vector<float> run(std::max(step, kChunk) * channels);
    std::uint64_t total = 0;
    while (!ended && (skip > 0 || total < limit)) {
        if (options.stop && options.stop())
            return named(Error("audio.cancelled", "the read was cancelled"));
        const std::uint64_t want = step ? step : std::min(kChunk, skip > 0 ? skip : limit - total);
        const std::uint64_t got = decoder.read(want, run.data());
        ended = step ? got == 0 : got < want;
        const std::uint64_t from = std::min(skip, got);
        const std::uint64_t to = from + std::min(got - from, limit - total);
        appendPlanar(out.channels, run.data(), from, to, channels);
        skip -= from;
        total += to - from;
        spare = to < got;
    }
    if (cut) *cut = !ended && total == limit && (spare || decoder.read(1, run.data()) == 1);
    return out;
}

FrameReader::FrameReader(std::unique_ptr<detail::Decoder> decoder) : decoder_(std::move(decoder)) {}
FrameReader::FrameReader(FrameReader&&) noexcept = default;
FrameReader& FrameReader::operator=(FrameReader&&) noexcept = default;
FrameReader::~FrameReader() = default;

Result<FrameReader> FrameReader::open(const fs::path& path) {
    const auto named = namedBy(path);
    auto opened = detail::Decoder::open(path);
    if (!opened) return named(std::move(opened).error());
    if (!(*opened)->fixedFrames)
        return named(Error("audio.sequential", "this format is read in order only", {},
                           "decode it from the start"));
    return FrameReader(std::move(*opened));
}
double FrameReader::sampleRate() const { return decoder_->rate; }
int FrameReader::channels() const { return static_cast<int>(decoder_->channels); }
std::int64_t FrameReader::frames() const { return static_cast<std::int64_t>(decoder_->declared); }
bool FrameReader::truncated() const { return decoder_->truncated; }
std::FILE* FrameReader::file() const { return decoder_->file(); }

Status FrameReader::read(std::int64_t first, std::size_t count, float* const* out) {
    if (first < 0 || first > frames() || count > static_cast<std::size_t>(frames() - first))
        return Error("audio.range", "the frames to read are not all in the file");
    if (count == 0) return okStatus();
    if (!decoder_->seek(static_cast<std::uint64_t>(first)))
        return Error("audio.read", "cannot read the file");
    const std::size_t channels = decoder_->channels;
    run_.resize(kChunk * channels);
    for (std::size_t at = 0; at < count;) {
        const std::size_t want = std::min<std::size_t>(kChunk, count - at);
        if (decoder_->read(want, run_.data()) != want)
            return Error("audio.read", "the file ended early", {},
                         "it was changed or its disk was removed");
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t i = 0; i < want; ++i) out[c][at + i] = run_[i * channels + c];
        at += want;
    }
    return okStatus();
}

}  // namespace supple::audio

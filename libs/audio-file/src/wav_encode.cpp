// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The WAV writer (audio_file.h): RIFF, or RF64 (EBU Tech 3306) past the 4 GiB a
// RIFF header can count.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "bytes.h"
#include "metadata.h"
#include "quantize.h"
#include "supple/audio/audio_store.h"
#include "supple/base/files.h"

namespace supple::audio {
namespace {

using Bytes = std::vector<std::uint8_t>;

std::uint32_t bytesPerSample(SampleFormat format) {
    return format == SampleFormat::Pcm16 ? 2 : format == SampleFormat::Pcm24 ? 3 : 4;
}

// `others`: every byte of the file but the audio and the plain header.
bool needs64(std::uint64_t dataBytes, std::uint64_t others, std::uint64_t limit = UINT32_MAX) {
    return others + 72 > limit || dataBytes > limit - 72 - others;
}

// Everything before the audio. `room` keeps the place of the 64-bit sizes, which
// are used only when the file needs them. `front` stands before the fmt chunk and
// `behind` bytes follow the audio.
Bytes header(std::uint64_t frames, std::uint32_t channels, std::uint32_t rate, SampleFormat format,
             bool room, const Bytes& front, std::uint64_t behind,
             std::uint64_t limit = UINT32_MAX) {
    const std::uint32_t bytesPer = bytesPerSample(format);
    const std::uint32_t frameBytes = channels * bytesPer;
    const std::uint64_t data = frames * frameBytes;
    const std::uint64_t others = front.size() + behind + data % 2;
    const bool rf64 = room && needs64(data, others, limit);
    Bytes h((room ? 80 : 44) + front.size());
    const std::uint64_t riff = h.size() - 8 + data + data % 2 + behind;
    const auto tag = [&](std::size_t at, const char* s) { std::memcpy(h.data() + at, s, 4); };
    const auto size = [&](std::size_t at, std::uint64_t v) {
        detail::put32(h.data() + at, rf64 ? UINT32_MAX : static_cast<std::uint32_t>(v));
    };
    tag(0, rf64 ? "RF64" : "RIFF");
    size(4, riff);
    tag(8, "WAVE");
    std::size_t at = 12;
    if (room) {
        tag(at, rf64 ? "ds64" : "JUNK");
        detail::put32(h.data() + at + 4, 28);
        if (rf64) {
            detail::put64(h.data() + at + 8, riff);
            detail::put64(h.data() + at + 16, data);
            detail::put64(h.data() + at + 24, frames);
        }
        at += 36;
    }
    std::copy(front.begin(), front.end(), h.begin() + static_cast<std::ptrdiff_t>(at));
    at += front.size();
    tag(at, "fmt ");
    std::uint8_t* fmt = h.data() + at + 4;
    detail::put32(fmt, 16);
    detail::put16(fmt + 4, format == SampleFormat::Float32 ? 3 : 1);
    detail::put16(fmt + 6, static_cast<std::uint16_t>(channels));
    detail::put32(fmt + 8, rate);
    detail::put32(fmt + 12, rate * frameBytes);
    detail::put16(fmt + 16, static_cast<std::uint16_t>(frameBytes));
    detail::put16(fmt + 18, static_cast<std::uint16_t>(8 * bytesPer));
    tag(at + 24, "data");
    size(at + 28, data);
    return h;
}

Status checkEncodable(double sampleRate, std::size_t channels) {
    if (channels == 0 || channels > 64)
        return Error("audio.encode", "WAV needs 1..64 channels", {},
                     "got " + std::to_string(channels));
    if (!std::isfinite(sampleRate) || sampleRate < 1 || sampleRate > 768000)
        return Error("audio.encode", "invalid sample rate", {}, "use 1 .. 768000 Hz");
    return okStatus();
}

// A file written but not certain to survive a power cut keeps its own code.
Status asWritten(Status status) {
    if (status || status.error().code != "file.write") return status;
    Error e = std::move(status).error();
    e.code = "audio.write";
    return e;
}

}  // namespace

Result<Bytes> wavHeader(std::uint64_t frames, std::uint32_t channels, std::uint32_t sampleRate,
                        SampleFormat format) {
    if (channels == 0 || channels > 64 || sampleRate == 0 || sampleRate > 768000)
        return Error("audio.encode", "invalid WAV channel count or sample rate");
    const std::uint64_t frameBytes = std::uint64_t{channels} * bytesPerSample(format);
    if (frames > (UINT64_MAX - 80) / frameBytes)
        return Error("audio.encode", "WAV size overflows 64 bits");
    const std::uint64_t data = frames * frameBytes;
    return header(frames, channels, sampleRate, format, needs64(data, data % 2), {}, 0);
}

WavEncoder::WavEncoder(ByteSink& to, WavOptions options, EncodeExtras extras,
                       std::uint64_t riffLimit)
    : to_(to), options_(options), extras_(std::move(extras)), riffLimit_(riffLimit) {}
WavEncoder::~WavEncoder() = default;

Status WavEncoder::begin(double sampleRate, std::size_t channels, std::int64_t atMost) {
    SUPPLE_TRY(checkEncodable(sampleRate, channels));
    channels_ = static_cast<std::uint32_t>(channels);
    rate_ = static_cast<std::uint32_t>(std::lround(sampleRate));
    quantize_ = std::make_unique<detail::Quantizer>(
        options_.format == SampleFormat::Pcm16 ? 16 : 24, options_.dither, extras_.shaped,
        options_.ditherSeed, channels);
    front_ = detail::wavFront(extras_.metadata);
    behind_ = detail::wavBehind(extras_.metadata);
    const std::uint64_t data =
        static_cast<std::uint64_t>(atMost) * channels * bytesPerSample(options_.format);
    room_ = needs64(data, front_.size() + behind_.size() + 1, riffLimit_);
    header_ = header(static_cast<std::uint64_t>(atMost), channels_, rate_, options_.format, room_,
                     front_, behind_.size(), riffLimit_);
    return to_.write(header_);
}

Status WavEncoder::write(const float* const* in, std::size_t count) {
    const std::size_t bytes = bytesPerSample(options_.format);
    run_.resize(count * channels_ * bytes);
    std::uint8_t* out = run_.data();
    for (std::size_t i = 0; i < count; ++i)
        for (std::size_t c = 0; c < channels_; ++c, out += bytes) {
            if (options_.format == SampleFormat::Float32) {
                std::memcpy(out, &in[c][i], sizeof(float));
                continue;
            }
            const auto q = (*quantize_)(in[c][i], c);
            for (std::size_t b = 0; b < bytes; ++b)
                out[b] = static_cast<std::uint8_t>(q >> (8 * b));
        }
    frames_ += count;
    return to_.write(run_);
}

Status WavEncoder::finish() {
    const std::uint64_t data = frames_ * channels_ * bytesPerSample(options_.format);
    if (!room_ && needs64(data, front_.size() + behind_.size() + data % 2, riffLimit_))
        return Error("audio.encode", "more audio than was announced");
    if (data % 2) SUPPLE_TRY(to_.write(std::array<std::uint8_t, 1>{0}));
    if (!behind_.empty()) SUPPLE_TRY(to_.write(behind_));
    const Bytes last = header(frames_, channels_, rate_, options_.format, room_, front_,
                              behind_.size(), riffLimit_);
    return last == header_ ? okStatus() : to_.patch(0, last);
}

Status encodeWav(FrameSource& source, ByteSink& to, const WavOptions& options,
                 const EncodeExtras& extras) {
    WavEncoder encoder(to, options, extras);
    SUPPLE_TRY(encoder.begin(source.sampleRate(), source.channels(), source.frames()));
    SUPPLE_TRY(forEachRun(
        source, [&](float* const* in, std::size_t count) { return encoder.write(in, count); }));
    return encoder.finish();
}

Result<Bytes> encodeWav(const AudioData& data, const WavOptions& options,
                        const EncodeExtras& extras) {
    SUPPLE_TRY(detail::checkLengths(data));
    HeldAudio source(data);
    ByteBuffer out;
    SUPPLE_TRY(encodeWav(source, out, options, extras));
    return std::move(out.bytes);
}

Status writeWav(const std::filesystem::path& path, FrameSource& source, const WavOptions& options,
                const EncodeExtras& extras) {
    // Refused before a file is made.
    SUPPLE_TRY(checkEncodable(source.sampleRate(), source.channels()));
    auto file = FileWriter::create(path);
    if (!file) return asWritten(std::move(file).error());
    SUPPLE_TRY(asWritten(encodeWav(source, *file, options, extras)));
    return asWritten(file->finish());
}

Status writeWav(const std::filesystem::path& path, const AudioData& data, const WavOptions& options,
                const EncodeExtras& extras) {
    SUPPLE_TRY(detail::checkLengths(data));
    HeldAudio source(data);
    return writeWav(path, source, options, extras);
}

}  // namespace supple::audio

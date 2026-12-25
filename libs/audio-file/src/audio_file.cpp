// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/audio/audio_file.h"

#include "supple/base/files.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <system_error>

#include "bytes.h"
#include "decoder.h"
#include "metadata.h"
#include "quantize.h"

#include "supple/base/rng.h"

#define DR_WAV_NO_STDIO
#define DR_FLAC_NO_STDIO
#define DR_MP3_NO_STDIO
#include "dr_flac.h"
#include "dr_mp3.h"
#include "dr_wav.h"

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
    if (is("fLaC")) return Container::Flac;
    if (is("ID3")) return Container::Mp3;
    if (h.size() >= 2 && h[0] == 0xff && (h[1] & 0xe0) == 0xe0) return Container::Mp3;
    return Container::Unknown;
}

namespace {

AudioData deinterleave(const float* interleaved, std::size_t frames, unsigned channels,
                       double rate) {
    AudioData out;
    out.sampleRate = rate;
    out.channels.assign(channels, std::vector<float>(frames));
    for (std::size_t i = 0; i < frames; ++i)
        for (unsigned c = 0; c < channels; ++c) out.channels[c][i] = interleaved[i * channels + c];
    return out;
}

Error decodeError(const char* what) {
    return Error("audio.decode", std::string("could not decode the ") + what + " data", {},
                 "the file may be truncated or use an unsupported variant");
}

// Tests: every whole-file decode (audio_file.h).
std::atomic<std::uint64_t> g_decodes{0};

}  // namespace

std::uint64_t decodeCountForTests() { return g_decodes.load(std::memory_order_relaxed); }
void resetDecodeCountForTests() { g_decodes.store(0, std::memory_order_relaxed); }

Result<AudioData> readAudio(std::span<const std::uint8_t> bytes) {
    g_decodes.fetch_add(1, std::memory_order_relaxed);
    switch (detect(bytes)) {
        case Container::Wav: {
            drwav wav;
            if (!drwav_init_memory(&wav, bytes.data(), bytes.size(), nullptr))
                return decodeError("WAV");
            const unsigned channels = wav.channels;
            const double rate = wav.sampleRate;
            // dr_wav clamps a data chunk that runs past the end of the file
            // (interrupted recordings are common); keep what is there but say so.
            // RIFF/RIFX store the declared size just before the data.
            bool truncated = false;
            if ((wav.container == drwav_container_riff || wav.container == drwav_container_rifx) &&
                wav.dataChunkDataPos >= 4 && wav.dataChunkDataPos <= bytes.size()) {
                const std::size_t at = static_cast<std::size_t>(wav.dataChunkDataPos) - 4;
                const bool be = wav.container == drwav_container_rifx;
                std::uint32_t declared = 0;
                for (int b = 0; b < 4; ++b)
                    declared |= std::uint32_t(bytes[at + static_cast<std::size_t>(be ? 3 - b : b)])
                                << (8 * b);
                truncated = declared != 0xFFFFFFFFu && wav.dataChunkDataPos + declared >
                                                           static_cast<drwav_uint64>(bytes.size());
            }
            // No encoding stores more than two frames per byte (4-bit ADPCM,
            // mono): anything larger is a lying header; this also bounds the allocation.
            if (channels == 0 ||
                wav.totalPCMFrameCount > 2 * static_cast<drwav_uint64>(bytes.size())) {
                drwav_uninit(&wav);
                return decodeError("WAV");
            }
            const std::size_t frames = static_cast<std::size_t>(wav.totalPCMFrameCount);
            std::vector<float> interleaved(frames * channels);
            const auto got = drwav_read_pcm_frames_f32(&wav, frames, interleaved.data());
            drwav_uninit(&wav);
            auto out =
                deinterleave(interleaved.data(), static_cast<std::size_t>(got), channels, rate);
            out.truncated = truncated || got < frames;
            return out;
        }
        case Container::Flac: {
            unsigned int channels = 0, rate = 0;
            drflac_uint64 frames = 0;
            float* data = drflac_open_memory_and_read_pcm_frames_f32(
                bytes.data(), bytes.size(), &channels, &rate, &frames, nullptr);
            if (!data) return decodeError("FLAC");
            auto out = deinterleave(data, static_cast<std::size_t>(frames), channels, rate);
            drflac_free(data, nullptr);
            return out;
        }
        case Container::Mp3: {
            drmp3_config config{};
            drmp3_uint64 frames = 0;
            float* data = drmp3_open_memory_and_read_pcm_frames_f32(bytes.data(), bytes.size(),
                                                                    &config, &frames, nullptr);
            if (!data) return decodeError("MP3");
            auto out = deinterleave(data, static_cast<std::size_t>(frames), config.channels,
                                    config.sampleRate);
            drmp3_free(data, nullptr);
            return out;
        }
        case Container::Unknown:
            break;
    }
    return Error("audio.format", "unrecognised audio format", {}, "supported: WAV, FLAC, MP3");
}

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
}  // namespace

Result<DecodedAudio> decodeAudio(const fs::path& path, const DecodeSink& sink) {
    g_decodes.fetch_add(1, std::memory_order_relaxed);
    const auto named = namedBy(path);
    auto opened = detail::Decoder::open(path);
    if (!opened) return named(std::move(opened).error());
    detail::Decoder& decoder = **opened;
    DecodedAudio out;
    out.sampleRate = decoder.rate;
    out.channels = static_cast<int>(decoder.channels);
    if (sink.begin)
        SUPPLE_TRY(
            sink.begin(out.sampleRate, out.channels, static_cast<std::int64_t>(decoder.declared)));
    const std::uint64_t step = decoder.step() ? decoder.step() : kChunk;
    std::vector<float> run(step * decoder.channels);
    for (;;) {
        if (sink.stop && sink.stop())
            return named(Error("audio.cancelled", "the read was cancelled"));
        const std::uint64_t got = decoder.read(step, run.data());
        if (got == 0) break;
        SUPPLE_TRY(sink.frames(std::span<const float>(run).first(got * decoder.channels)));
        out.frames += static_cast<std::int64_t>(got);
    }
    if (std::ferror(decoder.file()))
        return named(
            Error("audio.read", "cannot read the file", {}, "check that the file is readable"));
    out.truncated =
        decoder.truncated || (decoder.container == Container::Wav &&
                              static_cast<std::uint64_t>(out.frames) < decoder.declared);
    return out;
}

Result<AudioData> readAudio(const fs::path& path) {
    AudioData out;
    auto decoded = decodeAudio(
        path, {.begin =
                   [&](double rate, int channels, std::int64_t frames) {
                       out.sampleRate = rate;
                       out.channels.resize(static_cast<std::size_t>(channels));
                       for (auto& channel : out.channels)
                           channel.reserve(static_cast<std::size_t>(frames));
                       return okStatus();
                   },
               .frames =
                   [&](std::span<const float> run) {
                       appendPlanar(out.channels, run.data(), 0, run.size() / out.channels.size(),
                                    out.channels.size());
                       return okStatus();
                   }});
    if (!decoded) return std::move(decoded).error();
    out.truncated = decoded->truncated;
    return out;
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
    if (decoder.declared > first)
        for (auto& channel : out.channels)
            channel.reserve(static_cast<std::size_t>(std::min(decoder.declared - first, limit)));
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

namespace {

std::uint32_t bytesPerSample(SampleFormat format) {
    return format == SampleFormat::Pcm16 ? 2 : format == SampleFormat::Pcm24 ? 3 : 4;
}

// Audio as a WAV data chunk holds it, a run of frames at a time in order (the
// dither is one stream).
class SampleWriter {
  public:
    SampleWriter(const AudioData& data, const WavOptions& options, const EncodeExtras& extras)
        : data_(data),
          format_(options.format),
          bytes_(bytesPerSample(options.format)),
          quantize_(format_ == SampleFormat::Pcm16 ? 16 : 24, options.dither, extras.shaped,
                    options.ditherSeed, data.channelCount()) {}

    std::size_t frameBytes() const { return data_.channelCount() * bytes_; }
    void write(std::size_t start, std::size_t frames, std::uint8_t* out) {
        for (std::size_t i = start; i < start + frames; ++i)
            for (std::size_t c = 0; c < data_.channelCount(); ++c, out += bytes_) {
                const float sample = data_.channels[c][i];
                if (format_ == SampleFormat::Float32) {
                    std::memcpy(out, &sample, sizeof sample);
                    continue;
                }
                const auto q = quantize_(sample, c);
                for (std::size_t b = 0; b < bytes_; ++b)
                    out[b] = static_cast<std::uint8_t>(q >> (8 * b));
            }
    }

  private:
    const AudioData& data_;
    SampleFormat format_;
    std::size_t bytes_;
    detail::Quantizer quantize_;
};

Status checkEncodable(const AudioData& data) {
    const std::size_t channels = data.channelCount();
    if (channels == 0 || channels > 64)
        return Error("audio.encode", "WAV needs 1..64 channels", {},
                     "got " + std::to_string(channels));
    for (const auto& c : data.channels)
        if (c.size() != data.frames())
            return Error("audio.encode", "channels have different lengths");
    if (!std::isfinite(data.sampleRate) || data.sampleRate < 1 || data.sampleRate > 768000)
        return Error("audio.encode", "invalid sample rate", {}, "use 1 .. 768000 Hz");
    return okStatus();
}

}  // namespace

Result<std::vector<std::uint8_t>> wavHeader(std::uint64_t frames, std::uint32_t channels,
                                            std::uint32_t sampleRate, SampleFormat sampleFormat) {
    if (channels == 0 || channels > 64 || sampleRate == 0 || sampleRate > 768000)
        return Error("audio.encode", "invalid WAV channel count or sample rate");
    const std::uint32_t bytesPer = bytesPerSample(sampleFormat);
    const std::uint64_t frameBytes = std::uint64_t(channels) * bytesPer;
    if (frames > (UINT64_MAX - 80) / frameBytes)
        return Error("audio.encode", "WAV size overflows 64 bits");
    const std::uint64_t dataBytes = frames * frameBytes;
    const bool rf64 = dataBytes > UINT32_MAX - 72;
    std::vector<std::uint8_t> h(rf64 ? 80 : 44);
    auto tag = [&](std::size_t at, const char* s) { std::memcpy(h.data() + at, s, 4); };
    auto put16 = [&](std::size_t at, std::uint16_t x) { detail::put16(h.data() + at, x); };
    auto put32 = [&](std::size_t at, std::uint32_t x) { detail::put32(h.data() + at, x); };
    auto put64 = [&](std::size_t at, std::uint64_t x) { detail::put64(h.data() + at, x); };
    tag(0, rf64 ? "RF64" : "RIFF");
    put32(4, rf64 ? UINT32_MAX : static_cast<std::uint32_t>(dataBytes + 36));
    tag(8, "WAVE");
    std::size_t fmt = 12;
    if (rf64) {
        tag(12, "ds64");
        put32(16, 28);
        put64(20, dataBytes + 72);
        put64(28, dataBytes);
        put64(36, frames);
        put32(44, 0);
        fmt = 48;
    }
    tag(fmt, "fmt ");
    put32(fmt + 4, 16);
    put16(fmt + 8, sampleFormat == SampleFormat::Float32 ? 3 : 1);
    put16(fmt + 10, static_cast<std::uint16_t>(channels));
    put32(fmt + 12, sampleRate);
    put32(fmt + 16, sampleRate * static_cast<std::uint32_t>(frameBytes));
    put16(fmt + 20, static_cast<std::uint16_t>(frameBytes));
    put16(fmt + 22, static_cast<std::uint16_t>(8 * bytesPer));
    tag(fmt + 24, "data");
    put32(fmt + 28, rf64 ? UINT32_MAX : static_cast<std::uint32_t>(dataBytes));
    return h;
}

Result<std::vector<std::uint8_t>> encodeWav(const AudioData& data, const WavOptions& options,
                                            const EncodeExtras& extras) {
    SUPPLE_TRY(checkEncodable(data));
    const bool isFloat = options.format == SampleFormat::Float32;
    drwav_data_format format{};
    format.container = drwav_container_riff;
    format.format = isFloat ? DR_WAVE_FORMAT_IEEE_FLOAT : DR_WAVE_FORMAT_PCM;
    format.channels = static_cast<drwav_uint32>(data.channelCount());
    format.sampleRate = static_cast<drwav_uint32>(std::lround(data.sampleRate));
    format.bitsPerSample = 8 * bytesPerSample(options.format);
    SampleWriter samples(data, options, extras);
    std::vector<std::uint8_t> payload(data.frames() * samples.frameBytes());
    samples.write(0, data.frames(), payload.data());
    drwav wav;
    void* mem = nullptr;
    size_t size = 0;
    if (!drwav_init_memory_write(&wav, &mem, &size, &format, nullptr))
        return Error("audio.encode", "WAV writer failed");
    const auto written = drwav_write_raw(&wav, payload.size(), payload.data());
    drwav_uninit(&wav);
    if (written != payload.size()) {
        drwav_free(mem, nullptr);
        return Error("audio.encode", "WAV writer wrote fewer bytes than expected");
    }
    std::vector<std::uint8_t> out(static_cast<std::uint8_t*>(mem),
                                  static_cast<std::uint8_t*>(mem) + size);
    drwav_free(mem, nullptr);
    return detail::wavWithMetadata(std::move(out), extras.metadata);
}

namespace {
// A file written but not certain to survive a power cut keeps its own code.
Status asWritten(Status status) {
    if (status || status.error().code == "file.sync_published") return status;
    Error e = std::move(status).error();
    e.code = "audio.write";
    return e;
}

// A file past the 4 GiB a RIFF header can give, written in blocks: RF64,
// without metadata.
Status writeLargeWav(const fs::path& path, const AudioData& data, const WavOptions& options,
                     const EncodeExtras& extras) {
    SUPPLE_TRY(checkEncodable(data));
    auto header =
        wavHeader(data.frames(), static_cast<std::uint32_t>(data.channelCount()),
                  static_cast<std::uint32_t>(std::lround(data.sampleRate)), options.format);
    if (!header) return std::move(header).error();
    std::error_code ec;
    fs::create_directories(path.has_parent_path() ? path.parent_path() : fs::path("."), ec);
    if (ec) return Error("audio.write", "cannot create render directory");
    fs::path temporary = path;
    temporary += "." + uniqueFileTag() + ".tmp";
    std::FILE* file = openRegular(temporary, FileOpen::Create, ec);
    if (!file)
        return Error("audio.write", "cannot create temporary WAV file", {},
                     "check that the directory is writable and has free space");
    bool good = std::fwrite(header->data(), 1, header->size(), file) == header->size();
    constexpr std::size_t kBlock = 4096;
    SampleWriter samples(data, options, extras);
    std::vector<std::uint8_t> block(kBlock * samples.frameBytes());
    for (std::size_t start = 0; good && start < data.frames(); start += kBlock) {
        const std::size_t count = std::min(kBlock, data.frames() - start);
        samples.write(start, count, block.data());
        const std::size_t bytes = count * samples.frameBytes();
        good = std::fwrite(block.data(), 1, bytes, file) == bytes;
    }
    good = syncFileStream(file) && good;
    good = std::fclose(file) == 0 && good;
    const Status written = good
                               ? publishFile(temporary, path)
                               : Status(Error("file.write", "cannot write " + pathToUtf8(temporary),
                                              {}, "check free disk space and permissions"));
    if (!written) fs::remove(temporary, ec);
    return asWritten(written);
}
}  // namespace

Status writeWav(const fs::path& path, const AudioData& data, const WavOptions& options,
                const EncodeExtras& extras) {
    const std::size_t channels = data.channelCount();
    if (channels && data.frames() > (UINT32_MAX - 72) / (channels * bytesPerSample(options.format)))
        return writeLargeWav(path, data, options, extras);
    auto bytes = encodeWav(data, options, extras);
    if (!bytes) return std::move(bytes).error();
    return asWritten(writeFileAtomic(path, *bytes));
}

}  // namespace supple::audio

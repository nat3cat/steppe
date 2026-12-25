// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "decoder.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>

#include "bytes.h"
#include "supple/base/files.h"

#define DR_WAV_NO_STDIO
#define DR_FLAC_NO_STDIO
#define DR_MP3_NO_STDIO
#include "dr_flac.h"
#include "dr_mp3.h"
#include "dr_wav.h"
#define OV_EXCLUDE_STATIC_CALLBACKS
#include "vorbis/vorbisfile.h"

namespace supple::audio::detail {

namespace {

struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, Close>;

// What is decoded: a file, or bytes that are held.
struct Input {
    File file;
    std::span<const std::uint8_t> bytes;
    std::uint64_t size = 0;
    std::int64_t at = 0;  // in `bytes`

    std::size_t read(void* out, std::size_t count) {
        if (file) return std::fread(out, 1, count, file.get());
        const std::size_t n = std::min(count, bytes.size() - static_cast<std::size_t>(at));
        if (n) std::memcpy(out, bytes.data() + at, n);
        at += static_cast<std::int64_t>(n);
        return n;
    }
    bool seek(std::int64_t offset, int from) {
        if (file) return seekStream(file.get(), offset, from);
        const auto end = static_cast<std::int64_t>(bytes.size());
        const std::int64_t to = offset + (from == SEEK_SET ? 0 : from == SEEK_CUR ? at : end);
        if (to < 0 || to > end) return false;
        at = to;
        return true;
    }
    std::int64_t tell() const { return file ? streamPosition(file.get()) : at; }
};

// It as dr_wav, dr_flac and dr_mp3 read it through their callbacks.
std::size_t readBytes(void* input, void* out, std::size_t bytes) {
    return static_cast<Input*>(input)->read(out, bytes);
}
template <class Origin, Origin Set, Origin Current>
std::uint32_t seekBytes(void* input, int offset, Origin origin) {
    const int from = origin == Set ? SEEK_SET : origin == Current ? SEEK_CUR : SEEK_END;
    return static_cast<Input*>(input)->seek(offset, from) ? 1u : 0u;
}
template <class Position>
std::uint32_t tellBytes(void* input, Position* at) {
    const std::int64_t position = static_cast<Input*>(input)->tell();
    if (position < 0) return 0u;
    *at = position;
    return 1u;
}

Error decodeError(const char* what) {
    return Error("audio.decode", std::string("could not decode the ") + what + " data", {},
                 "the file may be truncated or use an unsupported variant");
}

// WAV in its containers, and AIFF.
class WavDecoder final : public Decoder {
  public:
    explicit WavDecoder(Input input) : input_(std::move(input)) {}
    ~WavDecoder() override {
        if (open_) drwav_uninit(&wav_);
    }
    bool open() {
        open_ = drwav_init(&wav_, &readBytes,
                           &seekBytes<drwav_seek_origin, DRWAV_SEEK_SET, DRWAV_SEEK_CUR>,
                           &tellBytes<drwav_int64>, &input_, nullptr) == DRWAV_TRUE;
        if (!open_ || wav_.channels == 0) return false;
        channels = wav_.channels;
        rate = wav_.sampleRate;
        declared = wav_.totalPCMFrameCount;
        bitsPerSample = wav_.bitsPerSample;
        floatSamples = wav_.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT;
        fixedFrames = wav_.translatedFormatTag != DR_WAVE_FORMAT_ADPCM &&
                      wav_.translatedFormatTag != DR_WAVE_FORMAT_DVI_ADPCM;
        if (fixedFrames) {
            // As dr_wav counts them (drwav_get_bytes_per_pcm_frame).
            frameBytes_ = wav_.bitsPerSample % 8 == 0
                              ? std::uint64_t{wav_.bitsPerSample} * wav_.fmt.channels / 8
                              : wav_.fmt.blockAlign;
            if (frameBytes_ == 0) return false;
        }
        if (wav_.container == drwav_container_aiff ? !measureAiff() : !measureWav()) return false;
        return input_.seek(static_cast<std::int64_t>(wav_.dataChunkDataPos), SEEK_SET);
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        return drwav_read_pcm_frames_f32(&wav_, frames, out);
    }
    // dr_wav's own seek trusts a "fact" count that disagrees with the data, and
    // reads by the bytes it has left; both are set here from the frame.
    bool seek(std::uint64_t frame) override {
        if (!fixedFrames || frame > declared ||
            !input_.seek(static_cast<std::int64_t>(wav_.dataChunkDataPos + frame * frameBytes_),
                         SEEK_SET))
            return false;
        wav_.readCursorInPCMFrames = frame;
        wav_.bytesRemaining = (dataFrames_ - frame) * frameBytes_;
        return true;
    }
    std::FILE* file() const override { return input_.file.get(); }

  private:
    bool measureWav() {
        if (declared > 2 * input_.size) return false;
        // dr_wav cuts a data chunk that runs past the end of the file. RIFF
        // stores the declared size just before the data.
        const bool big = wav_.container == drwav_container_rifx;
        if ((wav_.container == drwav_container_riff || big) && wav_.dataChunkDataPos >= 4) {
            std::array<std::uint8_t, 4> size{};
            if (!input_.seek(static_cast<std::int64_t>(wav_.dataChunkDataPos) - 4, SEEK_SET) ||
                input_.read(size.data(), size.size()) != size.size())
                return false;
            if (big) std::reverse(size.begin(), size.end());
            const std::uint32_t bytes = get32(size.data());
            truncated = bytes != UINT32_MAX && wav_.dataChunkDataPos + bytes > input_.size;
            endless_ = bytes == UINT32_MAX;
        }
        if (!fixedFrames) return true;
        // A "fact" chunk may name another count than the data holds.
        dataFrames_ = wav_.dataChunkDataSize / frameBytes_;
        // Written to a pipe: the size was not known, and the data runs to
        // the end of the file. dr_wav finds that end only below 4 GiB.
        if (endless_ && wav_.dataChunkDataPos + UINT32_MAX < input_.size) {
            dataFrames_ = (input_.size - wav_.dataChunkDataPos) / frameBytes_;
            wav_.totalPCMFrameCount = dataFrames_;
            wav_.bytesRemaining = wav_.dataChunkDataSize = dataFrames_ * frameBytes_;
            declared = dataFrames_;
        }
        truncated = truncated || declared > dataFrames_;
        declared = std::min(declared, dataFrames_);
        return true;
    }
    // AIFF counts its frames in one chunk and has them in another. dr_wav goes
    // by the count and does not look whether they are there.
    bool measureAiff() {
        if (!fixedFrames) return false;
        // dr_wav takes 8 bits as signed samples here, and turns the sign of companded ones over.
        if (wav_.translatedFormatTag == DR_WAVE_FORMAT_ALAW ||
            wav_.translatedFormatTag == DR_WAVE_FORMAT_MULAW)
            wav_.aiff.isUnsigned = DRWAV_TRUE;
        const std::uint64_t at = wav_.dataChunkDataPos;
        std::uint64_t held = input_.size > at ? input_.size - at : 0;
        // The size of the audio's chunk, which dr_wav rounds: "SSND", the size, and
        // two fields in front of the audio unless it is moved further in.
        std::array<std::uint8_t, 16> head{};
        if (at >= head.size() && input_.seek(static_cast<std::int64_t>(at - 16), SEEK_SET) &&
            input_.read(head.data(), head.size()) == head.size() &&
            std::memcmp(head.data(), "SSND", 4) == 0) {
            std::reverse(head.begin() + 4, head.begin() + 8);
            const std::uint64_t size = get32(head.data() + 4);
            const std::uint64_t audio = size > 8 ? size - 8 : 0;
            held = std::min(held, audio);
            // Samples fill whole bytes, whatever their size in bits, which dr_wav
            // rounds up right only for some.
            if (wav_.bitsPerSample % 8 != 0 && declared > 0) {
                const std::uint64_t bytes = audio / declared / channels;
                if (bytes < 1 || bytes > 4) return false;
                wav_.bitsPerSample = static_cast<drwav_uint16>(8 * bytes);
                frameBytes_ = bytes * channels;
            }
        }
        dataFrames_ = held / frameBytes_;
        truncated = declared > dataFrames_;
        declared = dataFrames_ = std::min(declared, dataFrames_);
        wav_.totalPCMFrameCount = declared;
        wav_.bytesRemaining = wav_.dataChunkDataSize = declared * frameBytes_;
        return true;
    }

    Input input_;
    drwav wav_{};
    bool open_ = false, endless_ = false;
    std::uint64_t frameBytes_ = 0, dataFrames_ = 0;
};

class FlacDecoder final : public Decoder {
  public:
    explicit FlacDecoder(Input input) : input_(std::move(input)) {}
    ~FlacDecoder() override {
        if (flac_) drflac_close(flac_);
    }
    bool open() {
        flac_ = drflac_open(&readBytes,
                            &seekBytes<drflac_seek_origin, DRFLAC_SEEK_SET, DRFLAC_SEEK_CUR>,
                            &tellBytes<drflac_int64>, &input_, nullptr);
        if (!flac_ || flac_->channels == 0) return false;
        channels = flac_->channels;
        rate = flac_->sampleRate;
        declared = flac_->totalPCMFrameCount;
        return true;
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        return drflac_read_pcm_frames_f32(flac_, frames, out);
    }
    std::FILE* file() const override { return input_.file.get(); }

  private:
    Input input_;
    drflac* flac_ = nullptr;
};

class Mp3Decoder final : public Decoder {
  public:
    explicit Mp3Decoder(Input input) : input_(std::move(input)) {}
    ~Mp3Decoder() override {
        if (open_) drmp3_uninit(&mp3_);
    }
    bool open() {
        open_ = drmp3_init(&mp3_, &readBytes,
                           &seekBytes<drmp3_seek_origin, DRMP3_SEEK_SET, DRMP3_SEEK_CUR>,
                           &tellBytes<drmp3_int64>, nullptr, &input_, nullptr) == DRMP3_TRUE;
        if (!open_ || mp3_.channels == 0) return false;
        channels = mp3_.channels;
        rate = mp3_.sampleRate;
        return true;
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        return drmp3_read_pcm_frames_f32(&mp3_, frames, out);
    }
    std::FILE* file() const override { return input_.file.get(); }

  private:
    Input input_;
    drmp3 mp3_{};
    bool open_ = false;
};

// Ogg Vorbis. Every stream of a chained file must have the first one's shape.
class VorbisDecoder final : public Decoder {
  public:
    explicit VorbisDecoder(Input input) : input_(std::move(input)) {}
    ~VorbisDecoder() override {
        if (open_) ov_clear(&vorbis_);
    }
    bool open() {
        ov_callbacks callbacks{
            [](void* out, std::size_t size, std::size_t count, void* input) -> std::size_t {
                return size ? static_cast<Input*>(input)->read(out, size * count) / size : 0;
            },
            [](void* input, ogg_int64_t offset, int from) {
                return static_cast<Input*>(input)->seek(offset, from) ? 0 : -1;
            },
            nullptr,
            [](void* input) { return static_cast<long>(static_cast<Input*>(input)->tell()); }};
        // Once to learn the length, for which vorbisfile seeks. It keeps positions
        // in a `long`, which on Windows ends at 2 GiB; a longer file does not say.
        if (input_.size <= static_cast<std::uint64_t>(std::numeric_limits<long>::max())) {
            OggVorbis_File whole{};
            if (ov_open_callbacks(&input_, &whole, nullptr, 0, callbacks) != 0) return false;
            bool alike = true;
            for (int i = 0; i < ov_streams(&whole); ++i) {
                const vorbis_info* info = ov_info(&whole, i);
                alike = alike && info && matches(*info);
            }
            // The count is the author's word. A packet gives at most 4096 frames and
            // takes at least a byte; past that it is taken as not said.
            if (const auto total = ov_pcm_total(&whole, -1);
                total > 0 && static_cast<std::uint64_t>(total) / 4096 <= input_.size)
                declared = static_cast<std::uint64_t>(total);
            ov_clear(&whole);
            if (!alike || !input_.seek(0, SEEK_SET)) return false;
        }
        // Then to read it in order: after seeks of its own it starts a chained file
        // of short streams at a later one, and leaves out what precedes a damaged page.
        callbacks.seek_func = nullptr;
        callbacks.tell_func = nullptr;
        open_ = ov_open_callbacks(&input_, &vorbis_, nullptr, 0, callbacks) == 0;
        const vorbis_info* info = open_ ? ov_info(&vorbis_, -1) : nullptr;
        return info && matches(*info);
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        std::uint64_t done = 0;
        while (done < frames) {
            float** pcm = nullptr;
            int stream = 0;
            const auto want = static_cast<int>(std::min<std::uint64_t>(frames - done, 4096));
            const long got = ov_read_float(&vorbis_, &pcm, want, &stream);
            if (got == OV_HOLE) {  // a damaged page: go on after it
                truncated = true;
                continue;
            }
            if (got <= 0) {
                truncated = truncated || got < 0;
                break;
            }
            if (const vorbis_info* now = ov_info(&vorbis_, -1); !now || !matches(*now)) {
                truncated = true;
                break;
            }
            for (long i = 0; i < got; ++i)
                for (unsigned c = 0; c < channels; ++c) *out++ = pcm[order(c)][i];
            done += static_cast<std::uint64_t>(got);
        }
        return done;
    }
    std::FILE* file() const override { return input_.file.get(); }

  private:
    // Vorbis puts the centre between left and right and the low frequencies last;
    // a WAV starts with left, right, centre, low.
    unsigned order(unsigned channel) const {
        static constexpr std::array<std::array<std::uint8_t, 8>, 9> kOrder{
            {{},
             {0},
             {0, 1},
             {0, 2, 1},
             {0, 1, 2, 3},
             {0, 2, 1, 3, 4},
             {0, 2, 1, 5, 3, 4},
             {0, 2, 1, 6, 5, 3, 4},
             {0, 2, 1, 7, 5, 6, 3, 4}}};
        return channels < kOrder.size() ? kOrder[channels][channel] : channel;
    }
    // The first stream's shape is the file's.
    bool matches(const vorbis_info& info) {
        if (channels == 0 && info.channels > 0 && info.rate > 0) {
            channels = static_cast<unsigned>(info.channels);
            rate = static_cast<double>(info.rate);
        }
        return channels != 0 && info.channels == static_cast<int>(channels) &&
               static_cast<double>(info.rate) == rate;
    }

    Input input_;
    OggVorbis_File vorbis_{};
    bool open_ = false;
};

template <class Kind>
Result<std::unique_ptr<Decoder>> opened(Input input, Container container, const char* name) {
    const std::uint64_t bytes = input.size;
    auto decoder = std::make_unique<Kind>(std::move(input));
    if (!decoder->open()) return decodeError(name);
    decoder->bytes = bytes;
    decoder->container = container;
    return std::unique_ptr<Decoder>(std::move(decoder));
}

Result<std::unique_ptr<Decoder>> openInput(Input input) {
    std::array<std::uint8_t, 16> head{};
    const std::size_t got = input.read(head.data(), head.size());
    if (!input.seek(0, SEEK_SET)) return Error("audio.read", "cannot read the file");
    switch (const Container container = detect(std::span(head).first(got))) {
        case Container::Wav:
            return opened<WavDecoder>(std::move(input), container, "WAV");
        case Container::Aiff:
            return opened<WavDecoder>(std::move(input), container, "AIFF");
        case Container::Flac:
            return opened<FlacDecoder>(std::move(input), container, "FLAC");
        case Container::Mp3:
            return opened<Mp3Decoder>(std::move(input), container, "MP3");
        case Container::Vorbis:
            return opened<VorbisDecoder>(std::move(input), container, "Ogg Vorbis");
        case Container::Unknown:
            break;
    }
    return Error("audio.format", "unrecognised audio format", {},
                 "supported: WAV, AIFF, FLAC, MP3, Ogg Vorbis");
}

}  // namespace

Result<std::unique_ptr<Decoder>> Decoder::open(const std::filesystem::path& path) {
    std::error_code why;
    Input input{File(openRegular(path, FileOpen::ReadLinked, why)), {}, 0, 0};
    if (!input.file)
        return Error("audio.open", "cannot open " + pathToUtf8(path), {}, "check the path");
    const std::int64_t size = streamSize(input.file.get());
    if (size < 0) return Error("audio.read", "cannot read the file");
    input.size = static_cast<std::uint64_t>(size);
    return openInput(std::move(input));
}

Result<std::unique_ptr<Decoder>> Decoder::open(std::span<const std::uint8_t> bytes) {
    return openInput(Input{nullptr, bytes, bytes.size(), 0});
}

}  // namespace supple::audio::detail

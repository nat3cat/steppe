// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "decoder.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

#include "bytes.h"
#include "supple/base/files.h"

#define DR_WAV_NO_STDIO
#define DR_FLAC_NO_STDIO
#define DR_MP3_NO_STDIO
#include "dr_flac.h"
#include "dr_mp3.h"
#include "dr_wav.h"

namespace supple::audio::detail {

namespace {

struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, Close>;

// The file as dr_wav, dr_flac and dr_mp3 read it through their callbacks.
std::size_t readBytes(void* file, void* out, std::size_t bytes) {
    return std::fread(out, 1, bytes, static_cast<std::FILE*>(file));
}
template <class Origin, Origin Set, Origin Current>
std::uint32_t seekBytes(void* file, int offset, Origin origin) {
    const int from = origin == Set ? SEEK_SET : origin == Current ? SEEK_CUR : SEEK_END;
    return seekStream(static_cast<std::FILE*>(file), offset, from) ? 1u : 0u;
}
template <class Position>
std::uint32_t tellBytes(void* file, Position* at) {
    const std::int64_t position = streamPosition(static_cast<std::FILE*>(file));
    if (position < 0) return 0u;
    *at = position;
    return 1u;
}

Error decodeError(const char* what) {
    return Error("audio.decode", std::string("could not decode the ") + what + " data", {},
                 "the file may be truncated or use an unsupported variant");
}

class WavDecoder final : public Decoder {
  public:
    explicit WavDecoder(File file) : file_(std::move(file)) {}
    ~WavDecoder() override {
        if (open_) drwav_uninit(&wav_);
    }
    bool open(std::uint64_t fileBytes) {
        open_ = drwav_init(&wav_, &readBytes,
                           &seekBytes<drwav_seek_origin, DRWAV_SEEK_SET, DRWAV_SEEK_CUR>,
                           &tellBytes<drwav_int64>, file_.get(), nullptr) == DRWAV_TRUE;
        if (!open_ || wav_.channels == 0 || wav_.totalPCMFrameCount > 2 * fileBytes) return false;
        channels = wav_.channels;
        rate = wav_.sampleRate;
        declared = wav_.totalPCMFrameCount;
        // dr_wav cuts a data chunk that runs past the end of the file. RIFF
        // stores the declared size just before the data.
        const bool big = wav_.container == drwav_container_rifx;
        if ((wav_.container == drwav_container_riff || big) && wav_.dataChunkDataPos >= 4) {
            std::array<std::uint8_t, 4> size{};
            if (!seekStream(file_.get(), static_cast<std::int64_t>(wav_.dataChunkDataPos) - 4,
                            SEEK_SET) ||
                std::fread(size.data(), 1, size.size(), file_.get()) != size.size())
                return false;
            if (big) std::reverse(size.begin(), size.end());
            const std::uint32_t bytes = get32(size.data());
            truncated = bytes != UINT32_MAX && wav_.dataChunkDataPos + bytes > fileBytes;
            endless_ = bytes == UINT32_MAX;
        }
        fixedFrames = wav_.translatedFormatTag != DR_WAVE_FORMAT_ADPCM &&
                      wav_.translatedFormatTag != DR_WAVE_FORMAT_DVI_ADPCM;
        if (fixedFrames) {
            // As dr_wav counts them (drwav_get_bytes_per_pcm_frame).
            frameBytes_ = wav_.bitsPerSample % 8 == 0
                              ? std::uint64_t{wav_.bitsPerSample} * wav_.fmt.channels / 8
                              : wav_.fmt.blockAlign;
            if (frameBytes_ == 0) return false;
            // A "fact" chunk may name another count than the data holds.
            dataFrames_ = wav_.dataChunkDataSize / frameBytes_;
            // Written to a pipe: the size was not known, and the data runs to
            // the end of the file. dr_wav finds that end only below 4 GiB.
            if (endless_ && wav_.dataChunkDataPos + UINT32_MAX < fileBytes) {
                dataFrames_ = (fileBytes - wav_.dataChunkDataPos) / frameBytes_;
                wav_.totalPCMFrameCount = dataFrames_;
                wav_.bytesRemaining = wav_.dataChunkDataSize = dataFrames_ * frameBytes_;
                declared = dataFrames_;
            }
            truncated = truncated || declared > dataFrames_;
            declared = std::min(declared, dataFrames_);
        }
        return seekStream(file_.get(), static_cast<std::int64_t>(wav_.dataChunkDataPos), SEEK_SET);
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        return drwav_read_pcm_frames_f32(&wav_, frames, out);
    }
    // dr_wav's own seek trusts a "fact" count that disagrees with the data, and
    // reads by the bytes it has left; both are set here from the frame.
    bool seek(std::uint64_t frame) override {
        if (!fixedFrames || frame > declared ||
            !seekStream(file_.get(),
                        static_cast<std::int64_t>(wav_.dataChunkDataPos + frame * frameBytes_),
                        SEEK_SET))
            return false;
        wav_.readCursorInPCMFrames = frame;
        wav_.bytesRemaining = (dataFrames_ - frame) * frameBytes_;
        return true;
    }
    std::FILE* file() const override { return file_.get(); }

  private:
    File file_;
    drwav wav_{};
    bool open_ = false, endless_ = false;
    std::uint64_t frameBytes_ = 0, dataFrames_ = 0;
};

class FlacDecoder final : public Decoder {
  public:
    explicit FlacDecoder(File file) : file_(std::move(file)) {}
    ~FlacDecoder() override {
        if (flac_) drflac_close(flac_);
    }
    bool open(std::uint64_t fileBytes) {
        flac_ = drflac_open(&readBytes,
                            &seekBytes<drflac_seek_origin, DRFLAC_SEEK_SET, DRFLAC_SEEK_CUR>,
                            &tellBytes<drflac_int64>, file_.get(), nullptr);
        if (!flac_ || flac_->channels == 0) return false;
        channels = flac_->channels;
        rate = flac_->sampleRate;
        declared = std::min<std::uint64_t>(flac_->totalPCMFrameCount, 2 * fileBytes);
        return true;
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        return drflac_read_pcm_frames_f32(flac_, frames, out);
    }
    std::FILE* file() const override { return file_.get(); }

  private:
    File file_;
    drflac* flac_ = nullptr;
};

class Mp3Decoder final : public Decoder {
  public:
    explicit Mp3Decoder(File file) : file_(std::move(file)) {}
    ~Mp3Decoder() override {
        if (open_) drmp3_uninit(&mp3_);
    }
    bool open(std::uint64_t) {
        open_ = drmp3_init(&mp3_, &readBytes,
                           &seekBytes<drmp3_seek_origin, DRMP3_SEEK_SET, DRMP3_SEEK_CUR>,
                           &tellBytes<drmp3_int64>, nullptr, file_.get(), nullptr) == DRMP3_TRUE;
        if (!open_ || mp3_.channels == 0) return false;
        channels = mp3_.channels;
        rate = mp3_.sampleRate;
        return true;
    }
    std::uint64_t read(std::uint64_t frames, float* out) override {
        return drmp3_read_pcm_frames_f32(&mp3_, frames, out);
    }
    std::FILE* file() const override { return file_.get(); }

  private:
    File file_;
    drmp3 mp3_{};
    bool open_ = false;
};

template <class Kind>
Result<std::unique_ptr<Decoder>> opened(File file, std::uint64_t bytes, Container container,
                                        const char* name) {
    auto decoder = std::make_unique<Kind>(std::move(file));
    if (!decoder->open(bytes)) return decodeError(name);
    decoder->container = container;
    return std::unique_ptr<Decoder>(std::move(decoder));
}

}  // namespace

Result<std::unique_ptr<Decoder>> Decoder::open(const std::filesystem::path& path) {
    std::error_code why;
    File file(openRegular(path, FileOpen::ReadLinked, why));
    if (!file) return Error("audio.open", "cannot open " + pathToUtf8(path), {}, "check the path");
    std::array<std::uint8_t, 16> head{};
    const std::size_t got = std::fread(head.data(), 1, head.size(), file.get());
    const std::int64_t size = streamSize(file.get());
    if (size < 0 || !seekStream(file.get(), 0, SEEK_SET))
        return Error("audio.read", "cannot read the file");
    const auto bytes = static_cast<std::uint64_t>(size);
    switch (const Container container = detect(std::span(head).first(got))) {
        case Container::Wav:
            return opened<WavDecoder>(std::move(file), bytes, container, "WAV");
        case Container::Flac:
            return opened<FlacDecoder>(std::move(file), bytes, container, "FLAC");
        case Container::Mp3:
            return opened<Mp3Decoder>(std::move(file), bytes, container, "MP3");
        case Container::Unknown:
            break;
    }
    return Error("audio.format", "unrecognised audio format", {}, "supported: WAV, FLAC, MP3");
}

}  // namespace supple::audio::detail

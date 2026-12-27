// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio file I/O (docs/specs/core-analysis.md#sound-files). Main/I-O threads only.
//
// Reading: WAV (PCM 8/16/24/32, float 32/64, RF64/BW64), AIFF and AIFC (PCM,
// float, companded), FLAC, MP3 and Ogg Vorbis, detected by content (not
// extension), decoded to planar float at the file's own rate.
// Writing: RIFF WAV or RF64 beyond 4 GiB as 16/24-bit PCM with seeded TPDF
// dither, or 32-bit float; AIFF and FLAC at 16 or 24 bits. Every encoder takes
// its audio a run of frames at a time and gives the file's bytes as it goes, so
// neither is held; the ones that take AudioData are the same encoders.
// Writes are atomic (temporary file + rename, see writeFileAtomic). PCM
// encoding maps NaN to 0 and clamps infinities to full scale; float32 stores
// samples unchanged. A WAV or AIFF whose data is shorter than its header
// declares decodes to the audio present with AudioData::truncated set.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "supple/base/frames.h"
#include "supple/base/result.h"

namespace supple {
class ByteSink;
}

namespace supple::audio {

namespace detail {
class Decoder;
class Quantizer;
}  // namespace detail

struct AudioData {
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> channels;  // planar; all the same length
    // Set by readAudio when the file holds less audio than its header declares
    // (e.g. an interrupted recording): the audio is what was there.
    bool truncated = false;

    std::size_t channelCount() const { return channels.size(); }
    std::size_t frames() const { return channels.empty() ? 0 : channels.front().size(); }
    double seconds() const {
        return sampleRate > 0 ? static_cast<double>(frames()) / sampleRate : 0.0;
    }
    // Pointers for APIs that take `const float* const*`.
    std::vector<const float*> pointers() const;
};

enum class Container { Wav, Aiff, Flac, Mp3, Vorbis, Unknown };
Container detect(std::span<const std::uint8_t> head);  // from the first bytes

// What a file's header says, without decoding it: the media model's
// MediaSource needs exactly this (rate, channels, frames). The container is
// detected by content, like readAudio. `truncated` mirrors AudioData: the data
// chunk holds less audio than it declares. Error codes: "audio.open",
// "audio.read", "audio.format".
struct FileInfo {
    Container container = Container::Unknown;
    double sampleRate = 0;
    int channels = 0;
    std::int64_t frames = 0;
    bool truncated = false;
    // WAV and AIFF only (0/false otherwise): the stored sample size and whether
    // the samples are IEEE float rather than integer PCM.
    int bitsPerSample = 0;
    bool floatSamples = false;
    // When a broadcast WAV was recorded, if its bext chunk says so: the frames from midnight to
    // its first. Recorders and other programs write 0 where they don't know, which is none here.
    std::optional<std::uint64_t> timeReference = {};
};
Result<FileInfo> inspect(const std::filesystem::path& path);

Result<AudioData> resample(const AudioData& data, double targetRate);
// The same, a run at a time, for a sound of any length.
Status resample(FrameSource& source, double targetRate, FrameSink& to);

Result<AudioData> readAudio(const std::filesystem::path& path);
Result<AudioData> readAudio(std::span<const std::uint8_t> bytes);

// The start of a file, decoded as readAudio decodes it, reading the file a
// chunk at a time and only as far as that takes: at most `maxFrames` of its
// first `maxChannels` channels (the rest are decoded and dropped), so memory
// is bounded however long or wide the file is. `stop` (optional) is asked
// between chunks; true ends the read with "audio.cancelled". `cut`, when
// given, says whether the file holds more frames after the last one returned.
//
// `firstFrame` moves that window into the file: the result is readAudio's
// frames [firstFrame, firstFrame + maxFrames), sample for sample, in every
// format. At or past the end it holds no frames (its channels are empty) and
// nothing is cut; a negative one is "audio.range". PCM, float and companded
// WAV and AIFF seek there. The other formats are decoded from the start, the
// frames before the window dropped a chunk at a time (so memory stays bounded
// and `stop` is still asked): their time grows with `firstFrame`.
struct HeadOptions {
    std::int64_t maxFrames = std::numeric_limits<std::int64_t>::max();
    int maxChannels = 64;
    std::function<bool()> stop;
    std::int64_t firstFrame = 0;
};
Result<AudioData> readAudioHead(const std::filesystem::path& path, const HeadOptions& options,
                                bool* cut = nullptr);

// A whole file as readAudio decodes it, sample for sample, handed over a run of
// frames at a time, so that neither the file nor its audio is held.
struct DecodeSink {
    // Before the first run: the rate, the channels and the frames to expect
    // (0: the file does not say; a damaged one may give fewer).
    std::function<Status(double sampleRate, int channels, std::int64_t frames)> begin;
    std::function<Status(std::span<const float> interleaved)> frames;
    std::function<bool()> stop;  // asked between runs; true ends it: "audio.cancelled"
};
struct DecodedAudio {
    double sampleRate = 0;
    int channels = 0;
    std::int64_t frames = 0;  // that were handed over
    bool truncated = false;   // as AudioData
};
// An error of the sink's ends it and is returned.
Result<DecodedAudio> decodeAudio(const std::filesystem::path& path, const DecodeSink& sink);

// Any frames of a file whose frames all have one size (WAV and AIFF with PCM,
// float or companded samples), as readAudio decodes them, sample for sample. It holds the
// file open, so a file renamed or deleted meanwhile reads on. One thread at a time.
class FrameReader {
  public:
    // As readAudio, and "audio.sequential" for a format that has to be decoded
    // from its start (FLAC, MP3, Ogg Vorbis, ADPCM WAV): decodeAudio.
    static Result<FrameReader> open(const std::filesystem::path& path);
    FrameReader(FrameReader&&) noexcept;
    FrameReader& operator=(FrameReader&&) noexcept;
    ~FrameReader();

    double sampleRate() const;
    int channels() const;
    std::int64_t frames() const;
    bool truncated() const;
    std::FILE* file() const;  // to tell whether it was changed (fileIdentity)

    // Frames [first, first + count) into `out`, one pointer per channel.
    // "audio.range" outside the file; "audio.read" when it no longer has them.
    Status read(std::int64_t first, std::size_t count, float* const* out);

  private:
    explicit FrameReader(std::unique_ptr<detail::Decoder> decoder);
    std::unique_ptr<detail::Decoder> decoder_;
    std::vector<float> run_;
};

// Any frames of a file of any format, for listening to it. A distant one is found
// by the format's own index, not by decoding what lies before it. The samples are
// readAudio's, except in a damaged file, whose frames the two may count differently.
// It holds the file open. One thread at a time.
class SeekReader {
  public:
    // Its first `maxChannels` channels. A distant frame can take a pass over the whole
    // file to find. Another thread ends that by setting `stop`, which outlives the
    // reader: read() then answers "audio.cancelled", and the reader is of no more use.
    static Result<SeekReader> open(const std::filesystem::path& path, int maxChannels = 64,
                                   const std::atomic<bool>* stop = nullptr);
    SeekReader(SeekReader&&) noexcept;
    SeekReader& operator=(SeekReader&&) noexcept;
    ~SeekReader();

    double sampleRate() const;
    int channels() const { return channels_; }

    // Frames [first, first + count) into `out`, one pointer per channel; silence
    // from the end of the file on, which inspect() knows. "audio.read" when the
    // disk fails.
    Status read(std::int64_t first, std::size_t count, float* const* out);
    // Where the audio ended, once a read has come to it.
    std::optional<std::int64_t> end() const;

  private:
    SeekReader(std::unique_ptr<detail::Decoder> decoder, int channels,
               const std::atomic<bool>* stop);
    std::int64_t heldTo() const;
    Status decodeTo(std::int64_t end, std::int64_t from);

    std::unique_ptr<detail::Decoder> decoder_;
    int channels_;
    const std::atomic<bool>* stop_;
    // What was decoded last, interleaved: the next read may begin a little before
    // the last one ended.
    std::vector<float> held_;
    std::int64_t from_ = 0;  // its first frame
    bool ended_ = false;
};

// Tests: how many files have been decoded, by readAudio, readAudioHead or
// decodeAudio. The media model must read a file's header — inspect() — never
// decode it to learn metadata.
std::uint64_t decodeCountForTests();
void resetDecodeCountForTests();

// What a written file says about itself besides audio (render metadata). Empty members are not
// written. WAV: a LIST INFO chunk (title, artist, album, date, genre, comment, track, software), an
// optional BWF bext chunk (version 2) and cue points with labels (regions
// as labelled text with a length); AIFF: NAME, AUTH, ANNO and MARK chunks;
// FLAC: a Vorbis comment block and a PICTURE block. Nothing reads the clock.
struct FileTags {
    std::string title, artist, album, date, genre, comment, isrc, trackNumber, software;
    std::vector<std::uint8_t> picture;  // PNG or JPEG
    std::string pictureMime;            // "image/png" or "image/jpeg"
    bool empty() const {
        return title.empty() && artist.empty() && album.empty() && date.empty() && genre.empty() &&
               comment.empty() && isrc.empty() && trackNumber.empty() && software.empty() &&
               picture.empty();
    }
};
// The tags as Vorbis comment fields (TITLE, ARTIST, …, ENCODER), for FLAC
// and Ogg Vorbis, and the picture as a FLAC PICTURE block body (front
// cover), which Ogg Vorbis carries base64-encoded as METADATA_BLOCK_PICTURE.
std::vector<std::pair<std::string, std::string>> vorbisComments(const FileTags& tags);
std::vector<std::uint8_t> pictureBlock(const FileTags& tags);
struct CuePoint {
    std::uint64_t frame = 0;   // from the start of the file
    std::uint64_t length = 0;  // frames; 0 for a marker, else a region
    std::string name;
};
// EBU Tech 3285 v2. Loudness members are in the spec's units (LUFS, LU, dB)
// and written as hundredths; absent ones are written as 0x7FFF ("not set").
struct Bext {
    std::string description, originator, originatorReference, date;  // date YYYY-MM-DD
    std::uint64_t timeReference = 0;                                 // samples since midnight
    std::optional<double> loudness, loudnessRange, maxTruePeak, maxMomentary, maxShortTerm;
    std::string codingHistory;
};
struct FileMetadata {
    FileTags tags;
    std::optional<Bext> bext;    // WAV only
    std::vector<CuePoint> cues;  // WAV and AIFF
    bool empty() const { return tags.empty() && !bext && cues.empty(); }
};

enum class SampleFormat { Pcm16, Pcm24, Float32 };
// That are written: a track's most, twice, for the print of one that something also takes before
// its effects.
inline constexpr std::uint32_t kMaxWavChannels = 256;
struct WavOptions {
    SampleFormat format = SampleFormat::Float32;
    bool dither = true;            // TPDF dither for PCM formats
    std::uint64_t ditherSeed = 0;  // deterministic
};
// What the render writers add to WavOptions/FlacOptions: noise-shaped TPDF
// dither (implies dither) and metadata.
struct EncodeExtras {
    bool shaped = false;
    FileMetadata metadata;
};

// Builds a canonical RIFF or RF64 header for the given payload size. RF64
// includes ds64 with the 64-bit sizes and sample count; no audio allocation.
Result<std::vector<std::uint8_t>> wavHeader(std::uint64_t frames, std::uint32_t channels,
                                            std::uint32_t sampleRate, SampleFormat format);

// A WAV from audio whose length is known only at its end: begin, write, finish,
// each once and in that order (write as often as it takes). The header is RIFF
// when `atMost` frames fit it; else it keeps room for the 64-bit sizes (a JUNK
// chunk), and finish() makes the file RF64 if it became that long.
class WavEncoder final : public FrameSink {
  public:
    // `riffLimit`: tests, for the bytes a RIFF header can count.
    explicit WavEncoder(ByteSink& to, WavOptions options = {}, EncodeExtras extras = {},
                        std::uint64_t riffLimit = UINT32_MAX);
    ~WavEncoder() override;
    Status begin(double sampleRate, std::size_t channels, std::int64_t atMost) override;
    Status write(const float* const* in, std::size_t count) override;
    Status finish();

  private:
    ByteSink& to_;
    WavOptions options_;
    EncodeExtras extras_;
    std::unique_ptr<detail::Quantizer> quantize_;
    std::uint32_t channels_ = 0, rate_ = 0;
    std::uint64_t frames_ = 0, riffLimit_;
    bool room_ = false;
    std::vector<std::uint8_t> front_, behind_, header_, run_;
};
Status encodeWav(FrameSource& source, ByteSink& to, const WavOptions& options = {},
                 const EncodeExtras& extras = {});
Result<std::vector<std::uint8_t>> encodeWav(const AudioData& data, const WavOptions& options = {},
                                            const EncodeExtras& extras = {});
Status writeWav(const std::filesystem::path& path, FrameSource& source,
                const WavOptions& options = {}, const EncodeExtras& extras = {});
Status writeWav(const std::filesystem::path& path, const AudioData& data,
                const WavOptions& options = {}, const EncodeExtras& extras = {});

// FLAC (an original encoder: fixed predictors, Rice coding, stereo
// decorrelation, MD5 in STREAMINFO). 16- or 24-bit, quantized and dithered
// exactly as encodeWav does for the same options, so the two decode alike.
struct FlacOptions {
    int bitsPerSample = 24;  // 16 or 24
    bool dither = true;
    std::uint64_t ditherSeed = 0;
    int blockSize = 4096;
};
// extras.metadata.tags become a Vorbis comment block and a PICTURE block.
Status encodeFlac(FrameSource& source, ByteSink& to, const FlacOptions& options = {},
                  const EncodeExtras& extras = {});
Result<std::vector<std::uint8_t>> encodeFlac(const AudioData& data, const FlacOptions& options = {},
                                             const EncodeExtras& extras = {});
Status writeFlac(const std::filesystem::path& path, const AudioData& data,
                 const FlacOptions& options = {});

// AIFF (an original writer): big-endian 16- or 24-bit PCM, quantized and
// dithered exactly as encodeWav does for the same options; markers from
// metadata.cues (a region marks its start), title/artist/comment as NAME,
// AUTH and ANNO chunks.
struct AiffOptions {
    int bitsPerSample = 24;  // 16 or 24
    bool dither = true;
    bool shaped = false;
    std::uint64_t ditherSeed = 0;
    FileMetadata metadata;
};
// "audio.encode" past the 4 GiB an AIFF can count.
Status encodeAiff(FrameSource& source, ByteSink& to, const AiffOptions& options = {});
Result<std::vector<std::uint8_t>> encodeAiff(const AudioData& data,
                                             const AiffOptions& options = {});

}  // namespace supple::audio

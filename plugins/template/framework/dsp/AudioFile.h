// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Audio files: WAV (and RF64, W64), AIFF and FLAC in, through David Reid's
// dr_wav and dr_flac (MIT-0): decoded whole and resampled to the session's
// rate, or read a little at a time (AudioReader). A path may be a factory
// reference ("factory:pad.flac", core/Files.h): the product's own file, read
// from the binary.
//
// All of it reads files and allocates: the main thread or a worker, never
// the audio thread. A file property marked .audioFile() (core/PropertyDef.h)
// gets all this from the framework, and its processor the decoded audio.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace supple::dsp {

// Decoded audio, one vector per channel.
struct AudioData {
    double sampleRate = 0.0;
    std::vector<std::vector<float>> channel;

    int channels() const { return static_cast<int>(channel.size()); }
    size_t frames() const { return channel.empty() ? 0 : channel[0].size(); }
    double seconds() const { return sampleRate > 0.0 ? static_cast<double>(frames()) / sampleRate : 0.0; }
    // Each channel's first sample, for Convolution::prepare and the like.
    std::vector<const float*> data() const {
        std::vector<const float*> p;
        for (const auto& c : channel) p.push_back(c.data());
        return p;
    }
};

// The extensions the decoder reads, for a file dialog or a drop.
inline constexpr const char* kAudioFileExtensions[] = {"wav", "wave", "aif", "aiff", "aifc", "flac", "rf64", "w64"};

// Decodes a whole file, or its first `maxSeconds` when that is above zero:
// the rest of a longer one is never read. False, with a reason in `error`,
// when it cannot: missing, unreadable, or a format it does not know.
bool loadAudioFile(const std::string& path, AudioData& out, std::string* error = nullptr, double maxSeconds = 0.0);

// 32-bit float WAV, for tests and exports. False, with a reason in `error`,
// when the file cannot be made or the disk does not take all of it (full,
// over quota): a buffered write's failure shows only when the header is
// finished and the file closed, and those are checked too.
bool saveWavFile(const std::string& path, const AudioData& audio, std::string* error = nullptr);

// The same audio at another rate: windowed sinc, flat to 0.45 of the lower
// rate and 100 dB down past its Nyquist. Returns a copy when the rates match.
AudioData resample(const AudioData& in, double sampleRate);

// A decoder read a little at a time. Non-finite float samples become zero.
class AudioReader {
  public:
    AudioReader();
    ~AudioReader();
    AudioReader(const AudioReader&) = delete;
    AudioReader& operator=(const AudioReader&) = delete;

    bool open(const std::string& path, std::string* error = nullptr);
    void close();
    bool isOpen() const;
    int channels() const;
    double sampleRate() const;
    uint64_t frames() const;
    // Up to `frames` interleaved frames; how many it read (0 at the end).
    size_t read(float* interleaved, size_t frames);

  private:
    struct Decoder;
    std::unique_ptr<Decoder> decoder_;
};

}  // namespace supple::dsp

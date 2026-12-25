// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render processing chain (render.md Chain, ADR-0055): seamless loop
// fold, mono fold, normalization, true-peak limit, trim; then, per output,
// resample, dither and encode; then the delivery checks. Offline only
// (model/worker threads); deterministic: nothing reads the clock. The sound goes
// through a run of frames at a time and is never held whole.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/frames.h"
#include "supple/base/result.h"
#include "supple/json/json.h"
#include "supple/model/render_settings.h"

namespace supple {
class ByteSink;
}

namespace supple::engine {
namespace rs = model::render;

// One output's encoding, fully resolved.
struct RenderEncoding {
    rs::Format format = rs::Format::Wav;
    int bitDepth = 32;  // 16, 24 or 32 (float, WAV); 0 for MP3 and Vorbis
    rs::Dither dither = rs::Dither::Tpdf;
    int sampleRate = 48000;
    rs::Mp3Mode mp3Mode = rs::Mp3Mode::Cbr;
    int mp3Bitrate = 320, mp3VbrQuality = 2;
    double vorbisQuality = 6.0;
    std::uint64_t ditherSeed = 0;
    std::string extension() const;
};

// A render's sound on its way to its files. As a source it is the sound after
// the last step. A step is worked out whenever it is read, or takes the place of
// the ones before it with what it made (MediaCache::scratch, so long sound goes to
// the disk).
class RenderSound final : public FrameSource {
  public:
    // `watch` hears of every run that is read; its error ends what reads it.
    using Watch = std::function<Status(std::size_t frames)>;
    explicit RenderSound(Watch watch = {}) : watch_(std::move(watch)) {}

    // First: where the sound comes in.
    FrameSink& sink();

    // Step 2: sums what follows `rangeFrames` onto the start, wrapping.
    void foldLoop(std::int64_t rangeFrames);
    Status resample(double sampleRate);
    // The sound at another rate, beside this one.
    Result<RenderSound> resampled(double sampleRate);
    // Step 4: (L+R)/2.
    void foldMono();
    // Step 5: refuses samples that are no numbers, and a gain that would make some.
    // `shared`: the gain, already known.
    Status normalize(rs::NormalizeMode mode, double target, bool onlyReduce,
                     std::optional<double> shared = {});
    // Step 6: look-ahead gain envelope with oversampled detection, then a final trim.
    Status limitTruePeak(double ceilingDb);
    // Step 7: leaves out the frames below the threshold at either end (at least one
    // frame stays). The frames gone from the start.
    Result<std::int64_t> trimSilence(bool start, bool end, double thresholdDb);

    double sampleRate() const override { return now().sampleRate(); }
    std::size_t channels() const override { return now().channels(); }
    std::int64_t frames() const override { return now().frames(); }
    Status read(std::int64_t first, std::size_t count, float* const* out) override;

  private:
    FrameSource& now() const { return *steps_.back(); }
    void keep(std::unique_ptr<FrameSource> made);
    void amplify(double gain);
    Watch watch_;
    std::vector<std::unique_ptr<FrameSource>> steps_;
};

// The level normalization measures (LUFS or dB), -inf for silence.
Result<double> measureLevel(FrameSource& sound, rs::NormalizeMode mode);
// The linear gain from a measured level to the target; 1 when the level is
// not finite, at most 1 with only_reduce.
Result<double> normalizationGain(double measured, double target, bool onlyReduce);
// The loudest sample, linear.
Result<double> samplePeak(FrameSource& sound);

// Step 8 for one output, into the file's place: `sound` is already at the
// output's rate. Each format keeps what it can hold of `metadata` (audio_file.h
// FileMetadata, codecs.h): bext and cue points only in WAV, markers in WAV and
// AIFF.
Status encodeRender(FrameSource& sound, const RenderEncoding& encoding,
                    const audio::FileMetadata& metadata, ByteSink& to);
Status writeRenderFile(const std::filesystem::path& path, FrameSource& sound,
                       const RenderEncoding& encoding, const audio::FileMetadata& metadata);

// The delivery checks of one output (render.md Checks). `measured`
// receives the decoded output's loudness for the report.
struct RenderCheckSpec {
    std::optional<rs::NormalizeMode> loudnessMode;  // a LUFS mode, when normalizing to one
    double target = -14;
    bool onlyReduce = false;
    std::optional<double> ceiling;
};
struct RenderMeasurement {
    double integrated = 0, lra = 0, maxShortTerm = 0, maxMomentary = 0, truePeak = 0,
           samplePeak = 0, seconds = 0;
};
Result<RenderMeasurement> measureRender(FrameSource& sound);
// The same of a file that was written, as it decodes. A file that ends early is
// an error.
Result<RenderMeasurement> measureFile(const std::filesystem::path& path,
                                      const std::function<bool()>& cancelled = {});
json::Value renderChecks(const RenderMeasurement& measured, const RenderCheckSpec& spec);
// The plain-text loudness report (no timestamps).
std::string loudnessReport(const std::string& file, const RenderEncoding& encoding,
                           const RenderMeasurement& measured, const json::Value& checks);

}  // namespace supple::engine

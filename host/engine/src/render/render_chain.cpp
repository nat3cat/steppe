// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_chain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <span>
#include <sstream>

#include "supple/analysis/analysis.h"
#include "supple/audio/audio_store.h"
#include "supple/base/files.h"
#include "supple/codecs/codecs.h"
#include "supple/dsp/dsp.h"
#include "supple/engine/media_cache.h"

namespace supple::engine {
namespace {

Result<analysis::LoudnessReport> loudnessOf(FrameSource& sound) {
    analysis::LoudnessSink meter;
    SUPPLE_TRY(copyFrames(sound, meter));
    return meter.report();
}

// A step that is worked out from the one before it as it is read.
class Derived final : public FrameSource {
  public:
    using Read = std::function<Status(std::int64_t first, std::size_t count, float* const* out)>;
    Derived(FrameSource& from, std::size_t channels, std::int64_t frames, Read read)
        : from_(from), channels_(channels), frames_(frames), read_(std::move(read)) {}
    double sampleRate() const override { return from_.sampleRate(); }
    std::size_t channels() const override { return channels_; }
    std::int64_t frames() const override { return frames_; }
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        return read_(first, count, out);
    }

  private:
    FrameSource& from_;
    std::size_t channels_;
    std::int64_t frames_;
    Read read_;
};

Error notFinite() {
    return Error("render.normalize", "source audio contains non-finite samples", "/normalize",
                 "bypass or replace the FX producing non-finite audio before normalizing");
}

// Every frame's gain, one run after another: what keeps the sound and what lies
// between its samples below `ceiling`, rising and falling without a step.
Status limit(FrameSource& sound, double ceiling, FrameSink& to) {
    const double rate = sound.sampleRate();
    const std::int64_t frames = sound.frames();
    const std::size_t channels = sound.channels();
    const double attack = std::max(1.0, rate * 0.005), attackStep = 1.0 / attack;
    const double releaseStep = 1.0 / std::max(1.0, rate * 0.05);
    // A peak further ahead than this has no say: from no gain at all the envelope
    // is back at 1 by then.
    const std::int64_t ahead = static_cast<std::int64_t>(std::ceil(attack)) + 8;
    const int factor = rate <= 48000 ? 4 : rate <= 96000 ? 2 : 1;
    const std::int64_t delay = factor > 1 ? 16 : 0;  // the upsampler's
    std::vector<dsp::PolyphaseUpsampler> between(channels);
    for (auto& upsampler : between)
        if (factor > 1) upsampler.prepare(factor);
    std::array<double, 4> phases{};

    SUPPLE_TRY(to.begin(rate, channels, frames));
    constexpr std::int64_t kRun = FrameBlock::kRun;
    FrameBlock in(channels), out(channels, static_cast<std::size_t>(kRun + ahead + delay));
    std::vector<double> peaks, gain;   // from frame `done` on
    std::int64_t heard = 0, done = 0;  // `heard` goes on past the end, in silence
    double envelope = 1.0;
    while (done < frames) {
        const std::int64_t count = std::min(kRun, frames + delay - heard);
        const auto real =
            static_cast<std::size_t>(std::clamp<std::int64_t>(frames - heard, 0, count));
        if (real) SUPPLE_TRY(sound.read(heard, real, in.data()));
        peaks.resize(static_cast<std::size_t>(std::min(frames, heard + count) - done), 0.0);
        const auto peak = [&](std::int64_t frame, double value) {
            double& loudest = peaks[static_cast<std::size_t>(frame - done)];
            loudest = std::max(loudest, std::abs(value));
        };
        for (std::size_t c = 0; c < channels; ++c)
            for (std::int64_t i = 0; i < count; ++i) {
                const std::int64_t frame = heard + i;
                const float sample = frame < frames ? in.channel(c)[i] : 0.0f;
                if (!std::isfinite(sample)) return notFinite();
                if (frame < frames) peak(frame, static_cast<double>(sample));
                if (factor == 1) continue;
                between[c].process(
                    sample, std::span<double>(phases).first(static_cast<std::size_t>(factor)));
                if (frame >= delay && frame - delay < frames)
                    for (int phase = 0; phase < factor; ++phase)
                        peak(frame - delay, phases[static_cast<std::size_t>(phase)]);
            }
        heard += count;
        const std::int64_t known = std::min(frames, heard - delay);
        const std::int64_t ready = known == frames ? frames : known - ahead;
        if (ready <= done) continue;
        gain.resize(static_cast<std::size_t>(known - done));
        for (std::size_t i = 0; i < gain.size(); ++i)
            gain[i] = peaks[i] > ceiling ? ceiling / peaks[i] : 1.0;
        for (std::size_t i = gain.size(); i-- > 1;)
            gain[i - 1] = std::min(gain[i - 1], gain[i] + attackStep);
        const auto now = static_cast<std::size_t>(ready - done);
        SUPPLE_TRY(sound.read(done, now, out.data()));
        for (std::size_t i = 0; i < now; ++i) {
            envelope = std::min(gain[i], envelope + releaseStep);
            for (std::size_t c = 0; c < channels; ++c)
                out.channel(c)[i] =
                    static_cast<float>(static_cast<double>(out.channel(c)[i]) * envelope);
        }
        SUPPLE_TRY(to.write(out.data(), now));
        peaks.erase(peaks.begin(), peaks.begin() + static_cast<std::ptrdiff_t>(now));
        done = ready;
    }
    return {};
}

std::string dbText(double value) {
    if (!std::isfinite(value)) return "-inf";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", value);
    return buf;
}

}  // namespace

std::string RenderEncoding::extension() const { return std::string(rs::extension(format)); }

FrameSink& RenderSound::sink() {
    auto store = std::make_unique<audio::AudioStore>(MediaCache::scratch());
    audio::AudioStore& to = *store;
    keep(std::move(store));
    return to;
}

void RenderSound::keep(std::unique_ptr<FrameSource> made) {
    steps_.clear();
    steps_.push_back(std::move(made));
}

Status RenderSound::read(std::int64_t first, std::size_t count, float* const* out) {
    if (watch_) SUPPLE_TRY(watch_(count));
    return now().read(first, count, out);
}

void RenderSound::foldLoop(std::int64_t rangeFrames) {
    FrameSource& from = now();
    if (rangeFrames <= 0 || rangeFrames >= from.frames()) return;
    auto wrapped = std::make_shared<FrameBlock>(from.channels());
    steps_.push_back(std::make_unique<Derived>(
        from, from.channels(), rangeFrames,
        [&from, rangeFrames, wrapped](std::int64_t first, std::size_t count,
                                      float* const* out) mutable -> Status {
            SUPPLE_TRY(from.read(first, count, out));
            if (wrapped->frames() < count)
                wrapped = std::make_shared<FrameBlock>(from.channels(), count);
            for (std::int64_t at = first + rangeFrames; at < from.frames(); at += rangeFrames) {
                const auto n = static_cast<std::size_t>(
                    std::min(static_cast<std::int64_t>(count), from.frames() - at));
                SUPPLE_TRY(from.read(at, n, wrapped->data()));
                for (std::size_t c = 0; c < from.channels(); ++c)
                    for (std::size_t i = 0; i < n; ++i) out[c][i] += wrapped->channel(c)[i];
            }
            return {};
        }));
}

Result<RenderSound> RenderSound::resampled(double sampleRate) {
    RenderSound made(watch_);
    SUPPLE_TRY(audio::resample(*this, sampleRate, made.sink()));
    return made;
}

Status RenderSound::resample(double sampleRate) {
    if (sampleRate == this->sampleRate()) return {};
    auto made = resampled(sampleRate);
    if (!made) return std::move(made).error();
    *this = std::move(*made);
    return {};
}

void RenderSound::foldMono() {
    FrameSource& from = now();
    if (from.channels() != 2) return;
    auto right = std::make_shared<std::vector<float>>();
    steps_.push_back(std::make_unique<Derived>(
        from, 1, from.frames(),
        [&from, right](std::int64_t first, std::size_t count, float* const* out) -> Status {
            right->resize(std::max(right->size(), count));
            const std::array<float*, 2> both{out[0], right->data()};
            SUPPLE_TRY(from.read(first, count, both.data()));
            for (std::size_t i = 0; i < count; ++i)
                out[0][i] = static_cast<float>(
                    0.5 * (static_cast<double>(out[0][i]) + static_cast<double>((*right)[i])));
            return {};
        }));
}

void RenderSound::amplify(double gain) {
    FrameSource& from = now();
    steps_.push_back(std::make_unique<Derived>(
        from, from.channels(), from.frames(),
        [&from, gain](std::int64_t first, std::size_t count, float* const* out) -> Status {
            SUPPLE_TRY(from.read(first, count, out));
            for (std::size_t c = 0; c < from.channels(); ++c)
                for (std::size_t i = 0; i < count; ++i)
                    out[c][i] = static_cast<float>(static_cast<double>(out[c][i]) * gain);
            return {};
        }));
}

Status RenderSound::normalize(rs::NormalizeMode mode, double target, bool onlyReduce,
                              std::optional<double> shared) {
    double peak = 0;
    SUPPLE_TRY(forEachRun(*this, [&](float* const* in, std::size_t count) -> Status {
        for (std::size_t c = 0; c < channels(); ++c)
            for (std::size_t i = 0; i < count; ++i) {
                if (!std::isfinite(in[c][i])) return notFinite();
                peak = std::max(peak, std::abs(static_cast<double>(in[c][i])));
            }
        return {};
    }));
    if (!shared) {
        auto measured = measureLevel(*this, mode);
        if (!measured) return std::move(measured).error();
        auto gain = normalizationGain(*measured, target, onlyReduce);
        if (!gain) return std::move(gain).error();
        shared = *gain;
    }
    if (*shared == 1.0) return {};
    // A finite double gain can still overflow the float samples.
    const double loudest = peak * *shared;
    if (!std::isfinite(loudest) || loudest > static_cast<double>(std::numeric_limits<float>::max()))
        return Error("render.normalize", "normalization would produce non-finite samples",
                     "/normalize/target",
                     "reduce the target to keep samples finite; bypass any FX "
                     "producing non-finite audio");
    amplify(*shared);
    return {};
}

Status RenderSound::limitTruePeak(double ceilingDb) {
    const double ceiling = std::pow(10.0, ceilingDb / 20.0);
    if (!(ceiling > 0 && ceiling <= 1))
        return Error("render.normalize", "true peak limit must be at or below 0 dBTP",
                     "/limit_true_peak_db",
                     "provide a finite limit_true_peak_db at or below 0 whose linear ceiling "
                     "remains greater than zero");
    auto limited = std::make_unique<audio::AudioStore>(MediaCache::scratch());
    SUPPLE_TRY(limit(*this, ceiling, *limited));
    keep(std::move(limited));
    // The final check catches intersample peaks introduced by gain changes.
    auto post = loudnessOf(*this);
    if (!post) return std::move(post).error();
    if (post->truePeak > ceilingDb) amplify(std::pow(10.0, (ceilingDb - post->truePeak) / 20.0));
    return {};
}

Result<std::int64_t> RenderSound::trimSilence(bool start, bool end, double thresholdDb) {
    const std::int64_t frames = this->frames();
    if (frames == 0 || (!start && !end)) return 0;
    const double threshold = std::pow(10.0, thresholdDb / 20.0);
    constexpr std::int64_t kRun = FrameBlock::kRun;
    FrameBlock block(channels());
    const auto loud = [&](std::int64_t i) {
        for (std::size_t c = 0; c < block.channels(); ++c)
            if (std::abs(static_cast<double>(block.channel(c)[i])) >= threshold) return true;
        return false;
    };
    std::int64_t first = 0, last = frames;  // [first, last)
    for (bool found = !start; !found && first + 1 < frames;) {
        const std::int64_t count = std::min(kRun, frames - 1 - first);
        SUPPLE_TRY(read(first, static_cast<std::size_t>(count), block.data()));
        std::int64_t i = 0;
        while (i < count && !loud(i)) ++i;
        found = i < count;
        first += i;
    }
    for (bool found = !end; !found && last > first + 1;) {
        const std::int64_t count = std::min(kRun, last - first - 1);
        SUPPLE_TRY(read(last - count, static_cast<std::size_t>(count), block.data()));
        std::int64_t i = count;
        while (i > 0 && !loud(i - 1)) --i;
        found = i > 0;
        last -= count - i;
    }
    if (first == 0 && last == frames) return 0;
    FrameSource& from = now();
    steps_.push_back(std::make_unique<Derived>(
        from, from.channels(), last - first,
        [&from, first](std::int64_t at, std::size_t count, float* const* out) {
            return from.read(first + at, count, out);
        }));
    return first;
}

Result<double> samplePeak(FrameSource& sound) {
    float peak = 0;
    SUPPLE_TRY(forEachRun(sound, [&](float* const* in, std::size_t count) -> Status {
        for (std::size_t c = 0; c < sound.channels(); ++c)
            for (std::size_t i = 0; i < count; ++i) peak = std::max(peak, std::fabs(in[c][i]));
        return {};
    }));
    return static_cast<double>(peak);
}

Result<double> measureLevel(FrameSource& sound, rs::NormalizeMode mode) {
    constexpr double kSilent = -std::numeric_limits<double>::infinity();
    if (mode == rs::NormalizeMode::Rms) {
        // Channel by channel, each in the order of its frames.
        double sum = 0;
        for (std::size_t c = 0; c < sound.channels(); ++c)
            SUPPLE_TRY(forEachRun(sound, [&](float* const* in, std::size_t count) -> Status {
                for (std::size_t i = 0; i < count; ++i)
                    sum += static_cast<double>(in[c][i]) * static_cast<double>(in[c][i]);
                return {};
            }));
        const double count =
            static_cast<double>(sound.frames()) * static_cast<double>(sound.channels());
        return sum > 0 && count > 0 ? 10.0 * std::log10(sum / count) : kSilent;
    }
    auto loudness = loudnessOf(sound);
    if (!loudness) return std::move(loudness).error();
    switch (mode) {
        case rs::NormalizeMode::LufsI:
            return loudness->integrated;
        case rs::NormalizeMode::LufsS:
            return loudness->maxShortTerm;
        case rs::NormalizeMode::LufsM:
            return loudness->maxMomentary;
        case rs::NormalizeMode::Peak:
            return loudness->samplePeak;
        case rs::NormalizeMode::TruePeak:
            return loudness->truePeak;
        default:
            return kSilent;
    }
}

Result<double> normalizationGain(double measured, double target, bool onlyReduce) {
    if (!std::isfinite(measured)) return 1.0;
    double gain = std::pow(10.0, (target - measured) / 20.0);
    if (!std::isfinite(gain))
        return Error("render.normalize", "normalization gain is not finite", "/normalize/target",
                     "reduce the target so its gain is finite");
    if (onlyReduce) gain = std::min(gain, 1.0);
    return gain;
}

Status encodeRender(FrameSource& sound, const RenderEncoding& e,
                    const audio::FileMetadata& metadata, ByteSink& to) {
    const bool dither = e.dither != rs::Dither::None;
    const bool shaped = e.dither == rs::Dither::Shaped;
    switch (e.format) {
        case rs::Format::Wav: {
            audio::WavOptions wav;
            wav.format = e.bitDepth == 16   ? audio::SampleFormat::Pcm16
                         : e.bitDepth == 24 ? audio::SampleFormat::Pcm24
                                            : audio::SampleFormat::Float32;
            wav.dither = dither;
            wav.ditherSeed = e.ditherSeed;
            return audio::encodeWav(sound, to, wav, {shaped, metadata});
        }
        case rs::Format::Aiff: {
            audio::AiffOptions aiff;
            aiff.bitsPerSample = e.bitDepth;
            aiff.dither = dither;
            aiff.shaped = shaped;
            aiff.ditherSeed = e.ditherSeed;
            aiff.metadata.tags = metadata.tags;
            aiff.metadata.cues = metadata.cues;
            return audio::encodeAiff(sound, to, aiff);
        }
        case rs::Format::Flac: {
            audio::FlacOptions flac;
            flac.bitsPerSample = e.bitDepth;
            flac.dither = dither;
            flac.ditherSeed = e.ditherSeed;
            audio::EncodeExtras extras;
            extras.shaped = shaped;
            extras.metadata.tags = metadata.tags;
            return audio::encodeFlac(sound, to, flac, extras);
        }
        case rs::Format::Mp3: {
            codecs::Mp3Options mp3;
            mp3.vbr = e.mp3Mode == rs::Mp3Mode::Vbr;
            mp3.bitrateKbps = e.mp3Bitrate;
            mp3.vbrQuality = e.mp3VbrQuality;
            mp3.tags = metadata.tags;
            return codecs::encodeMp3(sound, to, mp3);
        }
        case rs::Format::Vorbis: {
            codecs::VorbisOptions vorbis;
            vorbis.quality = e.vorbisQuality;
            // The stream serial comes from the seed, so encodes repeat exactly.
            vorbis.serial = static_cast<std::uint32_t>(e.ditherSeed ^ (e.ditherSeed >> 32));
            vorbis.tags = metadata.tags;
            return codecs::encodeVorbis(sound, to, vorbis);
        }
    }
    return Error("render.format", "unknown output format", "/outputs",
                 "use wav, aiff, flac, mp3 or vorbis");
}

Status writeRenderFile(const std::filesystem::path& path, FrameSource& sound,
                       const RenderEncoding& encoding, const audio::FileMetadata& metadata) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return Error("render.path", "cannot create " + path.parent_path().string(), "/pattern",
                     "check that the renders folder is writable");
    auto file = FileWriter::create(path);
    if (!file) return std::move(file).error();
    SUPPLE_TRY(encodeRender(sound, encoding, metadata, *file));
    return file->finish();
}

namespace {
RenderMeasurement measurement(const analysis::LoudnessReport& loudness, double seconds) {
    return {.integrated = loudness.integrated,
            .lra = loudness.lra,
            .maxShortTerm = loudness.maxShortTerm,
            .maxMomentary = loudness.maxMomentary,
            .truePeak = loudness.truePeak,
            .samplePeak = loudness.samplePeak,
            .seconds = seconds};
}
}  // namespace

Result<RenderMeasurement> measureRender(FrameSource& sound) {
    auto loudness = loudnessOf(sound);
    if (!loudness) return std::move(loudness).error();
    return measurement(*loudness, sound.seconds());
}

Result<RenderMeasurement> measureFile(const std::filesystem::path& path,
                                      const std::function<bool()>& cancelled) {
    analysis::LoudnessSink meter;
    auto decoded = audio::decodeTo(meter, path, cancelled);
    if (!decoded) return std::move(decoded).error();
    if (decoded->truncated)
        return Error("audio.read", path.string() + " ends before the audio it declares", {},
                     "check the disk, then render again");
    return measurement(meter.report(), static_cast<double>(decoded->frames) / decoded->sampleRate);
}

json::Value renderChecks(const RenderMeasurement& m, const RenderCheckSpec& spec) {
    json::Value checks = json::Value::object();
    auto rounded = [](double v) {
        return std::isfinite(v) ? json::Value(std::round(v * 100) / 100) : json::Value();
    };
    if (spec.loudnessMode) {
        const double measured = *spec.loudnessMode == rs::NormalizeMode::LufsI   ? m.integrated
                                : *spec.loudnessMode == rs::NormalizeMode::LufsS ? m.maxShortTerm
                                                                                 : m.maxMomentary;
        json::Value loudness = json::Value::object();
        loudness["mode"] = *spec.loudnessMode == rs::NormalizeMode::LufsI   ? "lufs_i"
                           : *spec.loudnessMode == rs::NormalizeMode::LufsS ? "lufs_s"
                                                                            : "lufs_m";
        loudness["target"] = spec.target;
        loudness["measured"] = rounded(measured);
        loudness["ok"] =
            std::isfinite(measured) && (spec.onlyReduce ? measured <= spec.target + 1.0
                                                        : std::abs(measured - spec.target) <= 1.0);
        checks["loudness"] = std::move(loudness);
    }
    if (spec.ceiling) {
        auto peak = json::Value::object(
            {{"ceiling", *spec.ceiling},
             {"measured", rounded(m.truePeak)},
             {"ok", !std::isfinite(m.truePeak) || m.truePeak <= *spec.ceiling + 0.1}});
        checks["true_peak"] = std::move(peak);
    }
    return checks;
}

std::string loudnessReport(const std::string& file, const RenderEncoding& e,
                           const RenderMeasurement& m, const json::Value& checks) {
    std::ostringstream out;
    char seconds[32];
    std::snprintf(seconds, sizeof seconds, "%.3f", m.seconds);
    out << "File: " << file << "\n";
    out << "Format: " << rs::formatName(e.format);
    if (e.bitDepth) out << " " << e.bitDepth << (e.bitDepth == 32 ? "-bit float" : "-bit");
    out << ", " << e.sampleRate << " Hz\n";
    out << "Duration: " << seconds << " s\n";
    out << "Integrated loudness: " << dbText(m.integrated) << " LUFS\n";
    out << "Loudness range: " << dbText(m.lra) << " LU\n";
    out << "Max short-term loudness: " << dbText(m.maxShortTerm) << " LUFS\n";
    out << "Max momentary loudness: " << dbText(m.maxMomentary) << " LUFS\n";
    out << "True peak: " << dbText(m.truePeak) << " dBTP\n";
    out << "Sample peak: " << dbText(m.samplePeak) << " dBFS\n";
    if (const auto* loudness = checks.find("loudness")) {
        const auto* measured = loudness->find("measured");
        out << "Check loudness: " << (loudness->find("ok")->asBool() ? "pass" : "FAIL")
            << " (target " << dbText(loudness->find("target")->asDouble()) << " LUFS, measured "
            << (measured && measured->isNumber() ? dbText(measured->asDouble()) : "-inf") << ")\n";
    }
    if (const auto* peak = checks.find("true_peak")) {
        const auto* measured = peak->find("measured");
        out << "Check true peak: " << (peak->find("ok")->asBool() ? "pass" : "FAIL") << " (ceiling "
            << dbText(peak->find("ceiling")->asDouble()) << " dBTP, measured "
            << (measured && measured->isNumber() ? dbText(measured->asDouble()) : "-inf") << ")\n";
    }
    return out.str();
}

}  // namespace supple::engine

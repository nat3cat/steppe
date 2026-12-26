// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/stretch.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <vector>

#include "signalsmith-stretch/signalsmith-stretch.h"
#include "supple/dsp/dsp.h"

namespace supple::engine {

namespace {
// The stretch randomizes the phase of new content once the ratio passes 2x,
// so the cache would not be reproducible with the library's default
// std::random_device seed.
constexpr long kStretchSeed = 20260928;
}  // namespace

Result<audio::AudioData> stretchAudio(const audio::AudioData& in, double playrate,
                                      double pitchSemitones) {
    if (in.channelCount() == 0 || in.frames() == 0)
        return Error("engine.stretch", "there is no audio to stretch", {},
                     "the source file has no frames");
    if (!(playrate > 0.0) || !std::isfinite(playrate))
        return Error("engine.stretch", "the playrate is not positive", {},
                     "playrate is 0.01 .. 100");
    if (in.frames() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return Error("engine.stretch", "the source is too long to stretch in one pass", {},
                     "files up to ~12 hours at 48 kHz");
    const auto inputFrames = static_cast<int>(in.frames());
    const auto outputFrames = static_cast<int>(std::llround(inputFrames / playrate));
    if (outputFrames < 1)
        return Error("engine.stretch", "the stretched source is empty", {},
                     "a lower playrate would give it at least one frame");

    signalsmith::stretch::SignalsmithStretch<float> stretch(kStretchSeed);
    stretch.presetDefault(static_cast<int>(in.channelCount()), static_cast<float>(in.sampleRate));
    stretch.setTransposeSemitones(static_cast<float>(pitchSemitones));

    audio::AudioData out;
    out.sampleRate = in.sampleRate;
    out.truncated = in.truncated;
    out.channels.assign(in.channelCount(),
                        std::vector<float>(static_cast<std::size_t>(outputFrames)));
    std::vector<const float*> inputs;
    std::vector<float*> outputs;
    inputs.reserve(in.channelCount());
    outputs.reserve(in.channelCount());
    for (std::size_t c = 0; c < in.channelCount(); ++c) {
        inputs.push_back(in.channels[c].data());
        outputs.push_back(out.channels[c].data());
    }
    // Sources shorter than the stretcher's own latency cannot be primed.
    if (!stretch.exact(inputs, inputFrames, outputs, outputFrames))
        return Error("engine.stretch", "the source is shorter than the stretcher's window", {},
                     "a source of at least ~150 ms");
    return out;
}

namespace {
constexpr std::size_t kMaxWarpChannels = 128;

// The input in runs, however small the pieces asked for. They may go back by up
// to a run.
class InputRuns {
  public:
    explicit InputRuns(const FrameInput& in)
        : in_(in), runs_(in.channels), pointers_(in.channels) {}
    // Frames [first, first + count), one after the other in every channel.
    Result<const float* const*> at(std::int64_t first, std::size_t count) {
        if (first < first_ || first + static_cast<std::int64_t>(count) > end_) {
            constexpr std::size_t kRun = std::size_t{1} << 15;
            const std::size_t size = std::max(count, kRun);
            for (std::size_t c = 0; c < runs_.size(); ++c) {
                runs_[c].resize(size);
                pointers_[c] = runs_[c].data();
            }
            end_ = first_ = first;
            SUPPLE_TRY(in_.read(first, size, pointers_.data()));
            end_ = first + static_cast<std::int64_t>(size);
        }
        read_.resize(runs_.size());
        for (std::size_t c = 0; c < runs_.size(); ++c)
            read_[c] = runs_[c].data() + (first - first_);
        return static_cast<const float* const*>(read_.data());
    }

  private:
    const FrameInput& in_;
    std::vector<std::vector<float>> runs_;
    std::vector<float*> pointers_;
    std::vector<const float*> read_;
    std::int64_t first_ = 0, end_ = 0;
};

Error cancelledError() {
    return Error("job.cancelled", "audio preparation cancelled", {},
                 "retry for the current version");
}

// Which channels carry the same signal, or its inverse.
struct SameChannels {
    std::vector<float> signs;
    std::vector<std::size_t> representatives;
};
// Hashes only shortlist, samples prove equality.
Result<SameChannels> sameChannels(const FrameInput& in, const std::function<bool()>& cancelled) {
    const std::size_t channels = in.channels;
    SameChannels same{std::vector<float>(channels, 1), std::vector<std::size_t>(channels)};
    for (std::size_t c = 0; c < channels; ++c) same.representatives[c] = c;
    if (channels < 2) return same;
    constexpr std::size_t kRun = std::size_t{1} << 15;
    const auto each = [&](const auto& use) -> Status {
        InputRuns runs(in);
        for (std::int64_t at = 0; at < in.frames;) {
            if (cancelled && cancelled()) return cancelledError();
            const auto count =
                static_cast<std::size_t>(std::min<std::int64_t>(in.frames - at, kRun));
            auto run = runs.at(at, count);
            if (!run) return run.error();
            use(*run, count);
            at += static_cast<std::int64_t>(count);
        }
        return okStatus();
    };
    std::vector<std::uint64_t> hashes(channels, 14695981039346656037ULL);
    std::vector<bool> signKnown(channels);
    SUPPLE_TRY(each([&](const float* const* run, std::size_t count) {
        for (std::size_t c = 0; c < channels; ++c) {
            auto hash = hashes[c];
            for (std::size_t n = 0; n < count; ++n) {
                const float value = run[c][n];
                if (!signKnown[c] && value != 0) {
                    signKnown[c] = true;
                    if (value < 0) same.signs[c] = -1;
                }
                const float normalized = value == 0 ? 0.f : value * same.signs[c];
                hash = (hash ^ std::bit_cast<std::uint32_t>(normalized)) * 1099511628211ULL;
            }
            hashes[c] = hash;
        }
    }));
    struct Pair {
        std::size_t channel, other;
        bool equal = true;
    };
    std::vector<Pair> pairs;
    for (std::size_t c = 0; c < channels; ++c)
        for (std::size_t other = 0; other < c; ++other)
            if (hashes[c] == hashes[other]) pairs.push_back({c, other});
    if (pairs.empty()) return same;
    SUPPLE_TRY(each([&](const float* const* run, std::size_t count) {
        for (Pair& pair : pairs) {
            const float sign = same.signs[pair.channel] * same.signs[pair.other];
            pair.equal = pair.equal &&
                         std::equal(run[pair.channel], run[pair.channel] + count, run[pair.other],
                                    [sign](float a, float b) { return a == sign * b; });
        }
    }));
    for (const Pair& pair : pairs)
        if (pair.equal && same.representatives[pair.channel] == pair.channel)
            same.representatives[pair.channel] = same.representatives[pair.other];
    return same;
}

using Stretch = signalsmith::stretch::SignalsmithStretch<float>;

// `frames` of output, whose frame `pos` comes from the input around
// `sourceAt(pos)` (in frames, never falling).
Status renderStretch(Stretch& stretch, const FrameInput& in, std::int64_t frames,
                     const std::function<double(std::int64_t)>& sourceAt, const FrameOutput& out,
                     const std::function<bool()>& cancelled) {
    const std::size_t channels = in.channels;
    // Signalsmith phase-locks channels spectrally, but its low-energy fallback
    // can decorrelate exactly duplicated/polarity-reversed channels. Retain
    // those exact relationships.
    auto same = sameChannels(in, cancelled);
    if (!same) return same.error();
    constexpr int quantum = 64;
    const int priming = ((stretch.outputLatency() + quantum - 1) / quantum) * quantum;
    const auto inputAt = [&](std::int64_t output) {
        return static_cast<std::int64_t>(
            std::floor(sourceAt(output + stretch.outputLatency()) + stretch.inputLatency()));
    };
    InputRuns input(in);
    auto cursor = inputAt(-priming);
    std::vector<std::vector<float>> block(channels, std::vector<float>(quantum));
    std::vector<float*> outputs(channels);
    for (std::size_t c = 0; c < channels; ++c) outputs[c] = block[c].data();
    std::vector<const float*> written(outputs.begin(), outputs.end());
    const auto history = static_cast<std::size_t>(stretch.inputLatency());
    auto before = input.at(cursor - stretch.inputLatency(), history);
    if (!before) return before.error();
    const double initialRate = static_cast<double>(inputAt(-priming + quantum) - cursor) / quantum;
    stretch.seek(*before, stretch.inputLatency(), initialRate);
    for (std::int64_t pos = -priming; pos < frames; pos += quantum) {
        if (cancelled && cancelled()) return cancelledError();
        const auto end = inputAt(pos + quantum);
        if (end < cursor || end - cursor > quantum * 100 + 1)
            return Error("warp.rate", "warp consumption exceeds the supported rate", {},
                         "use segment rates 0.01..100");
        auto run = input.at(cursor, static_cast<std::size_t>(end - cursor));
        if (!run) return run.error();
        stretch.process(*run, static_cast<int>(end - cursor), outputs, quantum);
        cursor = end;
        if (pos < 0) continue;
        const auto count = static_cast<std::size_t>(std::min<std::int64_t>(quantum, frames - pos));
        for (std::size_t c = 0; c < channels; ++c)
            if (const auto reference = same->representatives[c]; reference != c) {
                const float sign = same->signs[c] * same->signs[reference];
                for (std::size_t n = 0; n < count; ++n) block[c][n] = sign * block[reference][n];
            }
        SUPPLE_TRY(out(written.data(), count));
    }
    return okStatus();
}
}  // namespace

std::int64_t stretchedFrames(std::int64_t frames, double playrate) {
    return std::llround(static_cast<double>(frames) / playrate);
}

Status stretchLong(const FrameInput& in, double playrate, double pitchSemitones,
                   const FrameOutput& out, const std::function<bool()>& cancelled) {
    dsp::DenormalGuard denormals;
    if (in.channels == 0 || in.frames == 0 || !(playrate > 0.0) || !std::isfinite(playrate))
        return Error("engine.stretch", "there is no audio to stretch", {},
                     "use a source with audio and a playrate of 0.01 .. 100");
    Stretch stretch(kStretchSeed);
    stretch.presetDefault(static_cast<int>(in.channels), static_cast<float>(in.sampleRate));
    stretch.setTransposeSemitones(static_cast<float>(pitchSemitones));
    return renderStretch(
        stretch, in, stretchedFrames(in.frames, playrate),
        [&](std::int64_t output) { return static_cast<double>(output) * playrate; }, out,
        cancelled);
}

Status warpFrames(const FrameInput& in, const model::Take& mapping, std::int64_t frames,
                  const FrameOutput& out, const std::function<bool()>& cancelled) {
    dsp::DenormalGuard denormals;
    SUPPLE_TRY(model::validateWarpMap(mapping));
    if (in.channels == 0 || in.channels > kMaxWarpChannels)
        return Error("warp.budget", "the warped takes have too many channels together", {},
                     "detach some of the linked takes");
    bool identity = mapping.pitch == 0 && mapping.playrate == 1;
    for (const auto& m : mapping.stretchMarkers)
        identity = identity && std::abs(m.sourcePos - mapping.startOffset - m.itemPos) < 1e-12;
    if (identity) {
        const auto offset =
            static_cast<std::int64_t>(std::llround(mapping.startOffset * in.sampleRate));
        constexpr std::int64_t kRun = 4096;
        InputRuns input(in);
        for (std::int64_t at = 0; at < frames; at += kRun) {
            if (cancelled && cancelled()) return cancelledError();
            const auto count = static_cast<std::size_t>(std::min(kRun, frames - at));
            auto run = input.at(offset + at, count);
            if (!run) return run.error();
            SUPPLE_TRY(out(*run, count));
        }
        return okStatus();
    }
    Stretch stretch(kStretchSeed);
    stretch.presetDefault(static_cast<int>(in.channels), static_cast<float>(in.sampleRate));
    stretch.setTransposeSemitones(static_cast<float>(mapping.pitch));
    const model::AudioWarpMap timeMap(
        mapping, in.loops ? static_cast<double>(in.frames) / in.sampleRate : 0);
    return renderStretch(
        stretch, in, frames,
        [&](std::int64_t output) {
            return timeMap.sourceAt(static_cast<double>(output) / in.sampleRate) * in.sampleRate;
        },
        out, cancelled);
}

Result<audio::AudioData> warpAudio(const audio::AudioData& in, const model::Take& mapping,
                                   std::size_t frames, const std::function<bool()>& cancelled) {
    const auto channels = in.channelCount();
    if (channels == 0 || channels > kMaxWarpChannels || frames > (std::size_t{1} << 28) / channels)
        return Error("warp.budget", "warped audio exceeds the channel-frame budget", {},
                     "use a shorter item or fewer linked channels");
    const auto length = static_cast<std::int64_t>(in.frames());
    const FrameInput input{
        in.sampleRate, channels, length,
        [&](std::int64_t first, std::size_t count, float* const* out) {
            const std::int64_t from = std::clamp<std::int64_t>(first, 0, length);
            const std::int64_t to =
                std::clamp<std::int64_t>(first + static_cast<std::int64_t>(count), from, length);
            for (std::size_t c = 0; c < channels; ++c) {
                std::fill_n(out[c], count, 0.f);
                if (from < to)
                    std::copy(in.channels[c].begin() + from, in.channels[c].begin() + to,
                              out[c] + (from - first));
            }
            return okStatus();
        }};
    audio::AudioData out;
    out.sampleRate = in.sampleRate;
    out.channels.assign(channels, {});
    for (auto& channel : out.channels) channel.reserve(frames);
    SUPPLE_TRY(warpFrames(
        input, mapping, static_cast<std::int64_t>(frames),
        [&](const float* const* run, std::size_t count) {
            for (std::size_t c = 0; c < channels; ++c)
                out.channels[c].insert(out.channels[c].end(), run[c], run[c] + count);
            return okStatus();
        },
        cancelled));
    return out;
}

}  // namespace supple::engine

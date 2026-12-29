// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/clip_pass.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "supple/model/audio_warp.h"

namespace supple::engine {

Result<ClipPass> clipPass(const model::Take& take, const model::ClipWindow& window, double loop) {
    // Seconds. A marker this near to where a run begins or ends is not heard, and the rounding of
    // the run to whole frames could turn the two around.
    constexpr double kNear = .0005;
    ClipPass out;
    out.map = take;
    out.map.startOffset = 0;
    auto& markers = out.map.stretchMarkers;
    markers = {{0, 0, 0}};
    const model::AudioWarpMap map(take, loop);
    const auto& marks = take.stretchMarkers;
    const auto tooMany = [&] { return markers.size() > model::kMaxAudioMarkers; };
    // The content from `from` on, over `start` to `end` of the period.
    const auto play = [&](double from, double start, double end) {
        const double source = map.sourceAt(from), to = from + end - start;
        out.runs.push_back({source, out.seconds});
        const double pass = map.passSeconds();
        double shift = loop > 0 ? std::floor((from - marks.front().itemPos) / pass) * pass : 0;
        for (bool more = true; more && !tooMany(); shift += pass) {
            for (const auto& mark : marks) {
                const double at = mark.itemPos + shift, place = start + at - from;
                if (at > from + kNear && at < to - kNear && place > markers.back().itemPos + 1e-7)
                    markers.push_back({out.seconds + map.sourceAt(at) - source, place, 0});
            }
            more = loop > 0 && marks.front().itemPos + shift + pass < to;
        }
        out.seconds += map.sourceAt(to) - source;
        markers.push_back({out.seconds, end, 0});
    };
    if (window.looping && !window.begins)
        for (double start = 0; start < window.period - kNear && !tooMany(); start += window.length)
            play(window.from, start,
                 start + window.length < window.period - kNear ? start + window.length
                                                               : window.period);
    else
        play(0, 0, window.period);
    if (tooMany())
        return Error("warp.budget", "the clip repeats its loop too often to be warped", {},
                     "make the clip shorter or its loop longer (clip.set)");
    return out;
}

std::vector<ClipPass::Frames> ClipPass::frames(double rate) const {
    const auto frame = [&](double at) {
        return static_cast<std::int64_t>(std::llround(at * rate));
    };
    const std::int64_t round = std::max<std::int64_t>(1, frame(seconds));
    std::vector<Frames> out;
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const std::int64_t end =
            i + 1 < runs.size() ? std::min(frame(runs[i + 1].at), round) : round;
        out.push_back({frame(runs[i].source), end - frame(runs[i].at)});
    }
    return out;
}

Status playRound(ClipPass pass, const FrameInput& audio, std::int64_t frames,
                 const FrameOutput& out, const RunSeams& seams,
                 const std::function<bool()>& cancelled) {
    const double rate = audio.sampleRate;
    const auto frame = [&](double seconds) {
        return static_cast<std::int64_t>(std::llround(seconds * rate));
    };
    struct Run {
        std::int64_t at, source;
    };
    std::vector<Run> runs;
    for (const auto& run : pass.runs) runs.push_back({frame(run.at), frame(run.source)});
    const std::int64_t round = std::max<std::int64_t>(1, frame(pass.seconds));
    const FrameInput input{
        rate, audio.channels, round,
        [&](std::int64_t first, std::size_t count, float* const* to) -> Status {
            std::vector<float*> here(audio.channels);
            for (std::size_t done = 0; done < count;) {
                const std::int64_t at =
                    ((first + static_cast<std::int64_t>(done)) % round + round) % round;
                const auto next = std::upper_bound(
                    runs.begin(), runs.end(), at,
                    [](std::int64_t place, const Run& run) { return place < run.at; });
                const Run& run = *std::prev(next);
                const std::int64_t end = next == runs.end() ? round : std::min(next->at, round);
                const std::size_t some = std::min(count - done, static_cast<std::size_t>(end - at));
                for (std::size_t c = 0; c < here.size(); ++c) here[c] = to[c] + done;
                SUPPLE_TRY(audio.read(run.source + at - run.at, some, here.data()));
                if (seams)
                    seams(static_cast<std::size_t>(&run - runs.data()), at - run.at, some,
                          here.data());
                done += some;
            }
            return okStatus();
        },
        true};

    // The lead is what the end fades into: long enough for two phases of a low note to meet.
    const std::int64_t lead = std::min(frame(.01), frames / 2);
    pass.map.stretchMarkers.back() = {static_cast<double>(round) / rate,
                                      static_cast<double>(frames) / rate, 0};
    model::rebaseAudioTake(pass.map, -static_cast<double>(lead) / rate,
                           static_cast<double>(round) / rate);
    std::vector<std::vector<float>> before(audio.channels);
    std::vector<std::vector<float>> faded(audio.channels);
    std::vector<const float*> run(audio.channels);
    std::int64_t done = -lead;
    return warpFrames(
        input, pass.map, lead + frames,
        [&](const float* const* from, std::size_t count) -> Status {
            const auto total = static_cast<std::int64_t>(count);
            const auto skip = std::clamp<std::int64_t>(-done, 0, total);
            const auto fades = std::clamp<std::int64_t>(frames - lead - done, skip, total);
            for (std::size_t c = 0; c < run.size(); ++c) {
                before[c].insert(before[c].end(), from[c], from[c] + skip);
                faded[c].assign(from[c] + skip, from[c] + count);
                for (std::int64_t n = fades; n < total; ++n) {
                    const std::int64_t in = done + n - (frames - lead);
                    float& sample = faded[c][static_cast<std::size_t>(n - skip)];
                    const float led = before[c][static_cast<std::size_t>(in)];
                    sample += (led - sample) *
                              ((static_cast<float>(in) + .5f) / static_cast<float>(lead));
                }
                run[c] = faded[c].data();
            }
            done += total;
            return skip < total ? out(run.data(), static_cast<std::size_t>(total - skip))
                                : okStatus();
        },
        cancelled);
}

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/stretch_join.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <iterator>
#include <numbers>
#include <vector>

#include "supple/dsp/dsp.h"

namespace supple::engine::detail {
namespace {
// In seconds.
constexpr double kBlock = .12;   // of the stretcher (presetDefault): it hears half to either side
constexpr double kTurn = .3;     // over as long the phase of one turns to that of the other at most
constexpr double kBefore = .25;  // that is read before all that
constexpr std::int64_t kSettles = 512;  // frames next to a join that make up for a part of one
constexpr std::int64_t kHops = 4;       // of a block, while it turns
// How much of either side sounds otherwise. What is short makes do with less: its partials turn
// faster and are told apart less well, which is heard far less than the click would be.
struct Shape {
    double own;     // of what is stretched and goes on to the join by its own phase
    double beyond;  // that on the other side has the same phase: at least half a block of it
    double turn;    // over as long that one's phase turns to it at least
    double block;   // of what turns, or a little longer, and at most half of the turn
};
constexpr std::array<Shape, 3> kShapes{{
    {.2, .12, .18, .05},
    {.08, .06, 0, .025},
    {.08, .06, 0, .0125},
}};
// The loudest channel leads the others, so one that follows goes through this much lower: a power
// of two, which costs it nothing. (Much lower still, the stretcher would take it for silence, which
// it turns by nothing.)
constexpr float kFollows = 0x1p-10f;

using Audio = std::vector<std::vector<float>>;  // channels

Result<Audio> readFrom(const FrameInput& in, std::int64_t first, std::int64_t count) {
    Audio out(in.channels, std::vector<float>(static_cast<std::size_t>(count)));
    std::vector<float*> to;
    for (auto& channel : out) to.push_back(channel.data());
    SUPPLE_TRY(in.read(first, static_cast<std::size_t>(count), to.data()));
    return out;
}

// What a stretcher reads of one side at the project's rate, and of the other what a resampler hears
// there: `frames` up to the join, or from there on.
struct Raw {
    Audio audio;  // of the file, or of what is heard, `edge` frames of it before the join
    std::int64_t edge = 0;
    double step = 1;  // frames of it for one of the project's
    double off = 0;   // how far behind its frame the join is
};
Result<Raw> rawOf(const std::optional<JoinSide>& side, bool first, std::int64_t frames,
                  double rate) {
    Raw out;
    if (!side) {
        out.audio.assign(1, std::vector<float>(static_cast<std::size_t>(frames)));
        out.edge = first ? frames : 0;
        return out;
    }
    const FrameInput& in = side->file ? *side->file : side->heard;
    const FrameInput silentOutside{
        in.sampleRate, in.channels, in.frames,
        [&](std::int64_t at, std::size_t run, float* const* to) -> Status {
            const std::int64_t end = at + static_cast<std::int64_t>(run),
                               begin = std::clamp<std::int64_t>(at, 0, in.frames),
                               until = std::clamp<std::int64_t>(end, begin, in.frames);
            std::vector<float*> into(in.channels);
            for (std::size_t c = 0; c < into.size(); ++c) {
                std::fill_n(to[c], run, 0.f);
                into[c] = to[c] + (begin - at);
            }
            return begin < until
                       ? in.read(begin, static_cast<std::size_t>(until - begin), into.data())
                       : okStatus();
        }};
    out.step = side->file ? in.sampleRate / rate : 1;
    const auto count =
        static_cast<std::int64_t>(std::ceil(static_cast<double>(frames) * out.step)) +
        dsp::WindowedResampler::tapsFor(out.step);
    const auto join = side->file ? static_cast<std::int64_t>(std::llround(side->at)) : 0;
    if (side->file) out.off = side->at - static_cast<double>(join);
    if (std::abs(out.off) < 1e-6) out.off = 0;
    auto audio =
        readFrom(side->file && !in.loops ? silentOutside : in, first ? join - count : join, count);
    if (!audio) return audio.error();
    out.audio = std::move(*audio);
    out.edge = first ? count : 0;
    return out;
}

// `count` frames at the project's rate from `first` on, counted from the join, of two sides that
// follow on each other.
Audio spliced(const Raw& a, const Raw& b, std::int64_t first, std::int64_t count,
              std::size_t channels) {
    Audio out(channels, std::vector<float>(static_cast<std::size_t>(count)));
    // One side after the other: its own frames, and what the resampler hears of the other between
    // that one's on a cubic curve.
    for (const bool before : {true, false}) {
        const Raw &own = before ? a : b, &other = before ? b : a;
        const std::int64_t from = before ? first : std::max<std::int64_t>(first, 0),
                           to = before ? std::min<std::int64_t>(first + count, 0) : first + count;
        if (from >= to) continue;
        const auto length = static_cast<std::int64_t>(own.audio.front().size());
        const auto sample = [&](std::size_t channel, std::int64_t k) -> double {  // from the join
            const auto at = [&](const Raw& of, std::int64_t frame) -> double {
                // (Mono is heard on all channels.)
                if (of.audio.size() > 1 && channel >= of.audio.size()) return 0;
                const auto& y = of.audio[of.audio.size() == 1 ? 0 : channel];
                return double(y[static_cast<std::size_t>(
                    std::clamp<std::int64_t>(frame + of.edge, 0, std::ssize(y) - 1))]);
            };
            if (before ? k < 0 : k >= 0)
                return k + own.edge < 0 || k + own.edge >= length ? 0 : at(own, k);
            const double x = (static_cast<double>(k) - own.off) * other.step / own.step + other.off,
                         base = std::floor(x), t = x - base;
            const auto i = static_cast<std::int64_t>(base);
            const double y0 = at(other, i - 1), y1 = at(other, i), y2 = at(other, i + 1),
                         y3 = at(other, i + 2);
            return y1 + t / 2 *
                            (y2 - y0 +
                             t * (2 * y0 - 5 * y1 + 4 * y2 - y3 + t * (y3 - y0 + 3 * (y1 - y2))));
        };
        if (own.step == 1 && own.off == 0) {
            for (std::size_t c = 0; c < channels; ++c)
                for (std::int64_t k = from; k < to; ++k)
                    out[c][static_cast<std::size_t>(k - first)] = static_cast<float>(sample(c, k));
            continue;
        }
        const dsp::WindowedResampler resampler(length, own.step, 1);
        std::vector<float> taps(static_cast<std::size_t>(resampler.taps()));
        for (std::size_t c = 0; c < channels; ++c)
            for (std::int64_t k = from; k < to; ++k) {
                const double position = static_cast<double>(k) * own.step + own.off;
                const std::int64_t tap = resampler.firstTap(position);
                for (std::size_t i = 0; i < taps.size(); ++i)
                    taps[i] = static_cast<float>(sample(c, tap + static_cast<std::int64_t>(i)));
                out[c][static_cast<std::size_t>(k - first)] = resampler.at(position, taps);
            }
    }
    return out;
}

double meanPower(const Audio& audio, std::int64_t first, std::int64_t count) {
    double sum = 0;
    for (const auto& channel : audio)
        for (std::int64_t k = first; k < first + count; ++k) {
            const double y = double(channel[static_cast<std::size_t>(k)]);
            sum += y * y;
        }
    return sum / static_cast<double>(count) / static_cast<double>(audio.size());
}

// `a` at first and `b` in the end, which are the same sound in other phases. Each partial's phase
// turns from the one's to the other's, the shorter way round, and so none is lower on the way. Both
// have half a `block` more at either end, where they are heard alone.
// `turns`: which channels do so by one angle.
Status turn(const Audio& a, const Audio& b, const std::vector<std::size_t>& turns,
            std::int64_t block, Audio& out) {
    const std::size_t channels = a.size(), size = a.front().size();
    const std::size_t angles = std::ranges::max(turns) + 1;
    const auto length = static_cast<std::size_t>(block);
    const std::size_t hop = length / kHops, bins = length / 2 + 1;
    dsp::RealFft fft;
    fft.prepare(length);
    std::vector<double> window(length), frame(length), weight(size);
    for (std::size_t n = 0; n < length; ++n)  // its square overlaps to a constant
        window[n] = std::sin(std::numbers::pi * (static_cast<double>(n) + .5) /
                             static_cast<double>(length));
    using Spectrum = std::vector<std::complex<double>>;
    std::vector<Spectrum> x(channels, Spectrum(bins)), y(channels, Spectrum(bins));
    std::vector<std::vector<double>> sums(channels, std::vector<double>(size));
    std::vector<std::vector<double>> angle(angles, std::vector<double>(bins));
    std::vector<Spectrum> on(angles, Spectrum(bins)), back(angles, Spectrum(bins));
    Spectrum apart(bins), around(bins);
    std::vector<double> goesOn(bins);
    const std::size_t blocks = (size - length) / hop + 1;
    for (std::size_t i = 0; i < blocks; ++i) {
        const std::size_t at = i * hop;
        const double along =
            std::clamp((static_cast<double>(at) - static_cast<double>(length) / 2) /
                           (static_cast<double>(size) - 2 * static_cast<double>(length)),
                       0., 1.);
        for (std::size_t c = 0; c < channels; ++c)
            for (const auto& [audio, to] : {std::pair{&a[c], &x[c]}, std::pair{&b[c], &y[c]}}) {
                for (std::size_t n = 0; n < length; ++n)
                    frame[n] = double((*audio)[at + n]) * window[n];
                if (!fft.forward(frame, *to))
                    return Error("engine.stretch", "a join can't be transformed", {}, {});
            }
        // One angle for all channels keeps them as they are to each other. A partial lies in a few
        // neighbouring bins.
        for (std::size_t g = 0; g < angles; ++g) {
            for (std::size_t k = 0; k < bins; ++k) {
                apart[k] = 0;
                for (std::size_t c = 0; c < channels; ++c)
                    if (turns[c] == g) apart[k] += y[c][k] * std::conj(x[c][k]);
            }
            constexpr std::array<double, 4> kNear{1, .85, .5, .15};
            for (std::size_t k = 0; k < bins; ++k) {
                around[k] = apart[k];
                for (std::size_t d = 1; d < kNear.size(); ++d) {
                    if (k >= d) around[k] += kNear[d] * apart[k - d];
                    if (k + d < bins) around[k] += kNear[d] * apart[k + d];
                }
                // (From one block to the next it goes on, and not once around.)
                const double now = std::arg(around[k]), was = angle[g][k];
                goesOn[k] = i == 0 ? now : was + std::remainder(now - was, 2 * std::numbers::pi);
            }
            for (std::size_t k = 0; k < bins; ++k) {
                // Nor does one bin of a partial turn the other way round than the loudest of it.
                std::size_t most = k;
                for (std::size_t here = bins; here != most;) {
                    here = most;
                    for (const std::size_t n :
                         {here - std::min<std::size_t>(here, 1), std::min(here + 1, bins - 1)})
                        if (std::norm(around[n]) > std::norm(around[most])) most = n;
                }
                double& by = angle[g][k];
                by = goesOn[most] + std::remainder(goesOn[k] - goesOn[most], 2 * std::numbers::pi);
                on[g][k] = std::polar(1 - along, along * by);
                back[g][k] = std::polar(along, (along - 1) * by);
            }
        }
        for (std::size_t c = 0; c < channels; ++c) {
            for (std::size_t k = 0; k < bins; ++k)
                x[c][k] = x[c][k] * on[turns[c]][k] + y[c][k] * back[turns[c]][k];
            x[c].front() = x[c].front().real();
            x[c].back() = x[c].back().real();
            if (!fft.inverse(x[c], frame))
                return Error("engine.stretch", "a join can't be transformed", {}, {});
            for (std::size_t n = 0; n < length; ++n) sums[c][at + n] += frame[n] * window[n];
        }
        for (std::size_t n = 0; n < length; ++n) weight[at + n] += window[n] * window[n];
    }
    out.assign(channels, std::vector<float>(size - length));
    for (std::size_t c = 0; c < channels; ++c)
        for (std::size_t n = 0; n < size - length; ++n)
            out[c][n] = static_cast<float>(sums[c][n + length / 2] / weight[n + length / 2]);
    return okStatus();
}

// For an item of `channels`, from more or fewer of them.
Audio inChannels(Audio audio, std::size_t channels) {
    if (channels == audio.size()) return audio;
    if (channels > 1) {
        audio.resize(channels, audio.front());
        return audio;
    }
    Audio out(1, std::vector<float>(audio.front().size()));
    for (std::size_t n = 0; n < out[0].size(); ++n) {
        double sum = 0;
        for (const auto& channel : audio) sum += double(channel[n]);
        out[0][n] = static_cast<float>(sum / static_cast<double>(audio.size()));
    }
    return out;
}
}  // namespace

Result<Joined> joinStretched(const Join& join, double rate) {
    const auto frames = [rate](double seconds) {
        return static_cast<std::int64_t>(std::llround(seconds * rate));
    };
    const auto& lanes = join.lanes;
    // From one side its own audio goes on over the join, with the phase that it has. The other
    // turns to that before it. What isn't stretched keeps all of its frames.
    const bool back = join.back;
    const auto fromOf = [&](const JoinLane& lane) -> auto& {
        return back ? lane.second : lane.first;
    };
    const auto toOf = [&](const JoinLane& lane) -> auto& {
        return back ? lane.first : lane.second;
    };
    const JoinRead &from = back ? join.second : join.first, &to = back ? join.first : join.second;
    const auto stretched = [&](const auto& sideOf) {
        return std::ranges::any_of(lanes, [&](const JoinLane& lane) {
            return sideOf(lane) && sideOf(lane)->file.has_value();
        });
    };
    const bool stretches = stretched(fromOf);
    if (!stretched(toOf)) return Joined{};
    std::int64_t own = 0, beyond = 0, block = 0, turning = 0;
    const bool fits = std::ranges::any_of(kShapes, [&](const Shape& shape) {
        own = stretches ? frames(shape.own) : 0;
        beyond = frames(shape.beyond);
        block = static_cast<std::int64_t>(
            std::bit_ceil(static_cast<std::uint64_t>(rate * shape.block)));
        turning = std::min(frames(kTurn), to.room - beyond);
        return from.room >= own && turning >= std::max(frames(shape.turn), 2 * block);
    });
    if (!fits) return Joined{};
    turning -= turning % (block / kHops);
    const std::int64_t before = frames(kBefore), all = own + beyond + turning + block / 2;

    // Which channels each lane has.
    struct Channels {
        std::size_t first = 0, count = 0;
    };
    std::vector<Channels> in;
    std::vector<std::size_t> turns;
    for (const JoinLane& lane : lanes) {
        const std::size_t count = std::max(lane.first ? lane.first->heard.channels : 1,
                                           lane.second ? lane.second->heard.channels : 1);
        in.push_back({turns.size(), count});
        turns.insert(turns.end(), count, lane.turns);
    }
    const std::size_t channels = turns.size();
    // What the stretcher may read on either side, and how far that is in the song.
    const auto reach = [&](const JoinRead& read, bool second, double seconds) {
        const double far = read.map ? std::abs(read.map((second ? 1 : -1) * seconds * rate))
                                    : seconds * rate * read.speed;
        return static_cast<std::int64_t>(std::ceil(far)) + 64;
    };
    const std::int64_t ofFrom = reach(from, back, kShapes[0].own + kBlock),
                       ofTo = reach(to, !back, kBlock + kTurn + 2 * kBlock);
    const std::int64_t middle = back ? ofTo : ofFrom;  // where the join is in `raw`
    const auto scale = [](std::span<std::vector<float>> audio, float by) {
        for (auto& channel : audio)
            for (float& y : channel) y *= by;
    };
    Audio raw, known, turned;
    double loud = 0, quiet = 0;
    for (const JoinLane& lane : lanes) {
        const std::size_t count = in[static_cast<std::size_t>(&lane - lanes.data())].count;
        const auto a = rawOf(lane.first, true, back ? ofTo : ofFrom, rate);
        if (!a) return a.error();
        const auto b = rawOf(lane.second, false, back ? ofFrom : ofTo, rate);
        if (!b) return b.error();
        Audio both = spliced(*a, *b, back ? -ofTo : -ofFrom, ofFrom + ofTo, count);
        if (lane.tells) {
            loud += meanPower(both, middle, frames(.01));
            quiet += meanPower(both, middle - 2 * frames(.01), 2 * frames(.01));
        }
        const auto add = [&](const std::optional<JoinSide>& side, std::int64_t first,
                             std::int64_t length, Audio& into) -> Status {
            Audio audio(1, std::vector<float>(static_cast<std::size_t>(length)));
            if (side) {
                auto heard = readFrom(side->heard, first, length);
                if (!heard) return heard.error();
                audio = std::move(*heard);
            }
            const std::size_t has = audio.size();
            for (std::size_t c = 0; c < count; ++c)
                into.push_back(c < has    ? audio[c]
                               : has == 1 ? audio[0]
                                          : std::vector<float>(audio[0].size()));
            if (lane.follows) scale(std::span(into).last(count), kFollows);
            return okStatus();
        };
        SUPPLE_TRY(add(fromOf(lane), back ? 0 : -(before + own), before + own, known));
        SUPPLE_TRY(add(toOf(lane), back ? -(beyond + turning + block / 2) : beyond - block / 2,
                       turning + block, turned));
        if (lane.follows) scale(both, kFollows);
        std::ranges::move(both, std::back_inserter(raw));
    }
    // A hit is ten times as loud as what was before it.
    if (loud > 10 * quiet) return Joined{};
    const auto reverse = [&](Audio& audio) {
        if (back)
            for (auto& channel : audio) std::reverse(channel.begin(), channel.end());
    };
    reverse(raw);
    reverse(known);
    reverse(turned);

    audio::AudioData ownAudio, rawAudio;
    ownAudio.sampleRate = rawAudio.sampleRate = rate;
    ownAudio.channels = std::move(known);
    rawAudio.channels = std::move(raw);
    // (Half way between the last frame of the one and the first of the other.)
    const auto readOf = [&](const JoinRead& read) {
        StretchOn::Side side{read.speed, read.pitch, read.map};
        if (read.map && back) side.map = [map = read.map](double off) { return -map(-off); };
        return side;
    };
    auto made = stretchOn(
        {.known = ownAudio,
         .raw = rawAudio,
         .from = before,
         .turns = stretches ? std::max<std::int64_t>(own - frames(kBlock), 0) : -frames(kBlock / 2),
         .join = static_cast<double>(ofFrom) - .5,
         .meets = static_cast<double>(own) - .5,
         .before = readOf(from),
         .after = readOf(to)},
        all);
    if (!made) return made.error();
    Audio& audio = made->channels;
    Audio tail(channels), between;
    for (std::size_t c = 0; c < channels; ++c)
        tail[c].assign(audio[c].begin() + (own + beyond - block / 2), audio[c].end());
    SUPPLE_TRY(turn(tail, turned, turns, block, between));
    for (std::size_t c = 0; c < channels; ++c) {
        audio[c].resize(static_cast<std::size_t>(own + beyond + turning));
        std::copy(between[c].begin(), between[c].end(), audio[c].begin() + (own + beyond));
    }
    reverse(audio);
    for (std::size_t i = 0; i < lanes.size(); ++i)
        if (lanes[i].follows)
            scale(std::span(audio).subspan(in[i].first, in[i].count), 1 / kFollows);

    const std::int64_t length = own + beyond + turning, end = back ? length - own : own;
    Joined out;
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        const auto part = [&](std::int64_t begin, std::int64_t until, std::size_t as) {
            Audio of;
            for (std::size_t c = 0; c < in[i].count; ++c) {
                const auto& channel = audio[in[i].first + c];
                of.emplace_back(channel.begin() + begin, channel.begin() + until);
            }
            audio::AudioData data;
            data.sampleRate = rate;
            data.channels = inChannels(std::move(of), as);
            return data;
        };
        Joined::Lane& lane = out.lanes.emplace_back();
        if (end > 0 && lanes[i].first)
            lane.end = Seam{part(0, end, lanes[i].first->heard.channels), end, 0};
        if (length > end && lanes[i].second)
            lane.start = Seam{part(end, length, lanes[i].second->heard.channels), 0, length - end};
    }
    return out;
}

Result<Seam> joinTape(const JoinLane& lane, bool first, const std::function<double(double)>& map,
                      double rate) {
    const double sign = first ? -1 : 1, speed = std::max(std::abs(map(sign)), .01);
    const JoinSide& own = first ? *lane.first : *lane.second;
    // It hears so far in audio that a resampler gave, which heard as far.
    const auto heard = static_cast<double>(
        kTapeHears +
        dsp::WindowedResampler::tapsFor(own.file->sampleRate / rate) * rate / own.file->sampleRate);
    const std::int64_t length =
        std::max(static_cast<std::int64_t>(std::ceil(heard / std::min(speed, 1.))) + 1, kSettles);
    const std::int64_t from = first ? -length : 0;
    // The items meet on a frame, the file ends or begins beside it, and the other one's own frames
    // lie on that. So those next to it come gradually closer to there.
    const double off = map(0);
    const auto readAt = [&](std::int64_t n) {
        const double near = 1 - static_cast<double>(std::abs(n)) / static_cast<double>(length);
        return map(static_cast<double>(n)) - off * std::max(near, 0.);
    };
    double fastest = 1, reach = 0;
    for (std::int64_t n = from; n <= from + length; ++n) {
        const double at = readAt(n);
        fastest = std::max(fastest, readAt(n + 1) - at);
        reach = std::max(reach, std::abs(at));
    }
    const auto side = static_cast<std::int64_t>(
                          std::ceil(reach + 2 * static_cast<double>(kTapeHears) * fastest)) +
                      64;
    const auto a = rawOf(lane.first, true, side, rate);
    if (!a) return a.error();
    const auto b = rawOf(lane.second, false, side, rate);
    if (!b) return b.error();
    const std::size_t channels = own.file->channels;
    const Audio both = spliced(*a, *b, -side, 2 * side, channels);
    const FrameInput input{
        rate, channels, 2 * side,
        [&](std::int64_t at, std::size_t count, float* const* to) -> Status {
            for (std::size_t c = 0; c < channels; ++c)
                for (std::size_t n = 0; n < count; ++n) {
                    const std::int64_t k = at + static_cast<std::int64_t>(n);
                    to[c][n] = k < 0 || k >= 2 * side ? 0 : both[c][static_cast<std::size_t>(k)];
                }
            return okStatus();
        }};
    Seam out;
    out.audio.sampleRate = rate;
    out.audio.channels.assign(channels, {});
    (first ? out.before : out.after) = length;
    SUPPLE_TRY(readTape(
        input, length, [&](std::int64_t n) { return readAt(from + n) + static_cast<double>(side); },
        [&](const float* const* run, std::size_t count) {
            for (std::size_t c = 0; c < channels; ++c)
                out.audio.channels[c].insert(out.audio.channels[c].end(), run[c], run[c] + count);
            return okStatus();
        }));
    return out;
}

}  // namespace supple::engine::detail

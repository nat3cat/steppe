// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/stretch_join.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

#include "supple/dsp/dsp.h"

namespace supple::engine::detail {
namespace {
// In seconds.
constexpr double kBlock = .12;  // of the stretcher (presetDefault): it hears half to either side
constexpr double kOwn = .2;     // of what is stretched and goes on to the join by its own phase
constexpr double kTurn = .3;    // over as long the phase of the other one turns to that,
constexpr double kLeastTurn = .18;  // or as long at least
constexpr std::int64_t kHops = 4;   // of a block, while it turns
constexpr double kBefore = .25;     // that is read before all that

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
};
Result<Raw> rawOf(const JoinSide& side, bool first, std::int64_t frames, double rate) {
    const FrameInput& in = side.file ? *side.file : side.heard;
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
    Raw out;
    out.step = side.file ? in.sampleRate / rate : 1;
    const auto count =
        static_cast<std::int64_t>(std::ceil(static_cast<double>(frames) * out.step)) +
        dsp::WindowedResampler::tapsFor(out.step);
    const std::int64_t join = first && side.file ? in.frames : 0;
    auto audio = readFrom(side.file ? silentOutside : in, first ? join - count : join, count);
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
            const double x = static_cast<double>(k) * other.step / own.step, base = std::floor(x),
                         t = x - base;
            const auto i = static_cast<std::int64_t>(base);
            const double y0 = at(other, i - 1), y1 = at(other, i), y2 = at(other, i + 1),
                         y3 = at(other, i + 2);
            return y1 + t / 2 *
                            (y2 - y0 +
                             t * (2 * y0 - 5 * y1 + 4 * y2 - y3 + t * (y3 - y0 + 3 * (y1 - y2))));
        };
        if (own.step == 1) {
            for (std::size_t c = 0; c < channels; ++c)
                for (std::int64_t k = from; k < to; ++k)
                    out[c][static_cast<std::size_t>(k - first)] = static_cast<float>(sample(c, k));
            continue;
        }
        const dsp::WindowedResampler resampler(length, own.step, 1);
        std::vector<float> taps(static_cast<std::size_t>(resampler.taps()));
        for (std::size_t c = 0; c < channels; ++c)
            for (std::int64_t k = from; k < to; ++k) {
                const double position = static_cast<double>(k) * own.step;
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
Status turn(const Audio& a, const Audio& b, std::int64_t block, Audio& out) {
    const std::size_t channels = a.size(), size = a.front().size();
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
    std::vector<double> angle(bins);
    std::vector<std::complex<double>> apart(bins), on(bins), back(bins);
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
        for (std::size_t k = 0; k < bins; ++k) {
            apart[k] = 0;
            for (std::size_t c = 0; c < channels; ++c) apart[k] += y[c][k] * std::conj(x[c][k]);
        }
        constexpr std::array<double, 4> kNear{1, .85, .5, .15};
        for (std::size_t k = 0; k < bins; ++k) {
            std::complex<double> sum = apart[k];
            for (std::size_t d = 1; d < kNear.size(); ++d) {
                if (k >= d) sum += kNear[d] * apart[k - d];
                if (k + d < bins) sum += kNear[d] * apart[k + d];
            }
            const double now = std::arg(sum);
            // (From one block to the next it goes on, and not once around.)
            angle[k] =
                i == 0 ? now : angle[k] + std::remainder(now - angle[k], 2 * std::numbers::pi);
            on[k] = std::polar(1 - along, along * angle[k]);
            back[k] = std::polar(along, (along - 1) * angle[k]);
        }
        for (std::size_t c = 0; c < channels; ++c) {
            for (std::size_t k = 0; k < bins; ++k) x[c][k] = x[c][k] * on[k] + y[c][k] * back[k];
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

Result<Joined> joinStretched(const JoinSide& first, const JoinSide& second, double rate) {
    const auto frames = [rate](double seconds) {
        return static_cast<std::int64_t>(std::llround(seconds * rate));
    };
    // From one side its own audio goes on over the join, with the phase that it has. The other
    // turns to that before it. What isn't stretched keeps all of its frames.
    const bool back = first.file.has_value();  // from the second one, backwards
    const JoinSide &from = back ? second : first, &to = back ? first : second;
    const std::int64_t own = from.file ? frames(kOwn) : 0, beyond = frames(kBlock);
    const auto block =
        static_cast<std::int64_t>(std::bit_ceil(static_cast<std::uint64_t>(rate * .05)));
    std::int64_t turning = std::min(frames(kTurn), to.room - beyond);
    if (from.room < own || turning < std::max(frames(kLeastTurn), 2 * block) || !to.file)
        return Joined{};
    turning -= turning % (block / kHops);
    const std::int64_t before = frames(kBefore), all = own + beyond + turning + block / 2;

    const std::size_t channels = std::max(first.heard.channels, second.heard.channels);
    // What the stretcher may read on either side, and how far that is in the song.
    const auto reach = [&](const JoinSide& side, double seconds) {
        return static_cast<std::int64_t>(std::ceil(seconds * rate * side.speed)) + 64;
    };
    const std::int64_t ofFrom = reach(from, kOwn + kBlock),
                       ofTo = reach(to, kBlock + kTurn + 2 * kBlock);
    auto a = rawOf(first, true, back ? ofTo : ofFrom, rate);
    if (!a) return a.error();
    auto b = rawOf(second, false, back ? ofFrom : ofTo, rate);
    if (!b) return b.error();
    Audio raw = spliced(*a, *b, back ? -ofTo : -ofFrom, ofFrom + ofTo, channels);
    const std::int64_t join = back ? ofTo : ofFrom;
    // A hit is ten times as loud as what was before it.
    const std::int64_t loud = frames(.01);
    if (meanPower(raw, join, loud) > 10 * meanPower(raw, join - 2 * loud, 2 * loud))
        return Joined{};

    auto known = readFrom(from.heard, back ? 0 : -(before + own), before + own);
    if (!known) return known.error();
    auto turned = readFrom(to.heard, back ? -(beyond + turning + block / 2) : beyond - block / 2,
                           turning + block);
    if (!turned) return turned.error();
    const auto spread = [&](Audio& audio) {
        const std::size_t has = audio.size();
        audio.resize(channels);
        for (std::size_t c = has; c < channels; ++c)
            audio[c] = has == 1 ? audio[0] : std::vector<float>(audio[0].size());
    };
    const auto reverse = [&](Audio& audio) {
        if (back)
            for (auto& channel : audio) std::reverse(channel.begin(), channel.end());
    };
    for (Audio* audio : {&*known, &*turned}) {
        spread(*audio);
        reverse(*audio);
    }
    reverse(raw);

    audio::AudioData ownAudio, rawAudio;
    ownAudio.sampleRate = rawAudio.sampleRate = rate;
    ownAudio.channels = std::move(*known);
    rawAudio.channels = std::move(raw);
    // (Half way between the last frame of the one and the first of the other.)
    auto made = stretchOn({.known = ownAudio,
                           .raw = rawAudio,
                           .from = before,
                           .turns = own - frames(from.file ? kBlock : kBlock / 2),
                           .join = static_cast<double>(ofFrom) - .5,
                           .meets = static_cast<double>(own) - .5,
                           .before = {from.speed, from.pitch},
                           .after = {to.speed, to.pitch}},
                          all);
    if (!made) return made.error();
    Audio& audio = made->channels;
    Audio tail(channels), middle;
    for (std::size_t c = 0; c < channels; ++c)
        tail[c].assign(audio[c].begin() + (own + beyond - block / 2), audio[c].end());
    SUPPLE_TRY(turn(tail, *turned, block, middle));
    for (std::size_t c = 0; c < channels; ++c) {
        audio[c].resize(static_cast<std::size_t>(own + beyond + turning));
        std::copy(middle[c].begin(), middle[c].end(), audio[c].begin() + (own + beyond));
    }
    reverse(audio);

    const std::int64_t length = own + beyond + turning, end = back ? length - own : own;
    const auto part = [&](std::int64_t begin, std::int64_t until, std::size_t in) {
        Audio out;
        for (const auto& channel : audio)
            out.emplace_back(channel.begin() + begin, channel.begin() + until);
        audio::AudioData data;
        data.sampleRate = rate;
        data.channels = inChannels(std::move(out), in);
        return data;
    };
    Joined out;
    if (end > 0) out.end = Seam{part(0, end, first.heard.channels), end, 0};
    if (length > end) out.start = Seam{part(end, length, second.heard.channels), 0, length - end};
    return out;
}

}  // namespace supple::engine::detail

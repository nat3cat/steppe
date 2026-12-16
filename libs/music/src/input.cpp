// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Only the host can bind a recording. The program sees a zero-based
// interval and no project IDs, file names or decoder handles.
#include "compiler.h"

#include <supple/analysis/analysis.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace supple::music::detail {
const audio::AudioData& material(lua_State* L) {
    auto& b = builder(L);
    if (!b.context.input) {
        b.errorPath = "/input";
        b.errorHint = "choose an audio item as material or pass input with its item ID";
        fail(L, "music.input", "this score needs an audio input");
    }
    return *b.context.input;
}

namespace {
int sample(lua_State* L) {
    arity(L, 1, 2, "use sample(seconds [, channel])");
    (void)material(L);
    const double channel = lua_isnoneornil(L, 2) ? 0 : number(L, 2);
    if (channel != 0 && channel != 1 && channel != 2)
        return luaL_argerror(L, 2, "choose 0 for mono, 1 for left or 2 for right");
    return pushOperation(L, {Op::Sample, signal(L, 1), -1, channel});
}

struct Level {
    double rms, peak;
};

Level measure(lua_State* L, const audio::AudioData& in, double at, double duration) {
    auto& b = builder(L);
    const auto frame = [&](double seconds) {
        return static_cast<std::size_t>(
            std::round(std::min(in.seconds(), seconds) * in.sampleRate));
    };
    const auto first = frame(at), last = frame(at + duration);
    if (last <= first) return {};
    // Repeated reads of overlapping regions cost real work without
    // spending Lua instructions. Bound their sum independently.
    b.measuredFrames += last - first;
    if (b.measuredFrames > 48000000)
        fail(L, "music.limit", "measure at most 48 million frames across level() and hits()");
    double peak = 0, sum = 0;
    for (const auto& channel : in.channels) {
        for (auto i = first; i < last; ++i) {
            if (!(i % 8192) && b.cancelled && b.cancelled())
                fail(L, "job.cancelled", "music measurement cancelled");
            const double v = static_cast<double>(channel[i]);
            if (!std::isfinite(v)) fail(L, "music.input", "input contains a non-finite sample");
            sum += v * v;
            peak = std::max(peak, std::abs(v));
        }
    }
    return {std::sqrt(sum / static_cast<double>((last - first) * in.channelCount())), peak};
}

int level(lua_State* L) {
    arity(L, 1, 2, "use level(start_seconds [, duration_seconds])");
    const auto& in = material(L);
    const double at = number(L, 1), length = lua_isnoneornil(L, 2) ? .02 : number(L, 2);
    if (at < 0 || length <= 0)
        return fail(L, "music.arguments", "use a nonnegative start and a positive duration");
    const auto result = measure(L, in, at, length);
    lua_pushnumber(L, result.rms);
    lua_pushnumber(L, result.peak);
    return 2;
}

int spectrum(lua_State* L) {
    const bool pitches = lua_toboolean(L, lua_upvalueindex(1));
    arity(L, 1, 3,
          pitches ? "use pitches(start_seconds [, duration_seconds, count])"
                  : "use partials(start_seconds [, duration_seconds, count])");
    const auto& in = material(L);
    const auto at = number(L, 1);
    const double duration = lua_isnoneornil(L, 2) ? .25 : number(L, 2);
    const auto count = lua_isnoneornil(L, 3) ? (pitches ? 6. : 12.) : number(L, 3);
    if (at < 0 || duration <= 0 || duration > 1)
        return fail(L, "music.arguments",
                    "use a nonnegative start and a positive duration up to one second");
    if (std::floor(count) != count || count < 1 || count > (pitches ? 16 : 64))
        return fail(L, "music.arguments",
                    pitches ? "ask for 1 to 16 pitches" : "ask for 1 to 64 partials");
    auto& b = builder(L);
    const auto first =
        static_cast<std::size_t>(std::round(std::min(in.seconds(), at) * in.sampleRate));
    const auto frames = std::min(in.frames() - first,
                                 static_cast<std::size_t>(std::round(duration * in.sampleRate)));
    if (frames > analysis::kSpectrumFrames)
        return fail(L, "music.limit", "shorten the spectrum window to at most 131072 frames");
    b.spectrumFrames += frames * in.channelCount();
    if (++b.windows > 512 || b.spectrumFrames > 8000000)
        return fail(L, "music.limit",
                    "use at most 512 spectrum windows and 8 million samples across all channels");
    if (b.cancelled && b.cancelled()) return fail(L, "job.cancelled", "music analysis cancelled");
    const std::array<const float*, 2> data{
        in.channels[0].data() + first,
        in.channelCount() == 1 ? nullptr : in.channels[1].data() + first};
    auto result = analysis::windowSpectrum(
        {std::span(data).first(in.channelCount()), static_cast<std::int64_t>(frames), in.sampleRate,
         in.channelCount() == 1 ? analysis::Layout::Mono : analysis::Layout::Stereo});
    if (!result) {
        b.errorPath = "/input";
        b.errorHint = result.error().hint;
        return fail(L, "music.input", result.error().message.c_str());
    }
    const auto& list = pitches ? result->pitches : result->partials;
    const auto n = std::min(static_cast<std::size_t>(count), list.size());
    lua_createtable(L, static_cast<int>(n), 0);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& tone = list[i];
        const double midi = 69 + 12 * std::log2(tone.hz / 440.);
        const auto key = static_cast<int>(std::round(midi));
        lua_createtable(L, 0, 6);
        lua_pushnumber(L, tone.hz);
        lua_setfield(L, -2, "hz");
        lua_pushnumber(L, midi);
        lua_setfield(L, -2, "midi");
        lua_pushinteger(L, key);
        lua_setfield(L, -2, "key");
        lua_pushnumber(L, 100 * (midi - key));
        lua_setfield(L, -2, "cents");
        lua_pushnumber(L, tone.amplitude);
        lua_setfield(L, -2, "amplitude");
        lua_pushnumber(L, tone.amplitude / list.front().amplitude);
        lua_setfield(L, -2, "strength");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int hits(lua_State* L) {
    arity(L, 0, 2, "use hits([sensitivity, min_gap_seconds])");
    auto& b = builder(L);
    const auto& in = material(L);
    const auto& c = b.context;
    if (!c.detectHits) return fail(L, "music.input", "hit detection is unavailable");
    if (b.plan.score.hitCount)
        return fail(L, "music.limit", "call hits() only once and reuse the returned list");
    const double sensitivity =
        lua_isnoneornil(L, 1) ? .5 : range(L, 1, 0, 1, "use a sensitivity between 0 and 1");
    const double gap = lua_isnoneornil(L, 2) ? 0 : number(L, 2);
    if (gap < 0) return fail(L, "music.arguments", "use a nonnegative minimum gap in seconds");
    auto events = c.detectHits(in, sensitivity, b.cancelled);
    if (!events) {
        b.errorHint = events.error().hint;
        return fail(L, events.error().code.c_str(), events.error().message.c_str());
    }
    if (gap > 0) {
        std::size_t accepted = 0;
        for (const double at : *events)
            if (!accepted || at >= (*events)[accepted - 1] + gap) (*events)[accepted++] = at;
        events->resize(accepted);
    }
    if (events->size() > 16384)
        return fail(L, "music.limit", "too many hits, lower the sensitivity or shorten the input");
    b.plan.score.hitCount = static_cast<int>(events->size());
    std::vector<double> strengths;
    double peak = 0;
    for (double at : *events) {
        if (!(at >= 0 && at < in.seconds())) return fail(L, "music.input", "invalid hit position");
        strengths.push_back(measure(L, in, at, .020).peak);
        peak = std::max(peak, strengths.back());
    }
    lua_createtable(L, *b.plan.score.hitCount, 0);
    const double zero = c.tempo.secondsAt(c.position);
    for (std::size_t i = 0; i < events->size(); ++i) {
        const auto at = (*events)[i];
        lua_createtable(L, 0, 3);
        lua_pushnumber(L, at);
        lua_setfield(L, -2, "seconds");
        lua_pushnumber(L, std::max(0., c.tempo.beatAt(zero + at) - c.position));
        lua_setfield(L, -2, "beat");
        lua_pushnumber(L, peak > 0 ? strengths[i] / peak : 0.);
        lua_setfield(L, -2, "strength");
        lua_seti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}
}  // namespace

void bindInput(lua_State* L) {
    const auto& input = builder(L).context.input;
    lua_pushnumber(L, input ? input->seconds() : 0);
    lua_setglobal(L, "input_seconds");
    lua_pushnumber(L, input ? input->sampleRate : 0);
    lua_setglobal(L, "input_rate");
    lua_pushinteger(L, input ? static_cast<lua_Integer>(input->channelCount()) : 0);
    lua_setglobal(L, "input_channels");
    lua_pushinteger(L, input ? static_cast<lua_Integer>(input->frames()) : 0);
    lua_setglobal(L, "input_frames");
    bindHarmonics(L);
    lua_register(L, "sample", sample);
    lua_register(L, "hits", hits);
    lua_register(L, "level", level);
    for (bool notes : {false, true}) {
        lua_pushboolean(L, notes);
        lua_pushcclosure(L, spectrum, 1);
        lua_setglobal(L, notes ? "pitches" : "partials");
    }
}

}  // namespace supple::music::detail

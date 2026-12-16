// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Only the host can bind a recording. The program sees a zero-based
// interval and no project IDs, file names or decoder handles.
#include "compiler.h"

#include <algorithm>
#include <cmath>

namespace supple::music::detail {
namespace {

const audio::AudioData& material(lua_State* L) {
    auto& b = builder(L);
    if (!b.context.input) {
        b.errorPath = "/input";
        b.errorHint = "choose an audio item as material or pass input with its item ID";
        fail(L, "music.input", "this score needs an audio input");
    }
    return *b.context.input;
}

int sample(lua_State* L) {
    arity(L, 1, 2, "use sample(seconds [, channel])");
    (void)material(L);
    const double channel = lua_isnoneornil(L, 2) ? 0 : number(L, 2);
    if (channel != 0 && channel != 1 && channel != 2)
        return luaL_argerror(L, 2, "choose 0 for mono, 1 for left or 2 for right");
    return pushSignal(L, node(L, {Op::Sample, signal(L, 1), -1, channel}));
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

int hits(lua_State* L) {
    arity(L, 0, 1, "use hits([sensitivity])");
    auto& b = builder(L);
    const auto& in = material(L);
    const auto& c = b.context;
    if (!c.detectHits) return fail(L, "music.input", "hit detection is unavailable");
    if (b.plan.score.hitCount)
        return fail(L, "music.limit", "call hits() only once and reuse the returned list");
    const double sensitivity =
        lua_isnoneornil(L, 1) ? .5 : range(L, 1, 0, 1, "use a sensitivity between 0 and 1");
    auto events = c.detectHits(in, sensitivity, b.cancelled);
    if (!events) {
        b.errorHint = events.error().hint;
        return fail(L, events.error().code.c_str(), events.error().message.c_str());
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
    lua_register(L, "sample", sample);
    lua_register(L, "hits", hits);
    lua_register(L, "level", level);
}

}  // namespace supple::music::detail

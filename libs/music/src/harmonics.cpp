// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "compiler.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace supple::music::detail {
namespace {
constexpr double kTau = 2 * std::numbers::pi;

// Treat the excerpt as one periodic waveform, including its phase. Only
// integrate the requested harmonics. A window taper would shape the sound.
int cycle(lua_State* L) {
    arity(L, 2, 4, "use cycle(start_seconds, duration_seconds [, count, channel])");
    const auto& in = material(L);
    const double start = number(L, 1), seconds = number(L, 2);
    const int count =
        lua_isnoneornil(L, 3) ? 32 : integer(L, 3, 1, Harmonics::kMax, "ask for 1 to 64 harmonics");
    const int side = lua_isnoneornil(L, 4)
                         ? 0
                         : integer(L, 4, 0, 2, "choose 0 for mono, 1 for left or 2 for right");
    if (start < 0 || start > in.seconds() || seconds <= 0 || seconds > 1)
        return fail(L, "music.arguments",
                    "choose a cycle inside the recording up to one second long");
    const auto at = static_cast<std::size_t>(std::round(start * in.sampleRate));
    const int n = static_cast<int>(std::round(seconds * in.sampleRate));
    if (n < 3 || at > in.frames() || static_cast<std::size_t>(n) > in.frames() - at)
        return fail(L, "music.arguments",
                    "choose at least three frames fully inside the recording");
    // Exclude the unpaired Nyquist bin of an even-sized window.
    const int terms = std::min(count, (n - 1) / 2);
    auto& b = builder(L);
    b.cycleWork += static_cast<std::size_t>(n) * terms;
    if (++b.windows > 512 || b.cycleWork > 8000000)
        return fail(L, "music.limit",
                    "use shorter cycles or fewer harmonics (8 million frame-harmonic pairs and 512 "
                    "analysis windows)");
    const auto* left = in.channels[0].data() + at;
    const auto* right = in.channelCount() == 1 ? left : in.channels[1].data() + at;
    lua_createtable(L, terms, 0);
    for (int h = 1; h <= terms; ++h) {
        const auto step = kTau * h / n;
        const double s = std::sin(step), c = std::cos(step);
        double u = 0, v = 1, sine = 0, cosine = 0;
        for (int i = 0; i < n; ++i) {
            if (i % 4096 == 0) {
                if (b.cancelled && b.cancelled())
                    return fail(L, "job.cancelled", "music analysis cancelled");
                // Bound phase error on unusually long cycles.
                u = std::sin(step * i);
                v = std::cos(step * i);
            }
            const auto a = static_cast<double>(left[i]);
            const auto z = static_cast<double>(right[i]);
            const double x = side == 1 ? a : side == 2 ? z : .5 * (a + z);
            if (!std::isfinite(x))
                return fail(L, "music.input", "the recording contains a non-finite sample");
            sine += x * u;
            cosine += x * v;
            const double next = u * c + v * s;
            v = v * c - u * s;
            u = next;
        }
        lua_createtable(L, 2, 0);
        lua_pushnumber(L, 2 * sine / n);
        lua_rawseti(L, -2, 1);
        lua_pushnumber(L, 2 * cosine / n);
        lua_rawseti(L, -2, 2);
        lua_rawseti(L, -2, h);
    }
    return 1;
}

int list(lua_State* L, int index, int least, int most, const char* message) {
    if (!lua_istable(L, index)) return fail(L, "music.harmonics", message);
    index = lua_absindex(L, index);
    chargeTable(L, index);
    const auto size = lua_rawlen(L, index);
    if (size < static_cast<std::size_t>(least) || size > static_cast<std::size_t>(most))
        return fail(L, "music.harmonics", message);
    lua_pushnil(L);
    int seen = 0;
    while (lua_next(L, index)) {
        if (!lua_isinteger(L, -2) || lua_tointeger(L, -2) < 1 ||
            lua_tointeger(L, -2) > static_cast<lua_Integer>(size))
            return fail(L, "music.harmonics", message);
        ++seen;
        lua_pop(L, 1);
    }
    if (seen != static_cast<int>(size)) return fail(L, "music.harmonics", message);
    return seen;
}

double weight(lua_State* L) {
    if (lua_type(L, -1) != LUA_TNUMBER || !std::isfinite(lua_tonumber(L, -1)))
        fail(L, "music.harmonics", "each weight must be a finite number or a {sine, cosine} pair");
    const double amount = lua_tonumber(L, -1);
    return amount == 0 ? 0 : amount;
}

int harmonics(lua_State* L) {
    arity(L, 2, 2, "use harmonics(frequency_hz, weights)");
    const int pitch = signal(L, 1);
    Harmonics spectrum;
    spectrum.count =
        list(L, 2, 1, Harmonics::kMax, "give a list of 1 to 64 weights starting at harmonic 1");
    for (int i = 0; i < spectrum.count; ++i) {
        lua_rawgeti(L, 2, i + 1);
        if (lua_istable(L, -1)) {
            list(L, -1, 2, 2, "give exactly two weights in a {sine, cosine} pair");
            for (int j = 0; j < 2; ++j) {
                lua_rawgeti(L, -1, j + 1);
                spectrum.weights[2 * i + j] = weight(L);
                lua_pop(L, 1);
            }
        } else
            spectrum.weights[2 * i] = weight(L);
        lua_pop(L, 1);
    }
    auto& spectra = builder(L).plan.spectra;
    const auto it = std::find(spectra.begin(), spectra.end(), spectrum);
    const auto index = it - spectra.begin();
    if (it == spectra.end()) {
        if (spectra.size() >= 32)
            return fail(L, "music.limit", "use at most 32 distinct sets of harmonic weights");
        spectra.push_back(spectrum);
    }
    return pushOperation(L, {Op::Harmonics, pitch, -1, static_cast<double>(index),
                             static_cast<double>(spectrum.count)});
}
}  // namespace

void bindHarmonics(lua_State* L) {
    lua_register(L, "cycle", cycle);
    lua_register(L, "harmonics", harmonics);
}
}  // namespace supple::music::detail

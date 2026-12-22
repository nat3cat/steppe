// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Cutting, joining and mixing buffers.
#include "buffer_binding.h"

namespace supple::music::detail {
using namespace binding;
namespace {

// Shape

// A whole position in a buffer of `size`, one-based; negative counts from
// the end. Returns 0 when it is outside the buffer.
std::size_t position(double p, double size) {
    if (p < 0) p += size + 1;
    return p >= 1 && p <= size ? static_cast<std::size_t>(p) : 0;
}

// One-based and inclusive, like string.sub. Negative positions count from
// the end, so b:sub(-100) is the last hundred values.
int sub(lua_State* L) {
    arity(L, 2, 3, "use b:sub(first [, last]), one-based and inclusive");
    const auto* d = checkBuffer(L, 1);
    const double size = static_cast<double>(d->size());
    auto end = [&](int i, double fallback) {
        if (lua_isnoneornil(L, i)) return fallback;
        const double p = number(L, i);
        if (p != std::floor(p)) luaL_argerror(L, i, "use a whole position");
        return p < 0 ? size + p + 1 : p;
    };
    const double first = std::max(1., end(2, 1)), last = std::min(size, end(3, size));
    if (first > last)
        return misuse(L, "b:sub selects no values", "positions run from 1 to #b, or -#b to -1");
    const auto from = static_cast<std::size_t>(first) - 1;
    const auto n = static_cast<std::size_t>(last - first) + 1;
    const double width = d->complex ? 2 : 1;
    admitBuffer(L, width * static_cast<double>(n), 8 * width * static_cast<double>(n));
    return produceBuffer(L, "sub", [&] {
        auto out = make(L, n, d->rate, d->complex);
        const std::size_t w = d->complex ? 2 : 1;
        std::copy_n(d->values.begin() + static_cast<std::ptrdiff_t>(from * w), n * w,
                    out->values.begin());
        return out;
    });
}

// Gather: out[i] = b[idx[i]], with one-based positions and negative ones
// counting from the end, as in b:sub.
int take(lua_State* L) {
    arity(L, 2, 2, "use b:take(positions), e.g. b:take(buffer.array({1, 3, 5}))");
    const auto* d = checkBuffer(L, 1);
    const auto* idx = checkRealBuffer(L, 2);
    const double size = static_cast<double>(d->size());
    for (std::size_t i = 0; i < idx->size(); ++i) {
        const double p = idx->values[i];
        if (p != std::floor(p) || !position(p, size))
            return misuse(L,
                          "b:take position " + std::to_string(i + 1) + " is " + show(p) +
                              ", not a whole position in 1.." + show(size) + " or -" + show(size) +
                              "..-1",
                          "positions are one-based like b[i]; round them with :floor() + 1 "
                          "and keep them within #b");
    }
    const double width = d->complex ? 2 : 1;
    const double n = static_cast<double>(idx->size());
    admitBuffer(L, (width + 1) * n, 8 * width * n);
    return produceBuffer(L, "take", [&] {
        auto out = make(L, idx->size(), d->rate, d->complex);
        const std::size_t w = d->complex ? 2 : 1;
        for (std::size_t i = 0; i < idx->size(); ++i) {
            const std::size_t from = (position(idx->values[i], size) - 1) * w;
            for (std::size_t k = 0; k < w; ++k) out->values[i * w + k] = d->values[from + k];
        }
        return out;
    });
}

int pad(lua_State* L) {
    arity(L, 2, 3, "use b:pad(before [, after]) with zeros");
    const auto* d = checkBuffer(L, 1);
    constexpr const char* kPlace =
        "to place a sound at a position in a longer buffer, use buffer.mix(length, {{b, at}}); "
        "to shorten a buffer, use b:sub(1, n)";
    double counts[2] = {};
    for (int i = 2; i <= 3; ++i) {
        if (lua_isnoneornil(L, i)) continue;
        const double c = number(L, i);
        const char* side = i == 2 ? "before" : "after";
        if (c != std::floor(c))
            return badArgument(
                L, i, std::string(side) + " must be a whole count of zeros (got " + show(c) + ")",
                "round it, e.g. math.floor(seconds * b:rate())");
        if (c < 0)
            return badArgument(
                L, i,
                std::string(side) + " must be 0 or more: pad only adds zeros (got " + show(c) + ")",
                kPlace);
        counts[i - 2] = c;
    }
    const double width = d->complex ? 2 : 1;
    const double n = counts[0] + counts[1] + static_cast<double>(d->size());
    if (width * n > kMaxValues)
        return tooMany(L, "the padded buffer would hold too many values (" + show(n) + ")",
                       "keep each buffer within 16777216 values. To place sounds in a long buffer, "
                       "use buffer.mix(length, {{b, at}, ...})");
    admitBuffer(L, width * n, 8 * width * n);
    return produceBuffer(L, "pad", [&] {
        auto out = make(L, static_cast<std::size_t>(n), d->rate, d->complex);
        std::copy(d->values.begin(), d->values.end(),
                  out->values.begin() + static_cast<std::ptrdiff_t>(counts[0] * width));
        return out;
    });
}

int tile(lua_State* L) {
    arity(L, 2, 2, "use b:tile(times)");
    const auto* d = checkBuffer(L, 1);
    const auto times = count(L, 2, 1, kMaxValues, "repeat at least once");
    const double n = static_cast<double>(times) * static_cast<double>(d->values.size());
    if (n > kMaxValues) return tooMany(L, "the tiled buffer would hold too many values");
    admitBuffer(L, n, 8 * n);
    return produceBuffer(L, "tile", [&] {
        auto out = make(L, d->size() * times, d->rate, d->complex);
        for (std::size_t k = 0; k < times; ++k)
            std::copy(d->values.begin(), d->values.end(),
                      out->values.begin() + static_cast<std::ptrdiff_t>(k * d->values.size()));
        return out;
    });
}

int concat(lua_State* L) {
    const int parts = lua_gettop(L);
    if (parts < 1 || parts > 256) return misuse(L, "use buffer.concat(a, b, ...)", "join 1 to 256");
    std::vector<const BufferData*> list;
    double n = 0;
    for (int i = 1; i <= parts; ++i) {
        list.push_back(checkBuffer(L, i));
        if (list.back()->complex != list[0]->complex || list.back()->rate != list[0]->rate)
            return misuse(L, "buffer.concat needs parts of one kind and rate",
                          "resample or convert parts first");
        n += static_cast<double>(list.back()->values.size());
    }
    if (n > kMaxValues) return tooMany(L, "the joined buffer would hold too many values");
    admitBuffer(L, n, 8 * n);
    return produceBuffer(L, "buffer.concat", [&] {
        const bool complex = list[0]->complex;
        const auto values = static_cast<std::size_t>(n);
        auto out = make(L, complex ? values / 2 : values, list[0]->rate, complex);
        auto to = out->values.begin();
        for (const auto* d : list) to = std::copy(d->values.begin(), d->values.end(), to);
        return out;
    });
}

// One part of an overlap-add: a buffer, its gain and the frames of the
// result it writes.
struct Place {
    const BufferData* data;
    double at, gain;
    std::size_t from, to;
};
constexpr const char* kMixShape =
    "write each entry as {b, at} or {b, at, gain}, with at in "
    "frames from 0, e.g. math.floor(seconds * sample_rate)";
constexpr const char* kPartShape =
    "return b, at [, gain] from the function, with at in frames from 0, or nil to skip a part";
constexpr const char* kMixOverflow =
    "the sum overflowed: lower the gains or normalize the parts first";

// Checks the buffer, start and gain at three stack slots. The first part
// fixes `rate` when it is still 0; `total` is the result's length.
Place readPlace(lua_State* L, int slot, const std::string& label, const char* shape, double& rate,
                double total) {
    const auto* d = toBuffer(L, slot);
    const double at = lua_type(L, slot + 1) == LUA_TNUMBER ? lua_tonumber(L, slot + 1) : 0.5;
    const bool gainNumber = lua_isnil(L, slot + 2) || lua_type(L, slot + 2) == LUA_TNUMBER;
    const double gain = lua_isnil(L, slot + 2) ? 1 : lua_tonumber(L, slot + 2);
    if (!d) misuse(L, label + " needs a buffer first", shape);
    if (d->complex)
        misuse(L, label + " holds complex bins",
               "mix real buffers; turn bins back into samples with buffer.irfft first");
    if (at != std::floor(at) || std::abs(at) > kMaxValues)
        misuse(L, label + " needs a whole frame position 'at'", shape);
    if (!gainNumber || !std::isfinite(gain)) misuse(L, label + " needs a finite gain", shape);
    if (rate == 0) rate = d->rate;
    if (d->rate != rate)
        misuse(L, label + " has rate " + show(d->rate) + " Hz, not " + show(rate) + " Hz",
               "resample it with b:resample(rate) or relabel it with b:with_rate(rate)");
    const double from = std::clamp(at, 0., total);
    const double to = std::clamp(at + static_cast<double>(d->size()), 0., total);
    return {d, at, gain, static_cast<std::size_t>(from), static_cast<std::size_t>(to)};
}

// out[from:to] += gain * part, checking for cancellation as it goes.
void addPlace(std::vector<double>& out, const Place& p, Pacer& pace) {
    const auto offset = static_cast<std::ptrdiff_t>(p.at);
    pace.step(1);
    for (std::size_t from = p.from; from < p.to;) {
        const auto to = std::min(p.to, from + kCancelWork);
        for (std::size_t i = from; i < to; ++i)
            out[i] +=
                p.gain *
                p.data->values[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) - offset)];
        pace.step(to - from);
        from = to;
    }
}

// buffer.mix(length, count, fn [, rate]): the same overlap-add, with part i
// returned by fn(i) as b, at [, gain] (nil skips it). Only the result and
// the current part need to be alive, so a cloud of any number of grains fits
// in the memory of one grain.
int mixStream(lua_State* L, std::size_t length) {
    arity(L, 3, 4, "use buffer.mix(length, count, function(i) return b, at, gain end [, rate])");
    const auto parts = count(L, 2, 0, kMaxValues, "use a whole count of parts from 0");
    luaL_checktype(L, 3, LUA_TFUNCTION);
    double rate = lua_isnoneornil(L, 4) ? 0 : rateArgument(L, 4);
    const double total = static_cast<double>(length);
    admitBuffer(L, total, 8 * total);
    return produceBuffer(
        L, "buffer.mix",
        [&] {
            // The rate is settled by the first part; the bytes are live from
            // here on, so every allocation inside fn sees them.
            auto out = make(L, length, rate);
            Pacer pace(L);
            for (std::size_t i = 1; i <= parts; ++i) {
                lua_pushvalue(L, 3);
                lua_pushinteger(L, static_cast<lua_Integer>(i));
                lua_call(L, 1, 3);
                const int slot = lua_gettop(L) - 2;
                if (lua_isnil(L, slot)) {
                    lua_pop(L, 3);
                    admitBuffer(L, 0, 0);
                    continue;
                }
                const auto label = "buffer.mix part " + std::to_string(i);
                const auto place = readPlace(L, slot, label, kPartShape, rate, total);
                // 16 per part and the frames it writes, as for a list entry.
                admitBuffer(L, static_cast<double>(place.to - place.from), 0);
                addPlace(out->values, place, pace);
                const auto bytes = place.data->bytes;
                lua_pop(L, 3);
                releasePart(L, bytes);
            }
            out->rate = rate == 0 ? sampleRate(L) : rate;
            return out;
        },
        kMixOverflow);
}

// Overlap-add: a buffer of `length` zeros with each placed buffer, times its
// gain, added from frame `at` (0 is the start). Parts outside the result are
// cut. One allocation; work is the length plus the frames written.
int mix(lua_State* L) {
    const auto length = count(L, 1, 1, kMaxValues, "use a whole length of at least 1");
    if (lua_type(L, 2) == LUA_TNUMBER) return mixStream(L, length);
    arity(L, 2, 3, "use buffer.mix(length, {{b, at [, gain]}, ...} [, rate])");
    luaL_checktype(L, 2, LUA_TTABLE);
    double rate = lua_isnoneornil(L, 3) ? 0 : rateArgument(L, 3);
    const auto entries = static_cast<std::size_t>(lua_rawlen(L, 2));
    // Reading the entries and their scratch list are charged before the
    // list is allocated, so a huge table is refused rather than copied.
    const double scratch = static_cast<double>(sizeof(Place)) * static_cast<double>(entries);
    admitBuffer(L, 16 * static_cast<double>(entries), scratch);
    std::vector<Place> places;
    places.reserve(entries);
    Pacer pace(L);
    double written = 0;
    const double total = static_cast<double>(length);
    for (std::size_t i = 1; i <= entries; ++i) {
        pace.step(16);
        const auto label = "buffer.mix entry " + std::to_string(i);
        if (lua_rawgeti(L, 2, static_cast<lua_Integer>(i)) != LUA_TTABLE)
            return misuse(L, label + " is not a table", kMixShape);
        lua_rawgeti(L, -1, 1);
        lua_rawgeti(L, -2, 2);
        lua_rawgeti(L, -3, 3);
        // The entry table stays on the stack and keeps its buffer alive.
        places.push_back(readPlace(L, lua_gettop(L) - 2, label, kMixShape, rate, total));
        lua_pop(L, 4);
        written += static_cast<double>(places.back().to - places.back().from);
    }
    if (rate == 0) rate = sampleRate(L);
    // The entries were charged above; the scratch list is still alive.
    admitBuffer(L, total + written, 8 * total + scratch);
    return produceBuffer(
        L, "buffer.mix",
        [&] {
            auto out = make(L, length, rate);
            for (const auto& p : places) addPlace(out->values, p, pace);
            return out;
        },
        kMixOverflow);
}
}  // namespace

void binding::addShapes(lua_State* L) {
    method(L, "sub", guarded<sub>);
    method(L, "take", guarded<take>);
    method(L, "pad", guarded<pad>);
    method(L, "tile", guarded<tile>);
    method(L, "concat", guarded<concat>);
    method(L, "mix", guarded<mix>);
}

}  // namespace supple::music::detail

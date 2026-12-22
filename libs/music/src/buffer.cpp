// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Bounded numerical buffers for score code (ADR-0150).
//
// Lua is compiled as C++ here (third_party/CMakeLists.txt), so a Lua error is
// a C++ exception that runs destructors as it unwinds. A binding reads its
// arguments, charges the work with admitBuffer() before allocating, computes
// into a shared_ptr<BufferData> inside produceBuffer() and lets that push the
// handle. Every error is an ordinary Lua error with a code and hint.
// Bindings are registered through guarded<>, which turns std::bad_alloc into
// music.memory and catches nothing else: a catch-all would swallow Lua's
// own errors, which are exceptions too.
#include "buffer_binding.h"

#include <supple/dsp/dsp.h>
#include <supple/dsp/kernels.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <complex>
#include <numbers>
#include <string_view>
#include <vector>

namespace supple::music::detail {
using namespace binding;
namespace {
std::atomic<std::int64_t> allBytes{0};
}

std::int64_t liveBufferBytes() { return allBytes.load(); }

namespace {
// Owns a played buffer and its pool share. Members are destroyed in reverse
// order, so the values are freed before the bytes return to the pool.
struct Held {
    Reservation share;
    std::shared_ptr<const BufferData> data;
};
}  // namespace

void holdPlayedBuffers(std::vector<std::shared_ptr<const BufferData>>& buffers,
                       Reservation& evaluation) {
    if (!evaluation.bytes()) return;
    // admitBuffer keeps every live byte, and so the played ones, within it.
    for (auto& d : buffers) {
        auto held = std::make_shared<Held>();
        held->share = evaluation.split(d->bytes);
        held->data = std::move(d);
        d = std::shared_ptr<const BufferData>(held, held->data.get());
    }
}

BufferData::BufferData(std::size_t count, double sampleRate, bool isComplex,
                       std::shared_ptr<BufferLedger> account)
    : values(isComplex ? 2 * count : count),
      rate(sampleRate),
      complex(isComplex),
      ledger(std::move(account)),
      bytes(values.size() * sizeof(double)) {
    allBytes += static_cast<std::int64_t>(bytes);
    if (ledger) {
        ledger->live += bytes;
        ledger->peak = std::max(ledger->peak, ledger->live);
    }
}

BufferData::~BufferData() {
    allBytes -= static_cast<std::int64_t>(bytes);
    if (ledger) ledger->live -= bytes;
}

namespace {
constexpr double kTau = 2 * std::numbers::pi;

struct Handle {
    std::shared_ptr<const BufferData> data;
};

// The first non-finite value, as a one-based position, or 0.
std::size_t firstNonFinite(const BufferData& d) {
    for (std::size_t i = 0; i < d.values.size(); ++i)
        if (!std::isfinite(d.values[i])) return (d.complex ? i / 2 : i) + 1;
    return 0;
}
}  // namespace

// ---------------------------------------------------------------------------
// Shared helpers (buffer.h)

const BufferData* toBuffer(lua_State* L, int index) {
    auto* h = static_cast<Handle*>(luaL_testudata(L, index, kBufferType));
    return h && h->data ? h->data.get() : nullptr;
}

const BufferData* checkBuffer(lua_State* L, int index) {
    if (const auto* d = toBuffer(L, index)) return d;
    if (luaL_testudata(L, index, kSignal))
        misuse(L, "expected a buffer, not a signal",
               "a signal is computed while a note plays. Build data with buffer.*");
    luaL_argerror(L, index, "expected a buffer, e.g. buffer.zeros(16)");
    return nullptr;
}

const BufferData* checkRealBuffer(lua_State* L, int index) {
    const auto* d = checkBuffer(L, index);
    if (d->complex)
        misuse(L, "this operation needs a real buffer",
               "take X:real(), X:imag(), X:abs() or X:angle() of complex bins first");
    return d;
}

int bufferError(lua_State* L, const char* code, const std::string& message, const char* hint) {
    builder(L).errorHint = hint;
    return fail(L, code, message.c_str());
}
int bufferCancelled(lua_State* L) {
    return bufferError(L, "job.cancelled", "music buffer work cancelled", "retry when ready");
}

int outOfMemory(lua_State* L) {
    return bufferError(L, "music.memory", "out of memory while computing a buffer",
                       "use shorter buffers");
}

// Work units count element operations; bytes count the result and the
// largest scratch space the kernel allocates.
void admitBuffer(lua_State* L, double work, double bytes) {
    auto& b = builder(L);
    if (b.cancelled && b.cancelled()) bufferCancelled(L);
    work += 16;
    // One buffer never holds more than kMaxValues, whatever the budget.
    const auto refuse = [&](const std::string& message, const char* hint) {
        bufferError(L, "music.limit", message, b.budgetHint(hint).c_str());
    };
    const auto limit = b.budget.bufferWork;
    const auto memory = b.budget.bufferBytes;
    if (!(work <= static_cast<double>(limit - b.bufferWork)))
        refuse("buffer work limit reached (" + millions(limit) + " units)",
               "use shorter buffers, fewer FFT frames or a smaller convolution. Place many "
               "sounds in one long buffer with buffer.mix(length, {{b, at}, ...}), not with "
               "pad and +");
    b.bufferWork += static_cast<std::uint64_t>(work);
    if (!(bytes <= static_cast<double>(memory)))
        refuse("a buffer operation needs more than " + mebibytes(memory),
               "slice the input or process it in shorter sections");
    const auto over = [&](std::size_t most) {
        return static_cast<double>(b.bufferLedger->live) + bytes > static_cast<double>(most);
    };
    if (over(b.bufferAllowance)) {
        // Lua sees only a small handle. Collect unreachable buffers once
        // before refusing, so a loop that drops its old values keeps going.
        lua_gc(L, LUA_GCCOLLECT);
        ++b.bufferCollections;
    }
    if (over(memory))
        refuse("buffers alive at once would exceed " + mebibytes(memory),
               "drop references to buffers you no longer need, or slice long recordings");
    if (over(b.bufferAllowance)) {
        auto share = Reservation::take(memory, "this score's buffers");
        if (!share) fail(L, std::move(share).error());
        b.bufferShare = std::move(*share);
        b.bufferAllowance = memory;
    }
}

std::shared_ptr<BufferData> newBuffer(lua_State* L, std::size_t count, double rate, bool complex) {
    return std::make_shared<BufferData>(count, rate, complex, builder(L).bufferLedger);
}

int pushBuffer(lua_State* L, std::shared_ptr<BufferData> data, const char* what, const char* hint) {
    if (!data) return misuse(L, "internal buffer error", "report this");
    if (const auto at = firstNonFinite(*data))
        return misuse(
            L, std::string(what) + " produced a non-finite value at index " + std::to_string(at),
            hint ? hint
                 : "avoid log or db of zero, division by zero and overflowing powers; "
                   "add a small floor such as (x:abs() + 1e-9)");
    auto* h = static_cast<Handle*>(lua_newuserdatauv(L, sizeof(Handle), 0));
    new (h) Handle{std::move(data)};
    luaL_setmetatable(L, kBufferType);
    ++builder(L).buffersCreated;
    return 1;
}

namespace {

// ---------------------------------------------------------------------------
// Constructors

int constant(lua_State* L) {
    const int kind = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    if (kind == 2)
        arity(L, 2, 2, "use buffer.full(count, value)");
    else
        arity(L, 1, 1, kind ? "use buffer.ones(count)" : "use buffer.zeros(count)");
    const auto n = count(L, 1, 1, kMaxValues, "use a whole count of at least 1");
    const double value = kind == 2 ? number(L, 2) : kind;
    admitBuffer(L, static_cast<double>(n), 8. * static_cast<double>(n));
    return produceBuffer(L, "buffer.full", [&] {
        auto out = make(L, n, sampleRate(L));
        std::fill(out->values.begin(), out->values.end(), value);
        return out;
    });
}

int array(lua_State* L) {
    arity(L, 1, 1, "use buffer.array({0.5, -0.25, 1})");
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto n = static_cast<std::size_t>(lua_rawlen(L, 1));
    if (n < 1) return misuse(L, "buffer.array needs at least one number", "use {0}");
    if (static_cast<double>(n) > kMaxValues)
        return tooMany(L, "too many values", "use at most 16777216 values");
    admitBuffer(L, 2. * static_cast<double>(n), 8. * static_cast<double>(n));
    return produceBuffer(L, "buffer.array", [&] {
        auto out = make(L, n, sampleRate(L));
        for (std::size_t i = 0; i < n; ++i) {
            lua_rawgeti(L, 1, static_cast<lua_Integer>(i + 1));
            const bool ok = lua_type(L, -1) == LUA_TNUMBER && std::isfinite(lua_tonumber(L, -1));
            out->values[i] = lua_tonumber(L, -1);
            lua_pop(L, 1);
            if (!ok) misuse(L, "buffer.array needs a list of finite numbers", "remove gaps");
        }
        return out;
    });
}

int timeline(lua_State* L) {
    arity(L, 1, 2, "use buffer.time(seconds [, rate])");
    const double rate = lua_isnoneornil(L, 2) ? sampleRate(L) : rateArgument(L, 2);
    const double seconds = range(L, 1, 0, 86400, "use 0 to 86400 seconds");
    const double frames = std::round(seconds * rate);
    if (frames < 1) return misuse(L, "buffer.time needs at least one frame", "use a longer span");
    if (frames > kMaxValues)
        return tooMany(L, "buffer.time would hold too many values", "use at most 16777216 frames");
    const auto n = static_cast<std::size_t>(frames);
    admitBuffer(L, frames, 8 * frames);
    return produceBuffer(L, "buffer.time", [&] {
        auto out = make(L, n, rate);
        for (std::size_t i = 0; i < n; ++i) out->values[i] = static_cast<double>(i) / rate;
        return out;
    });
}

int linspace(lua_State* L) {
    arity(L, 3, 3, "use buffer.linspace(start, stop, count)");
    const double first = number(L, 1), last = number(L, 2);
    const auto n = count(L, 3, 1, kMaxValues, "use a whole count of at least 1");
    admitBuffer(L, static_cast<double>(n), 8. * static_cast<double>(n));
    return produceBuffer(L, "buffer.linspace", [&] {
        auto out = make(L, n, sampleRate(L));
        const double step = n > 1 ? (last - first) / static_cast<double>(n - 1) : 0;
        for (std::size_t i = 0; i < n; ++i) out->values[i] = first + static_cast<double>(i) * step;
        if (n > 1) out->values[n - 1] = last;
        return out;
    });
}

int arange(lua_State* L) {
    arity(L, 1, 3, "use buffer.arange(stop) or buffer.arange(start, stop [, step])");
    const bool one = lua_gettop(L) == 1;
    const double first = one ? 0 : number(L, 1), last = one ? number(L, 1) : number(L, 2);
    const double step = lua_gettop(L) == 3 ? number(L, 3) : 1;
    if (step == 0) return misuse(L, "buffer.arange needs a nonzero step", "use step 1");
    const double frames = std::ceil((last - first) / step);
    if (!(frames >= 1)) return misuse(L, "buffer.arange is empty", "check start, stop and step");
    if (frames > kMaxValues)
        return tooMany(L, "buffer.arange would hold too many values",
                       "use at most 16777216 values");
    const auto n = static_cast<std::size_t>(frames);
    admitBuffer(L, frames, 8 * frames);
    return produceBuffer(L, "buffer.arange", [&] {
        auto out = make(L, n, sampleRate(L));
        for (std::size_t i = 0; i < n; ++i) out->values[i] = first + static_cast<double>(i) * step;
        return out;
    });
}

// Independent of rand() and of every signal's noise. The same score seed
// and buffer seed always give the same values on every platform.
int noise(lua_State* L) {
    const bool normal = lua_tointeger(L, lua_upvalueindex(1)) != 0;
    arity(L, 1, 2,
          normal ? "use buffer.normal(count [, seed])" : "use buffer.noise(count [, seed])");
    const auto n = count(L, 1, 1, kMaxValues, "use a whole count of at least 1");
    const double seed =
        lua_isnoneornil(L, 2) ? 0 : range(L, 2, 0, 2147483647, "use a seed from 0 to 2147483647");
    if (seed != std::floor(seed)) return luaL_argerror(L, 2, "use a whole seed");
    admitBuffer(L, 4. * static_cast<double>(n), 8. * static_cast<double>(n));
    return produceBuffer(L, "buffer.noise", [&] {
        auto out = make(L, n, sampleRate(L));
        std::uint64_t state = (static_cast<std::uint64_t>(builder(L).context.seed) << 32) ^
                              static_cast<std::uint64_t>(seed) ^ 0x6275666665720000ULL;
        for (auto& v : out->values) {
            if (!normal) {
                v = 2 * randomUnit(state) - 1;
                continue;
            }
            const double u = 1 - randomUnit(state), w = randomUnit(state);
            v = std::sqrt(-2 * std::log(u)) * std::cos(kTau * w);
        }
        return out;
    });
}

int hann(lua_State* L) {
    arity(L, 1, 1, "use buffer.hann(count)");
    const auto n = count(L, 1, 1, kMaxValues, "use a whole count of at least 1");
    admitBuffer(L, 4. * static_cast<double>(n), 8. * static_cast<double>(n));
    return produceBuffer(L, "buffer.hann", [&] {
        auto out = make(L, n, sampleRate(L));
        for (std::size_t i = 0; i < n; ++i) out->values[i] = dsp::kernel::hann(i, n);
        return out;
    });
}

// The bound recording as numbers. 0 mixes stereo to mono, 1 and 2 pick a
// side, and a mono recording answers every channel with its only one.
int input(lua_State* L) {
    arity(L, 0, 3, "use buffer.input([channel, start_seconds, duration_seconds])");
    const auto& in = material(L);
    const double channel = lua_isnoneornil(L, 1) ? 0 : number(L, 1);
    if (channel != 0 && channel != 1 && channel != 2)
        return luaL_argerror(L, 1, "choose 0 for mono, 1 for left or 2 for right");
    const double start = lua_isnoneornil(L, 2) ? 0 : range(L, 2, 0, 86400, "use 0..86400 s");
    const double total = static_cast<double>(in.frames());
    const double first = std::min(total, std::round(start * in.sampleRate));
    const double duration = lua_isnoneornil(L, 3)
                                ? (total - first) / in.sampleRate
                                : range(L, 3, 0, 86400, "use a duration of 0..86400 s");
    const double frames = std::min(total - first, std::round(duration * in.sampleRate));
    if (frames < 1)
        return misuse(L, "this range of the input holds no frames",
                      "choose a start before input_seconds and a positive duration");
    if (frames > kMaxValues)
        return tooMany(L, "the input range would hold too many values",
                       "read at most 16777216 frames at once");
    admitBuffer(L, 2 * frames, 8 * frames);
    const auto from = static_cast<std::size_t>(first), n = static_cast<std::size_t>(frames);
    const int side = static_cast<int>(channel);
    return produceBuffer(L, "buffer.input", [&] {
        auto out = make(L, n, in.sampleRate);
        const bool stereo = in.channelCount() > 1;
        const auto& left = in.channels[0];
        const auto& right = in.channels[stereo ? 1 : 0];
        for (std::size_t i = 0; i < n; ++i) {
            const double l = static_cast<double>(left[from + i]),
                         r = static_cast<double>(right[from + i]);
            out->values[i] = side == 1 ? l : side == 2 ? r : stereo ? .5 * (l + r) : l;
        }
        if (firstNonFinite(*out))
            bufferError(L, "music.input", "input contains a non-finite sample",
                        "repair or replace the recording");
        return out;
    });
}

int makeComplex(lua_State* L) {
    const bool polar = lua_tointeger(L, lua_upvalueindex(1)) != 0;
    arity(L, 1, 2, polar ? "use buffer.polar(magnitude, phase)" : "use buffer.complex(re [, im])");
    const auto* x = checkRealBuffer(L, 1);
    const auto* y = lua_isnoneornil(L, 2) ? nullptr : checkRealBuffer(L, 2);
    if (polar && !y) return luaL_argerror(L, 2, "expected a phase buffer");
    if (y && (y->size() != x->size() || y->rate != x->rate))
        return misuse(L, "both parts need the same length and rate",
                      "slice or resample one part first");
    const double n = static_cast<double>(x->size());
    admitBuffer(L, 4 * n, 16 * n);
    return produceBuffer(L, polar ? "buffer.polar" : "buffer.complex", [&] {
        auto out = make(L, x->size(), x->rate, true);
        for (std::size_t i = 0; i < x->size(); ++i) {
            const double a = x->values[i], c = y ? y->values[i] : 0;
            out->values[2 * i] = polar ? a * std::cos(c) : a;
            out->values[2 * i + 1] = polar ? a * std::sin(c) : c;
        }
        return out;
    });
}

int frequencies(lua_State* L) {
    const bool half = lua_tointeger(L, lua_upvalueindex(1)) != 0;
    arity(L, 1, 2,
          half ? "use buffer.rfftfreq(size [, rate])" : "use buffer.fftfreq(size [, rate])");
    const auto size = count(L, 1, 1, kMaxValues, "use a whole FFT size of at least 1");
    const double rate = lua_isnoneornil(L, 2) ? sampleRate(L) : rateArgument(L, 2);
    const auto n = half ? size / 2 + 1 : size;
    admitBuffer(L, static_cast<double>(n), 8. * static_cast<double>(n));
    return produceBuffer(L, "buffer.fftfreq", [&] {
        auto out = make(L, n, rate);
        const double step = rate / static_cast<double>(size);
        for (std::size_t k = 0; k < n; ++k) {
            const double bin = !half && k > (size - 1) / 2
                                   ? static_cast<double>(k) - static_cast<double>(size)
                                   : static_cast<double>(k);
            out->values[k] = bin * step;
        }
        return out;
    });
}

// ---------------------------------------------------------------------------
// Inspection

int length(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(checkBuffer(L, 1)->size()));
    return 1;
}

int index(lua_State* L) {
    const auto* d = checkBuffer(L, 1);
    if (lua_type(L, 2) == LUA_TSTRING) {
        lua_pushvalue(L, 2);
        if (lua_rawget(L, lua_upvalueindex(1)) != LUA_TNIL) return 1;
        return misuse(L, std::string("buffers have no method '") + lua_tostring(L, 2) + "'",
                      "see the buffer guide for the list of methods");
    }
    const double i = lua_type(L, 2) == LUA_TNUMBER ? lua_tonumber(L, 2) : 0.5;
    if (i != std::floor(i))
        return misuse(L, "index a buffer with a whole number from 1", "use b[1] or b:sub(i, j)");
    if (i < 1 || i > static_cast<double>(d->size())) {
        lua_pushnil(L);  // like a Lua list, so ipairs(b) stops at the end
        return 1;
    }
    if (d->complex)
        return misuse(L, "complex bins have two parts",
                      "read X:real()[k] and X:imag()[k], or X:abs()[k]");
    lua_pushnumber(L, d->values[static_cast<std::size_t>(i) - 1]);
    return 1;
}

int assign(lua_State* L) {
    return misuse(L, "buffers cannot be changed in place",
                  "compute a new buffer, e.g. b * mask, buffer.where(mask, a, b) or "
                  "buffer.concat(a, b)");
}

// Only buffer handles carry this finalizer, including during lua_close.
int collect(lua_State* L) {
    static_cast<Handle*>(lua_touserdata(L, 1))->~Handle();
    return 0;
}

int rateOf(lua_State* L) {
    arity(L, 1, 1, "use b:rate()");
    lua_pushnumber(L, checkBuffer(L, 1)->rate);
    return 1;
}
int secondsOf(lua_State* L) {
    arity(L, 1, 1, "use b:seconds()");
    const auto* d = checkBuffer(L, 1);
    lua_pushnumber(L, static_cast<double>(d->size()) / d->rate);
    return 1;
}
int isComplex(lua_State* L) {
    arity(L, 1, 1, "use b:is_complex()");
    lua_pushboolean(L, checkBuffer(L, 1)->complex);
    return 1;
}

// Peak magnitude and RMS. Each magnitude is divided by the peak before it
// is squared, so a buffer of 1e200 has an RMS of 1e200 rather than an
// overflowed sum, and the RMS never exceeds the peak. Real buffers are
// finite, so only a complex magnitude (hypot of two huge parts) can fail.
struct Level {
    double peak = 0, rms = 0;
};
double magnitude(const BufferData& d, std::size_t i) {
    return d.complex ? std::hypot(d.values[2 * i], d.values[2 * i + 1]) : std::abs(d.values[i]);
}
bool level(const BufferData& d, Level& out) {
    const std::size_t n = d.size();
    double peak = 0;
    for (std::size_t i = 0; i < n; ++i) peak = std::max(peak, magnitude(d, i));
    if (!std::isfinite(peak)) return false;
    double squares = 0;
    if (peak > 0)
        for (std::size_t i = 0; i < n; ++i) {
            const double r = magnitude(d, i) / peak;
            squares += r * r;
        }
    out.peak = peak;
    out.rms = peak > 0 ? std::min(peak, peak * std::sqrt(squares / static_cast<double>(n))) : 0;
    return std::isfinite(out.rms);
}

int statistic(lua_State* L) {
    enum { Sum, Mean, Min, Max, Peak, Rms, Var, Std, Argmin, Argmax };
    const int kind = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    arity(L, 1, 1, "use b:sum(), b:mean(), b:peak() and so on");
    const auto& v = checkRealBuffer(L, 1)->values;
    const double n = static_cast<double>(v.size());
    admitBuffer(L, 3 * n, 0);
    double min = v[0], max = v[0], peak = 0, sum = 0;
    std::size_t argmin = 0, argmax = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] < min) min = v[i], argmin = i;
        if (v[i] > max) max = v[i], argmax = i;
        peak = std::max(peak, std::abs(v[i]));
        sum += v[i];
    }
    if (kind == Argmin || kind == Argmax) {
        lua_pushinteger(L, static_cast<lua_Integer>((kind == Argmin ? argmin : argmax) + 1));
        return 1;
    }
    // Mean, RMS and variance work in units of the peak, so they stay exact
    // where the plain sum of values or of squares would overflow.
    double mean = 0, squares = 0, spread = 0;
    if (peak > 0) {
        for (const double x : v) {
            mean += x / peak;
            squares += (x / peak) * (x / peak);
        }
        mean /= n;
        squares /= n;
        if (kind == Var || kind == Std) {
            for (const double x : v) spread += (x / peak - mean) * (x / peak - mean);
            spread /= n;
        }
    }
    const double deviation = peak * std::sqrt(spread);
    const double results[] = {sum,
                              std::clamp(peak * mean, min, max),
                              min,
                              max,
                              peak,
                              std::min(peak, peak * std::sqrt(squares)),
                              deviation * deviation,
                              deviation};
    const double result = results[kind];
    if (!std::isfinite(result))
        return misuse(L, "the statistic is too large to represent",
                      "scale the buffer down first, e.g. b / b:peak()");
    lua_pushnumber(L, result);
    return 1;
}

int dot(lua_State* L) {
    arity(L, 2, 2, "use buffer.dot(a, b)");
    const auto *x = checkRealBuffer(L, 1), *y = checkRealBuffer(L, 2);
    if (x->size() != y->size())
        return misuse(L, "buffer.dot needs equal lengths", "slice the longer buffer");
    admitBuffer(L, static_cast<double>(x->size()), 0);
    double sum = 0;
    for (std::size_t i = 0; i < x->values.size(); ++i) sum += x->values[i] * y->values[i];
    if (!std::isfinite(sum)) return misuse(L, "buffer.dot overflowed", "scale the inputs down");
    lua_pushnumber(L, sum);
    return 1;
}

int info(lua_State* L) {
    arity(L, 1, 1, "use b:info()");
    const auto* d = checkBuffer(L, 1);
    admitBuffer(L, 2. * static_cast<double>(d->values.size()), 0);
    Level stats;
    if (!level(*d, stats))
        return misuse(L, "b:info() magnitudes are too large to represent",
                      "scale the bins down first, e.g. X / X:abs():peak()");
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, static_cast<lua_Integer>(d->size()));
    lua_setfield(L, -2, "length");
    lua_pushnumber(L, d->rate);
    lua_setfield(L, -2, "rate");
    lua_pushnumber(L, static_cast<double>(d->size()) / d->rate);
    lua_setfield(L, -2, "seconds");
    lua_pushboolean(L, d->complex);
    lua_setfield(L, -2, "complex");
    lua_pushnumber(L, stats.peak);
    lua_setfield(L, -2, "peak");
    lua_pushnumber(L, stats.rms);
    lua_setfield(L, -2, "rms");
    return 1;
}

int toTable(lua_State* L) {
    arity(L, 1, 1, "use b:table()");
    const auto* d = checkRealBuffer(L, 1);
    if (d->size() > 65536)
        return tooMany(L, "b:table() returns at most 65536 numbers",
                       "slice the buffer, or keep working with buffer functions");
    admitBuffer(L, static_cast<double>(d->size()), 0);
    lua_createtable(L, static_cast<int>(d->size()), 0);
    for (std::size_t i = 0; i < d->size(); ++i) {
        lua_pushnumber(L, d->values[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

// ---------------------------------------------------------------------------
// Reading at fractional positions

// The value b:play(position) gives at `frame` (position times the rate):
// four-point Catmull-Rom with zeros outside [0, #b), written as render.cpp's
// reader so data and playback agree bit for bit. Checked before converting
// to an integer, so any finite position is safe.
double cubicAt(const std::vector<double>& v, double frame) {
    if (!(frame >= 0 && frame < static_cast<double>(v.size()))) return 0.;
    const auto i = static_cast<std::size_t>(frame);
    const double t = frame - static_cast<double>(i);
    const double a = i == 0 ? 0. : v[i - 1];
    const double c = i + 1 >= v.size() ? 0. : v[i + 1];
    const double d = i + 2 >= v.size() ? 0. : v[i + 2];
    return dsp::kernel::catmullRom(a, v[i], c, d, t);
}

// b:read(position): what b:play(position) would play, as data. Positions
// are seconds (a number or a real buffer); the result takes their rate.
// This is the gather for pitched grains, varispeed and scrubbing, where
// resample or interp would cost a table or a search per call.
int read(lua_State* L) {
    arity(L, 2, 2, "use b:read(position_seconds), e.g. x:read(buffer.time(0.1) * 1.5 + 0.25)");
    const auto* d = checkBuffer(L, 1);
    if (d->complex)
        return misuse(L, "complex bins cannot be read at a position",
                      "turn them back into samples with buffer.irfft or buffer.istft");
    if (lua_type(L, 2) == LUA_TNUMBER) {
        const double at = number(L, 2);
        admitBuffer(L, 4, 0);
        lua_pushnumber(L, cubicAt(d->values, at * d->rate));
        return 1;
    }
    if (luaL_testudata(L, 2, kSignal))
        return misuse(L, "b:read takes positions as data, not a signal",
                      "to hear a buffer at a moving position use b:play(position)");
    const auto* p = checkRealBuffer(L, 2);
    const double n = static_cast<double>(p->size());
    admitBuffer(L, 4 * n, 8 * n);
    return produceBuffer(L, "read", [&] {
        auto out = make(L, p->size(), p->rate);
        for (std::size_t i = 0; i < p->size(); ++i)
            out->values[i] = cubicAt(d->values, p->values[i] * d->rate);
        return out;
    });
}

// ---------------------------------------------------------------------------
// Playback

// A signal that reads this buffer at a position in seconds, with the same
// cubic interpolation as sample(). Outside the buffer it is silent.
int play(lua_State* L) {
    arity(L, 2, 2, "use b:play(position_seconds), e.g. ir:play(t)");
    const auto* d = checkBuffer(L, 1);
    if (d->complex)
        return misuse(L, "complex bins cannot be played",
                      "turn them back into samples with buffer.irfft or buffer.istft");
    const int position = signal(L, 2);
    auto& b = builder(L);
    const auto found = b.playedBuffers.find(d);
    int slot = found == b.playedBuffers.end() ? -1 : found->second;
    if (slot < 0) {
        if (b.plan.buffers.size() >= kBufferPlays)
            return tooMany(L, "voices can play at most 64 distinct buffers",
                           "combine buffers with buffer.concat or buffer.mix and play sections "
                           "by position");
        admitBuffer(L, 2. * static_cast<double>(d->size()), 0);
        // Score::buffers reaches JSON, so its statistics must stay finite.
        Level stats;
        if (!level(*d, stats))
            return misuse(L, "the buffer's level is too large to represent",
                          "scale the buffer down before playing it");
        const auto* h = static_cast<Handle*>(luaL_checkudata(L, 1, kBufferType));
        const int at = line(L);
        b.plan.buffers.push_back(h->data);
        slot = static_cast<int>(b.plan.buffers.size()) - 1;
        b.playedBuffers.emplace(d, slot);
        b.plan.score.buffers.push_back(
            {at, static_cast<std::int64_t>(d->size()), d->rate, stats.peak, stats.rms});
    }
    return pushOperation(L, {Op::Play, position, -1, static_cast<double>(slot)});
}

}  // namespace

void bindBuffers(lua_State* L) {
    lua_newtable(L);  // namespace
    lua_pushcfunction(L, guarded<renderBuffer>);
    lua_setfield(L, -2, "render");
    lua_newtable(L);  // methods
    method(L, "zeros", guarded<constant>, 0);
    method(L, "ones", guarded<constant>, 1);
    method(L, "full", guarded<constant>, 2);
    method(L, "array", guarded<array>);
    method(L, "time", guarded<timeline>);
    method(L, "linspace", guarded<linspace>);
    method(L, "arange", guarded<arange>);
    method(L, "noise", guarded<noise>, 0);
    method(L, "normal", guarded<noise>, 1);
    method(L, "hann", guarded<hann>);
    method(L, "input", guarded<input>);
    method(L, "complex", guarded<makeComplex>, 0);
    method(L, "polar", guarded<makeComplex>, 1);
    method(L, "rfftfreq", guarded<frequencies>, 1);
    method(L, "fftfreq", guarded<frequencies>, 0);
    method(L, "rate", guarded<rateOf>);
    method(L, "seconds", guarded<secondsOf>);
    method(L, "is_complex", guarded<isComplex>);
    method(L, "info", guarded<info>);
    method(L, "table", guarded<toTable>);
    constexpr const char* stats[] = {"sum", "mean", "min", "max",    "peak",
                                     "rms", "var",  "std", "argmin", "argmax"};
    for (int i = 0; i < 10; ++i) method(L, stats[i], guarded<statistic>, i);
    method(L, "dot", guarded<dot>);
    addMath(L);
    addShapes(L);
    addTransforms(L);
    method(L, "read", guarded<read>);
    method(L, "play", guarded<play>);
    // Stack: namespace, methods.
    luaL_newmetatable(L, kBufferType);
    lua_pushvalue(L, -2);
    lua_pushcclosure(L, guarded<index>, 1);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, guarded<assign>);
    lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, guarded<length>);
    lua_setfield(L, -2, "__len");
    lua_pushcfunction(L, collect);
    lua_setfield(L, -2, "__gc");
    addOperators(L);
    lua_pop(L, 2);  // metatable, methods
    lua_setglobal(L, "buffer");
}

}  // namespace supple::music::detail

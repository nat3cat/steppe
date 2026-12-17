// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Bounded numerical buffers for score code (ADR-0150).
//
// Lua 5.4 is built as C here, so lua_error unwinds with longjmp and skips
// C++ destructors. Every binding follows one shape: read arguments and
// charge the work while only trivially destructible locals exist, create
// the result handle, compute inside a closed C++ scope that records any
// failure in a plain Fault, and raise only after that scope has ended.
#include "compiler.h"

#include <supple/dsp/dsp.h>
#include <supple/dsp/kernels.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <new>
#include <numbers>
#include <string_view>
#include <type_traits>

namespace supple::music::detail {
namespace {
std::atomic<std::int64_t> allBytes{0};
}

std::int64_t liveBufferBytes() { return allBytes.load(); }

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
using Complex = std::complex<double>;
using Data = std::shared_ptr<BufferData>;
constexpr double kMaxValues = static_cast<double>(kBufferBytes / sizeof(double));
constexpr double kTau = 2 * std::numbers::pi;

struct Handle {
    std::shared_ptr<const BufferData> data;
};
static_assert(std::is_trivially_destructible_v<const BufferData*>);

// Everything a failed computation reports, with no destructor to skip.
struct Fault {
    const char* code = nullptr;
    char message[256] = {};
    char hint[192] = {};
    explicit operator bool() const { return code != nullptr; }
    void set(const char* c, const char* text, const char* help) {
        code = c;
        std::snprintf(message, sizeof message, "%s", text);
        std::snprintf(hint, sizeof hint, "%s", help);
    }
};
static_assert(std::is_trivially_destructible_v<Fault>);

int raise(lua_State* L, const Fault& f) {
    auto& b = builder(L);
    b.errorCode = f.code;
    b.errorHint = f.hint;
    return luaL_error(L, "%s", f.message);
}
int refuse(lua_State* L, const char* code, const char* message, const char* hint) {
    auto& b = builder(L);
    b.errorCode = code;
    b.errorHint = hint;
    return luaL_error(L, "%s", message);
}
int misuse(lua_State* L, const char* message, const char* hint) {
    return refuse(L, "music.buffer", message, hint);
}

const BufferData* optional(lua_State* L, int index) {
    auto* h = static_cast<Handle*>(luaL_testudata(L, index, kBufferType));
    return h && h->data ? h->data.get() : nullptr;
}
const BufferData* check(lua_State* L, int index) {
    if (auto* d = optional(L, index)) return d;
    if (luaL_testudata(L, index, kSignal))
        misuse(L, "expected a buffer, not a signal",
               "a signal is computed while a note plays. Build data with buffer.*");
    luaL_argerror(L, index, "expected a buffer, e.g. buffer.zeros(16)");
    return nullptr;
}
const BufferData* real(lua_State* L, int index) {
    const auto* d = check(L, index);
    if (d->complex)
        misuse(L, "this operation needs a real buffer",
               "take X:real(), X:imag(), X:abs() or X:angle() of complex bins first");
    return d;
}
// A positive whole number of values, checked before any allocation.
std::size_t count(lua_State* L, int index, double least, double most, const char* what) {
    const double n = number(L, index);
    if (n != std::floor(n)) luaL_argerror(L, index, what);
    if (n < least) luaL_argerror(L, index, what);
    if (n > most && most < kMaxValues) luaL_argerror(L, index, what);
    if (n > most)
        refuse(L, "music.limit", "a buffer would hold too many values",
               "keep each buffer within 16777216 values (128 MiB) and slice long recordings");
    return static_cast<std::size_t>(n);
}
double rateArgument(lua_State* L, int index) {
    return range(L, index, 1, 768000, "use a sample rate from 1 to 768000 Hz");
}

// Charge before working. Work units count element operations; bytes count
// the result and the largest scratch space the kernel allocates.
void admit(lua_State* L, double work, double bytes) {
    auto& b = builder(L);
    if (b.cancelled && b.cancelled())
        refuse(L, "job.cancelled", "music buffer work cancelled", "retry when ready");
    work += 16;
    if (!(work <= static_cast<double>(kBufferWork - b.bufferWork)))
        refuse(L, "music.limit", "buffer work limit reached (600 million units)",
               "use shorter buffers, fewer FFT frames or a smaller convolution");
    b.bufferWork += static_cast<std::uint64_t>(work);
    if (!(bytes <= static_cast<double>(kBufferBytes)))
        refuse(L, "music.limit", "a buffer operation needs more than 128 MiB",
               "slice the input or process it in shorter sections");
    const auto& ledger = *b.bufferLedger;
    if (static_cast<double>(ledger.live) + bytes > static_cast<double>(kBufferBytes)) {
        // Lua sees only a small handle. Collect unreachable buffers once
        // before refusing, so a loop that drops its old values keeps going.
        lua_gc(L, LUA_GCCOLLECT);
        ++b.bufferCollections;
    }
    if (static_cast<double>(ledger.live) + bytes > static_cast<double>(kBufferBytes))
        refuse(L, "music.limit", "buffers alive at once would exceed 128 MiB",
               "drop references to buffers you no longer need, or slice long recordings");
}

Handle* fresh(lua_State* L) {
    auto* h = static_cast<Handle*>(lua_newuserdatauv(L, sizeof(Handle), 0));
    new (h) Handle{};
    luaL_setmetatable(L, kBufferType);
    return h;
}

Data make(Builder& b, std::size_t n, double rate, bool complex) {
    return std::make_shared<BufferData>(n, rate, complex, b.bufferLedger);
}

void finite(const BufferData& d, const char* what, Fault& fault) {
    for (std::size_t i = 0; i < d.values.size(); ++i)
        if (!std::isfinite(d.values[i])) {
            fault.code = "music.buffer";
            std::snprintf(fault.message, sizeof fault.message,
                          "%s produced a non-finite value at index %zu", what,
                          (d.complex ? i / 2 : i) + 1);
            std::snprintf(fault.hint, sizeof fault.hint, "%s",
                          "avoid log or db of zero, division by zero and overflowing powers; "
                          "add a small floor such as (x:abs() + 1e-9)");
            return;
        }
}

// Run a computation that returns a new buffer. compute(fault) must not
// touch the Lua stack. Its captures are plain pointers and numbers.
template <typename F>
int produce(lua_State* L, const char* what, F&& compute) {
    auto* h = fresh(L);
    auto& b = builder(L);
    Fault fault;
    {
        try {
            Data out = compute(fault);
            if (!fault && !out) fault.set("music.buffer", "internal buffer error", "report this");
            if (!fault) finite(*out, what, fault);
            if (!fault) {
                h->data = std::move(out);
                ++b.buffersCreated;
            }
        } catch (const std::bad_alloc&) {
            fault.set("music.memory", "out of memory while computing a buffer",
                      "use shorter buffers");
        } catch (...) {
            fault.set("music.buffer", "buffer computation failed", "check the arguments");
        }
    }
    if (fault) return raise(L, fault);
    return 1;
}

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
    admit(L, static_cast<double>(n), 8. * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, "buffer.full", [=](Fault&) {
        auto out = make(*b, n, b->context.sampleRate, false);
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
        return refuse(L, "music.limit", "too many values", "use at most 16777216 values");
    admit(L, 2. * static_cast<double>(n), 8. * static_cast<double>(n));
    for (std::size_t i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, static_cast<lua_Integer>(i));
        const bool ok = lua_type(L, -1) == LUA_TNUMBER && std::isfinite(lua_tonumber(L, -1));
        lua_pop(L, 1);
        if (!ok) return misuse(L, "buffer.array needs a list of finite numbers", "remove gaps");
    }
    Builder* b = &builder(L);
    return produce(L, "buffer.array", [=](Fault&) {
        auto out = make(*b, n, b->context.sampleRate, false);
        for (std::size_t i = 0; i < n; ++i) {
            lua_rawgeti(L, 1, static_cast<lua_Integer>(i + 1));
            out->values[i] = lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        return out;
    });
}

int timeline(lua_State* L) {
    arity(L, 1, 2, "use buffer.time(seconds [, rate])");
    const double rate = lua_isnoneornil(L, 2) ? builder(L).context.sampleRate : rateArgument(L, 2);
    const double seconds = range(L, 1, 0, 86400, "use 0 to 86400 seconds");
    const double frames = std::round(seconds * rate);
    if (frames < 1) return misuse(L, "buffer.time needs at least one frame", "use a longer span");
    if (frames > kMaxValues)
        return refuse(L, "music.limit", "buffer.time would hold too many values",
                      "use at most 16777216 frames");
    const auto n = static_cast<std::size_t>(frames);
    admit(L, frames, 8 * frames);
    Builder* b = &builder(L);
    return produce(L, "buffer.time", [=](Fault&) {
        auto out = make(*b, n, rate, false);
        for (std::size_t i = 0; i < n; ++i) out->values[i] = static_cast<double>(i) / rate;
        return out;
    });
}

int linspace(lua_State* L) {
    arity(L, 3, 3, "use buffer.linspace(start, stop, count)");
    const double first = number(L, 1), last = number(L, 2);
    const auto n = count(L, 3, 1, kMaxValues, "use a whole count of at least 1");
    admit(L, static_cast<double>(n), 8. * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, "buffer.linspace", [=](Fault&) {
        auto out = make(*b, n, b->context.sampleRate, false);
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
        return refuse(L, "music.limit", "buffer.arange would hold too many values",
                      "use at most 16777216 values");
    const auto n = static_cast<std::size_t>(frames);
    admit(L, frames, 8 * frames);
    Builder* b = &builder(L);
    return produce(L, "buffer.arange", [=](Fault&) {
        auto out = make(*b, n, b->context.sampleRate, false);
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
    admit(L, 4. * static_cast<double>(n), 8. * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, "buffer.noise", [=](Fault&) {
        auto out = make(*b, n, b->context.sampleRate, false);
        std::uint64_t state = (static_cast<std::uint64_t>(b->context.seed) << 32) ^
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
    admit(L, 4. * static_cast<double>(n), 8. * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, "buffer.hann", [=](Fault&) {
        auto out = make(*b, n, b->context.sampleRate, false);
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
        return refuse(L, "music.limit", "the input range would hold too many values",
                      "read at most 16777216 frames at once");
    admit(L, 2 * frames, 8 * frames);
    const auto* recording = &in;
    const auto from = static_cast<std::size_t>(first), n = static_cast<std::size_t>(frames);
    const int side = static_cast<int>(channel);
    Builder* b = &builder(L);
    return produce(L, "buffer.input", [=](Fault& fault) {
        auto out = make(*b, n, recording->sampleRate, false);
        const auto& left = recording->channels[0];
        const auto& right = recording->channels[recording->channelCount() > 1 ? 1 : 0];
        for (std::size_t i = 0; i < n; ++i) {
            const double l = static_cast<double>(left[from + i]),
                         r = static_cast<double>(right[from + i]);
            out->values[i] = side == 1                       ? l
                             : side == 2                     ? r
                             : recording->channelCount() > 1 ? .5 * (l + r)
                                                             : l;
        }
        for (const double v : out->values)
            if (!std::isfinite(v)) {
                fault.set("music.input", "input contains a non-finite sample",
                          "repair or replace the recording");
                break;
            }
        return out;
    });
}

int makeComplex(lua_State* L) {
    const bool polar = lua_tointeger(L, lua_upvalueindex(1)) != 0;
    arity(L, 1, 2, polar ? "use buffer.polar(magnitude, phase)" : "use buffer.complex(re [, im])");
    const auto* x = real(L, 1);
    const auto* y = lua_isnoneornil(L, 2) ? nullptr : real(L, 2);
    if (polar && !y) return luaL_argerror(L, 2, "expected a phase buffer");
    if (y && (y->size() != x->size() || y->rate != x->rate))
        return misuse(L, "both parts need the same length and rate",
                      "slice or resample one part first");
    const double n = static_cast<double>(x->size());
    admit(L, 4 * n, 16 * n);
    Builder* b = &builder(L);
    return produce(L, polar ? "buffer.polar" : "buffer.complex", [=](Fault&) {
        auto out = make(*b, x->size(), x->rate, true);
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
    const double rate = lua_isnoneornil(L, 2) ? builder(L).context.sampleRate : rateArgument(L, 2);
    const auto n = half ? size / 2 + 1 : size;
    admit(L, static_cast<double>(n), 8. * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, "buffer.fftfreq", [=](Fault&) {
        auto out = make(*b, n, rate, false);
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
    lua_pushinteger(L, static_cast<lua_Integer>(check(L, 1)->size()));
    return 1;
}

int index(lua_State* L) {
    const auto* d = check(L, 1);
    if (lua_type(L, 2) == LUA_TSTRING) {
        lua_pushvalue(L, 2);
        if (lua_rawget(L, lua_upvalueindex(1)) != LUA_TNIL) return 1;
        builder(L).errorCode = "music.buffer";
        builder(L).errorHint = "see the buffer guide for the list of methods";
        return luaL_error(L, "buffers have no method '%s'", lua_tostring(L, 2));
    }
    if (lua_type(L, 2) != LUA_TNUMBER)
        return misuse(L, "index a buffer with a whole number from 1", "use b[1] or b:sub(i, j)");
    const double i = lua_tonumber(L, 2);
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
                  "compute a new buffer, e.g. b * mask or buffer.concat(a, b)");
}

// Only buffer handles carry this finalizer, including during lua_close.
int collect(lua_State* L) {
    static_cast<Handle*>(lua_touserdata(L, 1))->~Handle();
    return 0;
}

int rateOf(lua_State* L) {
    arity(L, 1, 1, "use b:rate()");
    lua_pushnumber(L, check(L, 1)->rate);
    return 1;
}
int secondsOf(lua_State* L) {
    arity(L, 1, 1, "use b:seconds()");
    const auto* d = check(L, 1);
    lua_pushnumber(L, static_cast<double>(d->size()) / d->rate);
    return 1;
}
int isComplex(lua_State* L) {
    arity(L, 1, 1, "use b:is_complex()");
    lua_pushboolean(L, check(L, 1)->complex);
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
    const auto* d = real(L, 1);
    const auto& v = d->values;
    const std::size_t size = v.size();
    const double n = static_cast<double>(size);
    admit(L, 3 * n, 0);
    double min = v[0], max = v[0], peak = 0, sum = 0;
    std::size_t argmin = 0, argmax = 0;
    for (std::size_t i = 0; i < size; ++i) {
        if (v[i] < min) min = v[i], argmin = i;
        if (v[i] > max) max = v[i], argmax = i;
        peak = std::max(peak, std::abs(v[i]));
        sum += v[i];
    }
    // Mean, RMS and variance work in units of the peak, so they stay exact
    // where the plain sum of values or of squares would overflow.
    double scaledMean = 0, scaledSquares = 0, scaledVar = 0;
    if (peak > 0) {
        for (const double x : v) {
            scaledMean += x / peak;
            scaledSquares += (x / peak) * (x / peak);
        }
        scaledMean /= n;
        scaledSquares /= n;
        if (kind == Var || kind == Std) {
            for (const double x : v) scaledVar += (x / peak - scaledMean) * (x / peak - scaledMean);
            scaledVar /= n;
        }
    }
    double result = 0;
    switch (kind) {
        case Sum:
            result = sum;
            break;
        case Mean:
            result = std::clamp(peak * scaledMean, min, max);
            break;
        case Min:
            result = min;
            break;
        case Max:
            result = max;
            break;
        case Peak:
            result = peak;
            break;
        case Rms:
            result = std::min(peak, peak * std::sqrt(scaledSquares));
            break;
        case Var:
            result = peak * std::sqrt(scaledVar);
            result *= result;
            break;
        case Std:
            result = peak * std::sqrt(scaledVar);
            break;
        case Argmin:
            lua_pushinteger(L, static_cast<lua_Integer>(argmin + 1));
            return 1;
        default:
            lua_pushinteger(L, static_cast<lua_Integer>(argmax + 1));
            return 1;
    }
    if (!std::isfinite(result))
        return refuse(L, "music.buffer", "the statistic is too large to represent",
                      "scale the buffer down first, e.g. b / b:peak()");
    lua_pushnumber(L, result);
    return 1;
}

int dot(lua_State* L) {
    arity(L, 2, 2, "use buffer.dot(a, b)");
    const auto *x = real(L, 1), *y = real(L, 2);
    if (x->size() != y->size())
        return misuse(L, "buffer.dot needs equal lengths", "slice the longer buffer");
    admit(L, static_cast<double>(x->size()), 0);
    double sum = 0;
    for (std::size_t i = 0; i < x->values.size(); ++i) sum += x->values[i] * y->values[i];
    if (!std::isfinite(sum)) return misuse(L, "buffer.dot overflowed", "scale the inputs down");
    lua_pushnumber(L, sum);
    return 1;
}

int info(lua_State* L) {
    arity(L, 1, 1, "use b:info()");
    const auto* d = check(L, 1);
    admit(L, 2. * static_cast<double>(d->values.size()), 0);
    Level stats;
    if (!level(*d, stats))
        return refuse(L, "music.buffer", "b:info() magnitudes are too large to represent",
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
    const auto* d = real(L, 1);
    if (d->size() > 65536)
        return refuse(L, "music.limit", "b:table() returns at most 65536 numbers",
                      "slice the buffer, or keep working with buffer functions");
    admit(L, static_cast<double>(d->size()), 0);
    lua_createtable(L, static_cast<int>(d->size()), 0);
    for (std::size_t i = 0; i < d->size(); ++i) {
        lua_pushnumber(L, d->values[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

// ---------------------------------------------------------------------------
// Elementwise arithmetic and math

// A scalar or a buffer, read without owning anything.
struct Operand {
    const BufferData* data = nullptr;
    double scalar = 0;
};
Operand operand(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TNUMBER) return {nullptr, number(L, index)};
    if (luaL_testudata(L, index, kSignal))
        misuse(L, "a buffer is data, not a signal",
               "play it as a signal with b:play(t), then combine signals");
    return {check(L, index), 0};
}
Complex at(const Operand& o, std::size_t i) {
    if (!o.data) return {o.scalar, 0};
    if (o.data->complex) return {o.data->values[2 * i], o.data->values[2 * i + 1]};
    return {o.data->values[i], 0};
}

enum class Binary { Add, Sub, Mul, Div, Pow, Min, Max, Greater, Less, Atan2 };
const char* binaryName(Binary op) {
    constexpr const char* names[] = {
        "add", "sub", "mul",         "div", "pow", "buffer.minimum", "buffer.maximum",
        "gt",  "lt",  "buffer.atan2"};
    return names[static_cast<int>(op)];
}

int binary(lua_State* L) {
    const auto op = static_cast<Binary>(lua_tointeger(L, lua_upvalueindex(1)));
    if (lua_gettop(L) != 2) return misuse(L, "expected two operands", "e.g. a + b or a:gt(0.5)");
    const auto x = operand(L, 1), y = operand(L, 2);
    const auto* shape = x.data ? x.data : y.data;
    if (!shape) return misuse(L, "expected at least one buffer", "use a buffer operand");
    if (x.data && y.data && x.data->size() != y.data->size())
        return misuse(L, "buffers need the same length for elementwise operations",
                      "use b:sub(i, j) or b:pad(before, after) to match lengths");
    if (x.data && y.data && x.data->rate != y.data->rate)
        return misuse(L, "buffers have different sample rates",
                      "resample one with b:resample(rate) or relabel it with b:with_rate(rate)");
    const bool complex = (x.data && x.data->complex) || (y.data && y.data->complex);
    if (complex && op != Binary::Add && op != Binary::Sub && op != Binary::Mul && op != Binary::Div)
        return misuse(L, "this operation needs real buffers",
                      "complex bins support + - * /. Use X:abs() or X:real() first");
    const double n = static_cast<double>(shape->size());
    admit(L, 2 * n, (complex ? 16 : 8) * n);
    Builder* b = &builder(L);
    return produce(L, binaryName(op), [=](Fault&) {
        auto out = make(*b, shape->size(), shape->rate, complex);
        auto& v = out->values;
        const std::size_t size = shape->size();
        if (complex) {
            for (std::size_t i = 0; i < size; ++i) {
                const Complex p = at(x, i), q = at(y, i);
                Complex r;
                switch (op) {
                    case Binary::Add:
                        r = p + q;
                        break;
                    case Binary::Sub:
                        r = p - q;
                        break;
                    case Binary::Mul:
                        r = {p.real() * q.real() - p.imag() * q.imag(),
                             p.real() * q.imag() + p.imag() * q.real()};
                        break;
                    default: {
                        const double d = q.real() * q.real() + q.imag() * q.imag();
                        r = {(p.real() * q.real() + p.imag() * q.imag()) / d,
                             (p.imag() * q.real() - p.real() * q.imag()) / d};
                    }
                }
                v[2 * i] = r.real();
                v[2 * i + 1] = r.imag();
            }
            return out;
        }
        for (std::size_t i = 0; i < size; ++i) {
            const double p = x.data ? x.data->values[i] : x.scalar;
            const double q = y.data ? y.data->values[i] : y.scalar;
            switch (op) {
                case Binary::Add:
                    v[i] = p + q;
                    break;
                case Binary::Sub:
                    v[i] = p - q;
                    break;
                case Binary::Mul:
                    v[i] = p * q;
                    break;
                case Binary::Div:
                    v[i] = p / q;
                    break;
                case Binary::Pow:
                    v[i] = std::pow(p, q);
                    break;
                case Binary::Min:
                    v[i] = std::min(p, q);
                    break;
                case Binary::Max:
                    v[i] = std::max(p, q);
                    break;
                case Binary::Greater:
                    v[i] = p > q ? 1. : 0.;
                    break;
                case Binary::Less:
                    v[i] = p < q ? 1. : 0.;
                    break;
                case Binary::Atan2:
                    v[i] = std::atan2(p, q);
                    break;
            }
        }
        return out;
    });
}

enum class Unary {
    Neg,
    Abs,
    Sqrt,
    Exp,
    Log,
    Log10,
    Log2,
    Sin,
    Cos,
    Tan,
    Tanh,
    Atan,
    Floor,
    Ceil,
    Round,
    Sign,
    Db,
    Undb,
    Real,
    Imag,
    Conj,
    Angle,
    Cumsum,
    Diff,
    Reverse,
    Copy
};
constexpr const char* kUnaryNames[] = {
    "unm",  "abs",  "sqrt", "exp",   "log",    "log10", "log2",    "sin",      "cos",
    "tan",  "tanh", "atan", "floor", "ceil",   "round", "sign",    "db",       "undb",
    "real", "imag", "conj", "angle", "cumsum", "diff",  "reverse", "with_rate"};

int unary(lua_State* L) {
    const auto op = static_cast<Unary>(lua_tointeger(L, lua_upvalueindex(1)));
    const auto* d = check(L, 1);
    // Lua passes a second, dummy operand to __unm.
    double rate = d->rate;
    if (op == Unary::Copy) {
        arity(L, 2, 2, "use b:with_rate(rate)");
        rate = rateArgument(L, 2);
    } else if (op != Unary::Neg) {
        arity(L, 1, 1, "this buffer method takes no arguments, e.g. b:abs()");
    }
    const bool complexOk = op == Unary::Neg || op == Unary::Abs || op == Unary::Real ||
                           op == Unary::Imag || op == Unary::Conj || op == Unary::Angle ||
                           op == Unary::Reverse || op == Unary::Copy;
    if (d->complex && !complexOk)
        return misuse(L, "this operation needs a real buffer",
                      "take X:abs(), X:angle(), X:real() or X:imag() of complex bins first");
    if (!d->complex &&
        (op == Unary::Real || op == Unary::Imag || op == Unary::Conj || op == Unary::Angle))
        return misuse(L, "this operation needs complex bins", "use buffer.complex(re, im)");
    if (op == Unary::Diff && d->size() < 2)
        return misuse(L, "b:diff() needs at least two values", "use a longer buffer");
    const bool complexOut = d->complex && (op == Unary::Neg || op == Unary::Conj ||
                                           op == Unary::Reverse || op == Unary::Copy);
    const std::size_t n = op == Unary::Diff ? d->size() - 1 : d->size();
    admit(L, 4. * static_cast<double>(d->values.size()),
          (complexOut ? 16. : 8.) * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, kUnaryNames[static_cast<int>(op)], [=](Fault&) {
        auto out = make(*b, n, rate, complexOut);
        auto& v = out->values;
        const auto& x = d->values;
        if (d->complex) {
            for (std::size_t i = 0; i < n; ++i) {
                const double re = x[2 * i], im = x[2 * i + 1];
                switch (op) {
                    case Unary::Neg:
                        v[2 * i] = -re, v[2 * i + 1] = -im;
                        break;
                    case Unary::Conj:
                        v[2 * i] = re, v[2 * i + 1] = -im;
                        break;
                    case Unary::Copy:
                        v[2 * i] = re, v[2 * i + 1] = im;
                        break;
                    case Unary::Reverse:
                        v[2 * i] = x[2 * (n - 1 - i)], v[2 * i + 1] = x[2 * (n - 1 - i) + 1];
                        break;
                    case Unary::Abs:
                        v[i] = std::hypot(re, im);
                        break;
                    case Unary::Real:
                        v[i] = re;
                        break;
                    case Unary::Imag:
                        v[i] = im;
                        break;
                    default:
                        v[i] = std::atan2(im, re);
                        break;
                }
            }
            return out;
        }
        if (op == Unary::Cumsum) {
            double sum = 0;
            for (std::size_t i = 0; i < n; ++i) v[i] = sum += x[i];
            return out;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const double a = x[i];
            switch (op) {
                case Unary::Neg:
                    v[i] = -a;
                    break;
                case Unary::Abs:
                    v[i] = std::abs(a);
                    break;
                case Unary::Sqrt:
                    v[i] = std::sqrt(a);
                    break;
                case Unary::Exp:
                    v[i] = std::exp(a);
                    break;
                case Unary::Log:
                    v[i] = std::log(a);
                    break;
                case Unary::Log10:
                    v[i] = std::log10(a);
                    break;
                case Unary::Log2:
                    v[i] = std::log2(a);
                    break;
                case Unary::Sin:
                    v[i] = std::sin(a);
                    break;
                case Unary::Cos:
                    v[i] = std::cos(a);
                    break;
                case Unary::Tan:
                    v[i] = std::tan(a);
                    break;
                case Unary::Tanh:
                    v[i] = std::tanh(a);
                    break;
                case Unary::Atan:
                    v[i] = std::atan(a);
                    break;
                case Unary::Floor:
                    v[i] = std::floor(a);
                    break;
                case Unary::Ceil:
                    v[i] = std::ceil(a);
                    break;
                case Unary::Round:
                    v[i] = std::round(a);
                    break;
                case Unary::Sign:
                    v[i] = a > 0 ? 1. : a < 0 ? -1. : 0.;
                    break;
                case Unary::Db:
                    v[i] = 20 * std::log10(std::abs(a));
                    break;
                case Unary::Undb:
                    v[i] = std::pow(10., a / 20);
                    break;
                case Unary::Diff:
                    v[i] = x[i + 1] - a;
                    break;
                case Unary::Reverse:
                    v[i] = x[n - 1 - i];
                    break;
                default:
                    v[i] = a;
                    break;
            }
        }
        return out;
    });
}

int clip(lua_State* L) {
    arity(L, 3, 3, "use b:clip(low, high)");
    const auto* d = real(L, 1);
    const double lo = number(L, 2), hi = number(L, 3);
    if (!(lo <= hi)) return misuse(L, "b:clip needs low <= high", "swap the limits");
    const double n = static_cast<double>(d->size());
    admit(L, n, 8 * n);
    Builder* b = &builder(L);
    return produce(L, "clip", [=](Fault&) {
        auto out = make(*b, d->size(), d->rate, false);
        for (std::size_t i = 0; i < d->size(); ++i)
            out->values[i] = std::clamp(d->values[i], lo, hi);
        return out;
    });
}

int normalize(lua_State* L) {
    arity(L, 1, 2, "use b:normalize([peak])");
    const auto* d = real(L, 1);
    const double target = lua_isnoneornil(L, 2) ? 1 : range(L, 2, 0, 1e6, "use a peak of 0..1e6");
    const double n = static_cast<double>(d->size());
    admit(L, 2 * n, 8 * n);
    double peak = 0;
    for (const double v : d->values) peak = std::max(peak, std::abs(v));
    if (peak == 0)
        return misuse(L, "cannot normalize a silent buffer", "check that the buffer has signal");
    // Divide by the peak first: a subnormal peak would overflow target / peak.
    Builder* b = &builder(L);
    return produce(L, "normalize", [=](Fault&) {
        auto out = make(*b, d->size(), d->rate, false);
        for (std::size_t i = 0; i < d->size(); ++i) out->values[i] = d->values[i] / peak * target;
        return out;
    });
}

// ---------------------------------------------------------------------------
// Shape

// One-based and inclusive, like string.sub. Negative positions count from
// the end, so b:sub(-100) is the last hundred values.
int sub(lua_State* L) {
    arity(L, 2, 3, "use b:sub(first [, last]), one-based and inclusive");
    const auto* d = check(L, 1);
    const double size = static_cast<double>(d->size());
    auto position = [&](int i, double fallback) {
        if (lua_isnoneornil(L, i)) return fallback;
        const double p = number(L, i);
        if (p != std::floor(p)) luaL_argerror(L, i, "use a whole position");
        return p < 0 ? size + p + 1 : p;
    };
    const double first = std::max(1., position(2, 1)), last = std::min(size, position(3, size));
    if (first > last)
        return misuse(L, "b:sub selects no values", "positions run from 1 to #b, or -#b to -1");
    const auto from = static_cast<std::size_t>(first) - 1;
    const auto n = static_cast<std::size_t>(last - first) + 1;
    const double width = d->complex ? 2 : 1;
    admit(L, width * static_cast<double>(n), 8 * width * static_cast<double>(n));
    Builder* b = &builder(L);
    return produce(L, "sub", [=](Fault&) {
        auto out = make(*b, n, d->rate, d->complex);
        const std::size_t w = d->complex ? 2 : 1;
        std::copy_n(d->values.begin() + static_cast<std::ptrdiff_t>(from * w), n * w,
                    out->values.begin());
        return out;
    });
}

int pad(lua_State* L) {
    arity(L, 2, 3, "use b:pad(before [, after]) with zeros");
    const auto* d = check(L, 1);
    const auto before = count(L, 2, 0, kMaxValues, "use a whole count of zeros");
    const auto after =
        lua_isnoneornil(L, 3) ? std::size_t{0} : count(L, 3, 0, kMaxValues, "use a whole count");
    const double n =
        static_cast<double>(before) + static_cast<double>(after) + static_cast<double>(d->size());
    const double width = d->complex ? 2 : 1;
    if (width * n > kMaxValues)
        return refuse(L, "music.limit", "the padded buffer would hold too many values",
                      "keep each buffer within 16777216 values");
    admit(L, width * n, 8 * width * n);
    Builder* b = &builder(L);
    return produce(L, "pad", [=](Fault&) {
        auto out = make(*b, static_cast<std::size_t>(n), d->rate, d->complex);
        const std::size_t w = d->complex ? 2 : 1;
        std::copy(d->values.begin(), d->values.end(),
                  out->values.begin() + static_cast<std::ptrdiff_t>(before * w));
        return out;
    });
}

int tile(lua_State* L) {
    arity(L, 2, 2, "use b:tile(times)");
    const auto* d = check(L, 1);
    const auto times = count(L, 2, 1, kMaxValues, "repeat at least once");
    const double n = static_cast<double>(times) * static_cast<double>(d->values.size());
    if (n > kMaxValues)
        return refuse(L, "music.limit", "the tiled buffer would hold too many values",
                      "keep each buffer within 16777216 values");
    admit(L, n, 8 * n);
    Builder* b = &builder(L);
    return produce(L, "tile", [=](Fault&) {
        auto out = make(*b, d->size() * times, d->rate, d->complex);
        for (std::size_t k = 0; k < times; ++k)
            std::copy(d->values.begin(), d->values.end(),
                      out->values.begin() + static_cast<std::ptrdiff_t>(k * d->values.size()));
        return out;
    });
}

int concat(lua_State* L) {
    const int parts = lua_gettop(L);
    if (parts < 1 || parts > 256) return misuse(L, "use buffer.concat(a, b, ...)", "join 1 to 256");
    const auto* first = check(L, 1);
    double n = 0;
    for (int i = 1; i <= parts; ++i) {
        const auto* d = check(L, i);
        if (d->complex != first->complex || d->rate != first->rate)
            return misuse(L, "buffer.concat needs parts of one kind and rate",
                          "resample or convert parts first");
        n += static_cast<double>(d->values.size());
    }
    if (n > kMaxValues)
        return refuse(L, "music.limit", "the joined buffer would hold too many values",
                      "keep each buffer within 16777216 values");
    admit(L, n, 8 * n);
    // Pointers stay valid: the arguments keep their handles alive.
    std::array<const BufferData*, 256> list{};
    for (int i = 1; i <= parts; ++i) list[static_cast<std::size_t>(i - 1)] = check(L, i);
    Builder* b = &builder(L);
    const auto* items = &list;
    return produce(L, "buffer.concat", [=](Fault&) {
        const auto values = static_cast<std::size_t>(n);
        auto out = make(*b, first->complex ? values / 2 : values, first->rate, first->complex);
        std::size_t at = 0;
        for (int i = 0; i < parts; ++i) {
            const auto& v = (*items)[static_cast<std::size_t>(i)]->values;
            std::copy(v.begin(), v.end(), out->values.begin() + static_cast<std::ptrdiff_t>(at));
            at += v.size();
        }
        return out;
    });
}

// ---------------------------------------------------------------------------
// Transforms

double fftWork(double n) { return 6 * n * std::max(1., std::ceil(std::log2(n))) + 4 * n; }
constexpr double kFftMax = 1 << 22;
constexpr std::size_t kFrameMax = 65536;

// Bytes one RealFft transform of n points holds at its peak, beyond the
// caller's own input and output. RealFft keeps 16n of scratch and, for
// powers of two, 16n of tables. PocketFFT's real plan holds n twiddles and
// copies the input and a work array (24n). For sizes with a large prime
// factor it may choose Bluestein instead: a complex plan of
// m = good_size(2n - 1) <= 2.5n points, its chirp tables and two work
// arrays (56m + 40n), charged here whenever that choice is possible.
double fftScratch(std::size_t n) {
    const double s = static_cast<double>(n);
    double bytes = 16 * s + 24 * s + ((n & (n - 1)) == 0 ? 16 * s : 0) + 4096;
    std::size_t rest = n, largest = 1;
    for (std::size_t p = 2; p * p <= rest; ++p)
        while (rest % p == 0) rest /= p, largest = p;
    largest = std::max(largest, rest);
    if (n >= 50 && static_cast<double>(largest) * static_cast<double>(largest) > s)
        bytes += 56 * 2.5 * s + 40 * s;
    return bytes;
}

// Full complex DFT through the shared real FFT kernel: transform the real
// and imaginary parts separately and combine them by symmetry.
bool complexDft(const double* re, const double* im, std::size_t n, bool inverse,
                std::vector<double>& out) {
    dsp::RealFft fft;
    fft.prepare(n);
    std::vector<double> part(n);
    std::vector<Complex> a(n / 2 + 1), c(n / 2 + 1);
    const double sign = inverse ? -1 : 1;
    for (std::size_t i = 0; i < n; ++i) part[i] = re[i];
    if (!fft.forward(part, a)) return false;
    for (std::size_t i = 0; i < n; ++i) part[i] = im ? sign * im[i] : 0;
    if (!fft.forward(part, c)) return false;
    const auto full = [&](const std::vector<Complex>& h, std::size_t k) {
        return k <= n / 2 ? h[k] : std::conj(h[n - k]);
    };
    const double scale = inverse ? 1 / static_cast<double>(n) : 1;
    for (std::size_t k = 0; k < n; ++k) {
        const Complex x = full(a, k), y = full(c, k);
        // conj(X) is applied to the input for the inverse, and to the output.
        Complex z{x.real() - y.imag(), x.imag() + y.real()};
        if (inverse) z = std::conj(z);
        out[2 * k] = z.real() * scale;
        out[2 * k + 1] = z.imag() * scale;
    }
    return true;
}

int fft(lua_State* L) {
    enum { Forward, Inverse, RealForward, RealInverse };
    const int kind = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    const char* names[] = {"buffer.fft", "buffer.ifft", "buffer.rfft", "buffer.irfft"};
    arity(L, 1, kind == RealInverse ? 2 : 1,
          kind == RealInverse ? "use buffer.irfft(bins [, size])" : "use buffer.fft(x)");
    const auto* d = kind == RealForward ? real(L, 1) : check(L, 1);
    if (kind == RealInverse && !d->complex)
        return misuse(L, "buffer.irfft needs complex bins", "use the result of buffer.rfft");
    std::size_t n = d->size();
    if (kind == RealInverse)
        n = lua_isnoneornil(L, 2) ? 2 * (d->size() - 1)
                                  : count(L, 2, 1, kFftMax, "use a whole FFT size of at least 1");
    if (n < 1) return misuse(L, "buffer.irfft needs a size", "pass the original length");
    if (static_cast<double>(n) > kFftMax)
        return refuse(L, "music.limit", "FFT size is limited to 4194304",
                      "transform shorter sections, e.g. with buffer.stft");
    const double size = static_cast<double>(n);
    const double outValues = kind == RealForward   ? 2 * (size / 2 + 1)
                             : kind == RealInverse ? size
                                                   : 2 * size;
    admit(L, fftWork(size) * (kind <= Inverse ? 2 : 1),
          8 * outValues + (kind <= Inverse ? 40 * size : 8 * size + 16) + fftScratch(n));
    Builder* b = &builder(L);
    return produce(L, names[kind], [=](Fault& fault) -> Data {
        if (kind == Forward || kind == Inverse) {
            auto out = make(*b, n, d->rate, true);
            std::vector<double> re(n), im(n);
            for (std::size_t i = 0; i < n; ++i) {
                re[i] = d->complex ? d->values[2 * i] : d->values[i];
                im[i] = d->complex ? d->values[2 * i + 1] : 0;
            }
            if (!complexDft(re.data(), im.data(), n, kind == Inverse, out->values))
                fault.set("music.buffer", "FFT failed", "check the input size");
            return out;
        }
        dsp::RealFft fft;
        fft.prepare(n);
        if (kind == RealForward) {
            std::vector<Complex> bins(n / 2 + 1);
            if (!fft.forward(d->values, bins)) fault.set("music.buffer", "FFT failed", "");
            auto out = make(*b, bins.size(), d->rate, true);
            for (std::size_t k = 0; k < bins.size(); ++k) {
                out->values[2 * k] = bins[k].real();
                out->values[2 * k + 1] = bins[k].imag();
            }
            return out;
        }
        // Missing bins are zero and extra bins are ignored, as in NumPy.
        std::vector<Complex> bins(n / 2 + 1);
        for (std::size_t k = 0; k < std::min(bins.size(), d->size()); ++k)
            bins[k] = {d->values[2 * k], d->values[2 * k + 1]};
        auto out = make(*b, n, d->rate, false);
        if (!fft.inverse(bins, out->values)) fault.set("music.buffer", "inverse FFT failed", "");
        return out;
    });
}

std::size_t smooth(std::size_t n) {
    for (;; ++n) {
        auto m = n;
        for (std::size_t p : {2, 3, 5})
            while (m % p == 0) m /= p;
        if (m == 1) return n;
    }
}

// The same result as numpy.convolve. Small kernels use the direct sum and
// longer ones the FFT. The choice depends only on the two lengths.
int convolve(lua_State* L) {
    arity(L, 2, 3, "use buffer.convolve(a, b [, 'full' | 'same' | 'valid'])");
    const auto *x = real(L, 1), *y = real(L, 2);
    if (x->rate != y->rate)
        return misuse(L, "buffer.convolve needs one sample rate",
                      "resample the impulse response to the signal's rate first");
    int mode = 0;
    if (!lua_isnoneornil(L, 3)) {
        const char* text = luaL_checkstring(L, 3);
        if (std::string_view(text) == "same")
            mode = 1;
        else if (std::string_view(text) == "valid")
            mode = 2;
        else if (std::string_view(text) != "full")
            return luaL_argerror(L, 3, "choose 'full', 'same' or 'valid'");
    }
    const auto na = x->size(), nb = y->size();
    const auto total = na + nb - 1;
    const auto longer = std::max(na, nb), shorter = std::min(na, nb);
    const std::size_t n = mode == 0 ? total : mode == 1 ? longer : longer - shorter + 1;
    const std::size_t from = mode == 0 ? 0 : mode == 1 ? (shorter - 1) / 2 : shorter - 1;
    if (static_cast<double>(total) > kFftMax)
        return refuse(L, "music.limit", "convolution length is limited to 4194304",
                      "shorten the signal or the impulse response");
    const auto padded = smooth(total);
    const double direct = static_cast<double>(na) * static_cast<double>(nb);
    const double spectral = 3 * fftWork(static_cast<double>(padded)) + 4. * double(padded);
    const bool viaFft = spectral < direct;
    admit(L, std::min(direct, spectral) + static_cast<double>(n),
          8. * static_cast<double>(n) +
              (viaFft ? 32. * double(padded) + 16 + fftScratch(padded) : 8. * double(total)));
    Builder* b = &builder(L);
    return produce(L, "buffer.convolve", [=](Fault& fault) {
        std::vector<double> full(viaFft ? padded : total);
        if (!viaFft) {
            for (std::size_t i = 0; i < na; ++i) {
                const double a = x->values[i];
                for (std::size_t j = 0; j < nb; ++j) full[i + j] += a * y->values[j];
            }
        } else {
            dsp::RealFft fft;
            fft.prepare(padded);
            std::vector<double> p(padded);
            std::vector<Complex> sa(padded / 2 + 1), sb(padded / 2 + 1);
            std::copy(x->values.begin(), x->values.end(), p.begin());
            bool ok = fft.forward(p, sa);
            std::fill(p.begin(), p.end(), 0.);
            std::copy(y->values.begin(), y->values.end(), p.begin());
            ok = ok && fft.forward(p, sb);
            for (std::size_t k = 0; k < sa.size(); ++k) sa[k] *= sb[k];
            ok = ok && fft.inverse(sa, full);
            if (!ok) fault.set("music.buffer", "FFT convolution failed", "");
        }
        auto out = make(*b, n, x->rate, false);
        std::copy_n(full.begin() + static_cast<std::ptrdiff_t>(from), n, out->values.begin());
        return out;
    });
}

// The offline windowed-sinc resampler shared with the rest of the host
// (audio::resample, ADR-0149).
// It works in 32-bit floats. Equal rates copy the values exactly.
int resample(lua_State* L) {
    arity(L, 2, 2, "use b:resample(rate)");
    const auto* d = real(L, 1);
    const double target = rateArgument(L, 2);
    const double ratio = target / d->rate;
    if (ratio < .125 || ratio > 8)
        return misuse(L, "resample by a factor from 1/8 to 8 at a time",
                      "resample in two steps for a larger change");
    const double size = static_cast<double>(d->size());
    const double n = target == d->rate ? size : std::round(size * ratio);
    if (n < 1) return misuse(L, "the resampled buffer would be empty", "use a longer buffer");
    if (n > kMaxValues)
        return refuse(L, "music.limit", "the resampled buffer would hold too many values",
                      "keep each buffer within 16777216 values");
    const double taps = std::min(4096., 2 * std::ceil(32 / std::min(1., ratio)));
    admit(L, target == d->rate ? size : 2 * taps * 2048 + n * taps + size,
          8 * n + 8 * taps * 2048 + 4 * (size + n));
    for (const double v : d->values)
        if (std::abs(v) > 1e30)
            return misuse(L, "values are too large to resample", "scale the buffer down first");
    Builder* b = &builder(L);
    return produce(L, "resample", [=](Fault& fault) {
        if (target == d->rate) {
            auto out = make(*b, d->size(), target, false);
            out->values = d->values;
            return out;
        }
        audio::AudioData in;
        in.sampleRate = d->rate;
        in.channels.emplace_back(d->values.begin(), d->values.end());
        const auto result = audio::resample(in, target);
        const auto* samples = result ? &result->channels.front() : nullptr;
        if (!samples || samples->empty())
            fault.set("music.buffer", "resampling failed", "check the rates");
        auto out = make(*b, samples ? std::max<std::size_t>(1, samples->size()) : 1, target, false);
        if (samples) std::copy(samples->begin(), samples->end(), out->values.begin());
        return out;
    });
}

// numpy.interp: piecewise linear through (xp, fp), holding the end values.
int interp(lua_State* L) {
    arity(L, 3, 3, "use buffer.interp(x, xp, fp)");
    const bool scalar = lua_type(L, 1) == LUA_TNUMBER;
    const double at = scalar ? number(L, 1) : 0;
    const auto* x = scalar ? nullptr : real(L, 1);
    const auto *xp = real(L, 2), *fp = real(L, 3);
    if (xp->size() != fp->size())
        return misuse(L, "xp and fp need the same length", "pair each position with a value");
    const auto m = xp->size();
    for (std::size_t i = 1; i < m; ++i)
        if (!(xp->values[i] > xp->values[i - 1]))
            return misuse(L, "xp must increase strictly", "sort the positions and remove repeats");
    const double n = scalar ? 1 : static_cast<double>(x->size());
    admit(L, static_cast<double>(m) + n * (2 + std::ceil(std::log2(double(m) + 1))),
          scalar ? 0 : 8 * n);
    const auto value = [xp, fp, m](double v) {
        const auto& p = xp->values;
        if (v <= p[0]) return fp->values[0];
        if (v >= p[m - 1]) return fp->values[m - 1];
        const auto j =
            static_cast<std::size_t>(std::upper_bound(p.begin(), p.end(), v) - p.begin());
        const double x0 = p[j - 1], x1 = p[j], y0 = fp->values[j - 1], y1 = fp->values[j];
        return v == x0 ? y0 : y0 + (v - x0) * (y1 - y0) / (x1 - x0);
    };
    if (scalar) {
        lua_pushnumber(L, value(at));
        return 1;
    }
    Builder* b = &builder(L);
    return produce(L, "buffer.interp", [=](Fault&) {
        auto out = make(*b, x->size(), x->rate, false);
        for (std::size_t i = 0; i < x->size(); ++i) out->values[i] = value(x->values[i]);
        return out;
    });
}

// Short-time spectra centred on multiples of hop, with a periodic Hann
// window. With hop <= size/2 every sample lies between two frame centres,
// so the overlap-add in istft always divides by at least one half.
double window(std::size_t j, std::size_t size) { return dsp::kernel::hann(j, size + 1); }

int stft(lua_State* L) {
    arity(L, 3, 3, "use buffer.stft(x, size, hop)");
    const auto* d = real(L, 1);
    const auto size = count(L, 2, 16, double(kFrameMax), "use an even frame size from 16 to 65536");
    if (size % 2) return luaL_argerror(L, 2, "use an even frame size from 16 to 65536");
    const auto hop = count(L, 3, 1, static_cast<double>(size / 2), "use a hop of 1 to size/2");
    const auto frames = (d->size() + hop - 1) / hop + 1;
    if (frames > 16384)
        return refuse(L, "music.limit", "buffer.stft makes at most 16384 frames",
                      "use a larger hop or a shorter signal");
    const double bins = static_cast<double>(size / 2 + 1);
    admit(L, static_cast<double>(frames) * (fftWork(double(size)) + 2. * double(size)),
          static_cast<double>(frames) * 16 * bins + 16. * bins + 8. * double(size) +
              fftScratch(size));
    lua_createtable(L, static_cast<int>(frames), 0);
    for (std::size_t k = 1; k <= frames; ++k) {
        fresh(L);
        lua_rawseti(L, -2, static_cast<lua_Integer>(k));
    }
    auto& b = builder(L);
    Fault fault;
    {
        try {
            dsp::RealFft fft;
            fft.prepare(size);
            std::vector<double> frame(size);
            std::vector<Complex> spectrum(size / 2 + 1);
            const auto n = static_cast<std::ptrdiff_t>(d->size());
            for (std::size_t k = 0; k < frames && !fault; ++k) {
                const auto start =
                    static_cast<std::ptrdiff_t>(k * hop) - static_cast<std::ptrdiff_t>(size / 2);
                for (std::size_t j = 0; j < size; ++j) {
                    const auto s = start + static_cast<std::ptrdiff_t>(j);
                    frame[j] = s >= 0 && s < n
                                   ? d->values[static_cast<std::size_t>(s)] * window(j, size)
                                   : 0.;
                }
                if (!fft.forward(frame, spectrum)) {
                    fault.set("music.buffer", "STFT failed", "check the frame size");
                    break;
                }
                auto out = make(b, spectrum.size(), d->rate, true);
                for (std::size_t i = 0; i < spectrum.size(); ++i) {
                    out->values[2 * i] = spectrum[i].real();
                    out->values[2 * i + 1] = spectrum[i].imag();
                }
                // Like produce: a frame of huge values can overflow its bins.
                char what[48];
                std::snprintf(what, sizeof what, "buffer.stft frame %zu", k + 1);
                finite(*out, what, fault);
                if (fault) break;
                lua_rawgeti(L, -1, static_cast<lua_Integer>(k + 1));
                static_cast<Handle*>(lua_touserdata(L, -1))->data = std::move(out);
                lua_pop(L, 1);
                ++b.buffersCreated;
            }
        } catch (const std::bad_alloc&) {
            fault.set("music.memory", "out of memory in buffer.stft", "use fewer frames");
        } catch (...) {
            fault.set("music.buffer", "buffer.stft failed", "check the arguments");
        }
    }
    if (fault) return raise(L, fault);
    return 1;
}

int istft(lua_State* L) {
    arity(L, 2, 3, "use buffer.istft(frames, hop [, length])");
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto frames = static_cast<std::size_t>(lua_rawlen(L, 1));
    if (frames < 2 || frames > 16384)
        return misuse(L, "buffer.istft needs 2 to 16384 frames", "use the list from buffer.stft");
    std::size_t bins = 0;
    double rate = 0;
    for (std::size_t k = 1; k <= frames; ++k) {
        lua_rawgeti(L, 1, static_cast<lua_Integer>(k));
        const auto* f = optional(L, -1);
        if (!f || !f->complex || (k > 1 && (f->size() != bins || f->rate != rate)))
            return misuse(L, "buffer.istft needs a list of complex frames of one size and rate",
                          "keep each edited frame the same length as buffer.stft made it");
        bins = f->size();
        rate = f->rate;
        lua_pop(L, 1);
    }
    if (bins < 9) return misuse(L, "the frames are too short", "use a frame size of at least 16");
    if (bins > kFrameMax / 2 + 1)
        return refuse(L, "music.limit", "buffer.istft frames are limited to size 65536",
                      "use frames from buffer.stft, at most 32769 bins each");
    const auto size = 2 * (bins - 1);
    const auto hop = count(L, 2, 1, static_cast<double>(size / 2), "use the hop given to stft");
    const auto most = (frames - 1) * hop;
    const auto n = lua_isnoneornil(L, 3) ? most
                                         : count(L, 3, 1, static_cast<double>(most),
                                                 "use a length up to the last centre");
    if (static_cast<double>(n) > kMaxValues)
        return refuse(L, "music.limit", "buffer.istft would hold too many values",
                      "pass a shorter length, or use fewer frames or a smaller hop");
    // The result accumulates the windowed sum in place; only the weights,
    // one frame and its spectrum are scratch.
    admit(L, static_cast<double>(frames) * (fftWork(double(size)) + 3. * double(size)) + double(n),
          16. * static_cast<double>(n) + 8. * double(size) + 16. * double(bins) + fftScratch(size));
    Builder* b = &builder(L);
    return produce(L, "buffer.istft", [=](Fault& fault) {
        auto out = make(*b, n, rate, false);
        auto& sum = out->values;
        std::vector<double> weight(n), frame(size);
        std::vector<Complex> spectrum(bins);
        dsp::RealFft fft;
        fft.prepare(size);
        for (std::size_t k = 0; k < frames && !fault; ++k) {
            lua_rawgeti(L, 1, static_cast<lua_Integer>(k + 1));
            const auto* f = static_cast<Handle*>(lua_touserdata(L, -1))->data.get();
            lua_pop(L, 1);
            for (std::size_t i = 0; i < bins; ++i)
                spectrum[i] = {f->values[2 * i], f->values[2 * i + 1]};
            if (!fft.inverse(spectrum, frame)) {
                fault.set("music.buffer", "ISTFT failed", "check the frames");
                break;
            }
            const auto start =
                static_cast<std::ptrdiff_t>(k * hop) - static_cast<std::ptrdiff_t>(size / 2);
            for (std::size_t j = 0; j < size; ++j) {
                const auto s = start + static_cast<std::ptrdiff_t>(j);
                if (s < 0 || s >= static_cast<std::ptrdiff_t>(n)) continue;
                const double w = window(j, size);
                sum[static_cast<std::size_t>(s)] += frame[j] * w;
                weight[static_cast<std::size_t>(s)] += w * w;
            }
        }
        for (std::size_t i = 0; i < n; ++i) sum[i] /= weight[i];
        return out;
    });
}

// ---------------------------------------------------------------------------
// Playback

// A signal that reads this buffer at a position in seconds, with the same
// cubic interpolation as sample(). Outside the buffer it is silent.
int play(lua_State* L) {
    arity(L, 2, 2, "use b:play(position_seconds), e.g. ir:play(t)");
    const auto* d = check(L, 1);
    if (d->complex)
        return misuse(L, "complex bins cannot be played",
                      "turn them back into samples with buffer.irfft or buffer.istft");
    const int position = signal(L, 2);
    auto& b = builder(L);
    const auto found = b.playedBuffers.find(d);
    int slot = found == b.playedBuffers.end() ? -1 : found->second;
    if (slot < 0) {
        if (b.plan.buffers.size() >= kBufferPlays)
            return refuse(L, "music.limit", "voices can play at most 64 distinct buffers",
                          "combine buffers with buffer.concat and play sections by position");
        admit(L, 2. * static_cast<double>(d->size()), 0);
        // Score::buffers reaches JSON, so its statistics must stay finite.
        Level stats;
        if (!level(*d, stats))
            return refuse(L, "music.buffer", "the buffer's level is too large to represent",
                          "scale the buffer down before playing it");
        const auto* h = static_cast<Handle*>(luaL_checkudata(L, 1, kBufferType));
        const int at = line(L);
        Fault fault;
        {
            try {
                b.plan.buffers.push_back(h->data);
                slot = static_cast<int>(b.plan.buffers.size()) - 1;
                b.playedBuffers.emplace(d, slot);
                b.plan.score.buffers.push_back(
                    {at, static_cast<std::int64_t>(d->size()), d->rate, stats.peak, stats.rms});
            } catch (...) {
                fault.set("music.memory", "out of memory while playing a buffer", "");
            }
        }
        if (fault) return raise(L, fault);
    }
    return pushOperation(L, {Op::Play, position, -1, static_cast<double>(slot)});
}

void method(lua_State* L, const char* key, lua_CFunction fn, int upvalue = -1) {
    if (upvalue >= 0) {
        lua_pushinteger(L, upvalue);
        lua_pushcclosure(L, fn, 1);
    } else {
        lua_pushcfunction(L, fn);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, key);  // methods
    lua_setfield(L, -3, key);  // buffer namespace
}
}  // namespace

void bindBuffers(lua_State* L) {
    lua_newtable(L);  // namespace
    lua_newtable(L);  // methods
    method(L, "zeros", constant, 0);
    method(L, "ones", constant, 1);
    method(L, "full", constant, 2);
    method(L, "array", array);
    method(L, "time", timeline);
    method(L, "linspace", linspace);
    method(L, "arange", arange);
    method(L, "noise", noise, 0);
    method(L, "normal", noise, 1);
    method(L, "hann", hann);
    method(L, "input", input);
    method(L, "complex", makeComplex, 0);
    method(L, "polar", makeComplex, 1);
    method(L, "rfftfreq", frequencies, 1);
    method(L, "fftfreq", frequencies, 0);
    method(L, "rate", rateOf);
    method(L, "seconds", secondsOf);
    method(L, "is_complex", isComplex);
    method(L, "info", info);
    method(L, "table", toTable);
    constexpr const char* stats[] = {"sum", "mean", "min", "max",    "peak",
                                     "rms", "var",  "std", "argmin", "argmax"};
    for (int i = 0; i < 10; ++i) method(L, stats[i], statistic, i);
    method(L, "dot", dot);
    method(L, "minimum", binary, static_cast<int>(Binary::Min));
    method(L, "maximum", binary, static_cast<int>(Binary::Max));
    method(L, "gt", binary, static_cast<int>(Binary::Greater));
    method(L, "lt", binary, static_cast<int>(Binary::Less));
    method(L, "atan2", binary, static_cast<int>(Binary::Atan2));
    for (int i = static_cast<int>(Unary::Abs); i <= static_cast<int>(Unary::Copy); ++i)
        method(L, kUnaryNames[i], unary, i);
    method(L, "clip", clip);
    method(L, "normalize", normalize);
    method(L, "sub", sub);
    method(L, "pad", pad);
    method(L, "tile", tile);
    method(L, "concat", concat);
    method(L, "fft", fft, 0);
    method(L, "ifft", fft, 1);
    method(L, "rfft", fft, 2);
    method(L, "irfft", fft, 3);
    method(L, "convolve", convolve);
    method(L, "resample", resample);
    method(L, "interp", interp);
    method(L, "stft", stft);
    method(L, "istft", istft);
    method(L, "play", play);
    // Stack: namespace, methods.
    luaL_newmetatable(L, kBufferType);
    lua_pushvalue(L, -2);
    lua_pushcclosure(L, index, 1);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, assign);
    lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, length);
    lua_setfield(L, -2, "__len");
    lua_pushcfunction(L, collect);
    lua_setfield(L, -2, "__gc");
    constexpr std::pair<const char*, Binary> arithmetic[] = {{"__add", Binary::Add},
                                                             {"__sub", Binary::Sub},
                                                             {"__mul", Binary::Mul},
                                                             {"__div", Binary::Div},
                                                             {"__pow", Binary::Pow}};
    for (const auto& [key, op] : arithmetic) {
        lua_pushinteger(L, static_cast<int>(op));
        lua_pushcclosure(L, binary, 1);
        lua_setfield(L, -2, key);
    }
    lua_pushinteger(L, static_cast<int>(Unary::Neg));
    lua_pushcclosure(L, unary, 1);
    lua_setfield(L, -2, "__unm");
    lua_pop(L, 2);  // metatable, methods
    lua_setglobal(L, "buffer");
}

}  // namespace supple::music::detail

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
#include "buffer.h"

#include "budget.h"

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
namespace {
std::atomic<std::int64_t> allBytes{0};
}

std::int64_t liveBufferBytes() { return allBytes.load(); }

namespace {
// Owns a played buffer and its pool share. Members are destroyed in reverse
// order, so the values are freed before the bytes return to the pool.
struct Held {
    Reservation share, extra;
    std::shared_ptr<const BufferData> data;
};
}  // namespace

Status holdPlayedBuffers(std::vector<std::shared_ptr<const BufferData>>& buffers,
                         Reservation& evaluation) {
    if (!evaluation.bytes()) return {};
    // Take every shortfall before changing anything, so a refusal leaves the
    // plan as it was. admitBuffer keeps live bytes, and so the played ones,
    // within the evaluation's share; the shortfall is a guard.
    std::size_t total = 0;
    for (const auto& d : buffers) total += d->bytes;
    Reservation extra;
    if (total > evaluation.bytes()) {
        auto taken = Reservation::take(total - evaluation.bytes(), "keeping played buffers");
        if (!taken) return std::move(taken).error();
        extra = std::move(*taken);
    }
    for (auto& d : buffers) {
        auto held = std::make_shared<Held>();
        held->share = evaluation.split(d->bytes);
        if (held->share.bytes() < d->bytes)
            held->extra = extra.split(d->bytes - held->share.bytes());
        held->data = std::move(d);
        d = std::shared_ptr<const BufferData>(held, held->data.get());
    }
    return {};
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
using Complex = std::complex<double>;
using Data = std::shared_ptr<BufferData>;
constexpr double kMaxValues = static_cast<double>(kBufferBytes / sizeof(double));
constexpr double kTau = 2 * std::numbers::pi;
constexpr const char* kTooMany = "keep each buffer within 16777216 values (128 MiB)";

struct Handle {
    std::shared_ptr<const BufferData> data;
};

int misuse(lua_State* L, const std::string& message, const char* hint) {
    return bufferError(L, "music.buffer", message, hint);
}
int tooMany(lua_State* L, const std::string& message, const char* hint = kTooMany) {
    return bufferError(L, "music.limit", message, hint);
}
// A bad argument (music.arguments) with a hint.
int badArgument(lua_State* L, int index, const std::string& message, const char* hint) {
    builder(L).errorHint = hint;
    return luaL_argerror(L, index, message.c_str());
}
// The shortest text that reads back as v: 4, 2.5, -18000, 1e+300.
std::string show(double v) {
    char text[32];
    const auto [end, ec] = std::to_chars(text, text + sizeof text, v);
    return ec == std::errc{} ? std::string(text, end) : std::string("?");
}

// A whole count in least..most, checked before any allocation. The message
// says what was given and why it was refused.
std::size_t count(lua_State* L, int index, double least, double most, const char* what) {
    const double n = number(L, index);
    if (n != std::floor(n) || n < least || (n > most && most < kMaxValues))
        luaL_argerror(L, index, (std::string(what) + " (got " + show(n) + ")").c_str());
    if (n > most) tooMany(L, "a buffer would hold too many values");
    return static_cast<std::size_t>(n);
}
double rateArgument(lua_State* L, int index) {
    return range(L, index, 1, 768000, "use a sample rate from 1 to 768000 Hz");
}
Data make(lua_State* L, std::size_t n, double rate, bool complex = false) {
    return newBuffer(L, n, rate, complex);
}
double sampleRate(lua_State* L) { return builder(L).context.sampleRate; }

// Checks for cancellation every kCancelWork units of a long native loop,
// so a cancelled job stops promptly inside one large operation too.
constexpr std::size_t kCancelWork = std::size_t{1} << 16;
class Pacer {
  public:
    explicit Pacer(lua_State* L) : L_(L), b_(builder(L)) {}
    void step(std::size_t units) {
        if ((done_ += units) < kCancelWork) return;
        done_ = 0;
        if (b_.cancelled && b_.cancelled()) bufferCancelled(L_);
    }

  private:
    lua_State* L_;
    Builder& b_;
    std::size_t done_ = 0;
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
    // The profile's limits. Each buffer keeps the Interactive size (kMaxValues).
    const auto limit = b.budget.bufferWork;
    const auto memory = b.budget.bufferBytes;
    if (!(work <= static_cast<double>(limit - b.bufferWork)))
        bufferError(L, "music.limit", "buffer work limit reached (" + millions(limit) + " units)",
                    "use shorter buffers, fewer FFT frames or a smaller convolution. Place many "
                    "sounds in one long buffer with buffer.mix(length, {{b, at}, ...}), not with "
                    "pad and +");
    b.bufferWork += static_cast<std::uint64_t>(work);
    if (!(bytes <= static_cast<double>(memory)))
        bufferError(L, "music.limit", "a buffer operation needs more than " + mebibytes(memory),
                    "slice the input or process it in shorter sections");
    const auto& ledger = *b.bufferLedger;
    if (static_cast<double>(ledger.live) + bytes > static_cast<double>(memory)) {
        // Lua sees only a small handle. Collect unreachable buffers once
        // before refusing, so a loop that drops its old values keeps going.
        lua_gc(L, LUA_GCCOLLECT);
        ++b.bufferCollections;
    }
    if (static_cast<double>(ledger.live) + bytes > static_cast<double>(memory))
        bufferError(L, "music.limit", "buffers alive at once would exceed " + mebibytes(memory),
                    "drop references to buffers you no longer need, or slice long recordings");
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
// Elementwise arithmetic and math

// A scalar or a buffer.
struct Operand {
    const BufferData* data = nullptr;
    double scalar = 0;
};
Operand operand(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TNUMBER) return {nullptr, number(L, index)};
    if (luaL_testudata(L, index, kSignal))
        misuse(L, "a buffer is data, not a signal",
               "play it as a signal with b:play(t), then combine signals");
    return {checkBuffer(L, index), 0};
}
Complex at(const Operand& o, std::size_t i) {
    if (!o.data) return {o.scalar, 0};
    if (o.data->complex) return {o.data->values[2 * i], o.data->values[2 * i + 1]};
    return {o.data->values[i], 0};
}
double realAt(const Operand& o, std::size_t i) { return o.data ? o.data->values[i] : o.scalar; }

// Buffers among `ops` share one length and rate. Returns the first buffer.
const BufferData* conform(lua_State* L, std::initializer_list<Operand> ops) {
    const BufferData* shape = nullptr;
    for (const auto& o : ops) {
        if (!o.data) continue;
        if (!shape) {
            shape = o.data;
            continue;
        }
        if (o.data->size() != shape->size())
            misuse(L, "buffers need the same length for elementwise operations",
                   "use b:sub(i, j) or b:pad(before, after) to match lengths");
        if (o.data->rate != shape->rate)
            misuse(L, "buffers have different sample rates",
                   "resample one with b:resample(rate) or relabel it with b:with_rate(rate)");
    }
    if (!shape) misuse(L, "expected at least one buffer", "use a buffer operand");
    return shape;
}

// Elementwise functions of two operands. `complex` is set for the four
// that also take complex bins; masks are 1 where the comparison holds.
struct Pair {
    const char* key;   // metamethod or method name
    const char* what;  // named in non-finite errors
    double (*real)(double, double);
    Complex (*complex)(Complex, Complex);
};
constexpr Pair kPairs[] = {
    {"__add", "add", [](double p, double q) { return p + q; },
     [](Complex p, Complex q) { return p + q; }},
    {"__sub", "sub", [](double p, double q) { return p - q; },
     [](Complex p, Complex q) { return p - q; }},
    {"__mul", "mul", [](double p, double q) { return p * q; },
     [](Complex p, Complex q) {
         return Complex{p.real() * q.real() - p.imag() * q.imag(),
                        p.real() * q.imag() + p.imag() * q.real()};
     }},
    {"__div", "div", [](double p, double q) { return p / q; },
     [](Complex p, Complex q) {
         const double d = q.real() * q.real() + q.imag() * q.imag();
         return Complex{(p.real() * q.real() + p.imag() * q.imag()) / d,
                        (p.imag() * q.real() - p.real() * q.imag()) / d};
     }},
    {"__pow", "pow", [](double p, double q) { return std::pow(p, q); }, nullptr},
    {"minimum", "buffer.minimum", [](double p, double q) { return std::min(p, q); }, nullptr},
    {"maximum", "buffer.maximum", [](double p, double q) { return std::max(p, q); }, nullptr},
    {"atan2", "buffer.atan2", [](double p, double q) { return std::atan2(p, q); }, nullptr},
    {"gt", "gt", [](double p, double q) { return p > q ? 1. : 0.; }, nullptr},
    {"lt", "lt", [](double p, double q) { return p < q ? 1. : 0.; }, nullptr},
    {"ge", "ge", [](double p, double q) { return p >= q ? 1. : 0.; }, nullptr},
    {"le", "le", [](double p, double q) { return p <= q ? 1. : 0.; }, nullptr},
    {"eq", "eq", [](double p, double q) { return p == q ? 1. : 0.; }, nullptr},
    {"ne", "ne", [](double p, double q) { return p != q ? 1. : 0.; }, nullptr},
};

int binary(lua_State* L) {
    const auto& op = kPairs[lua_tointeger(L, lua_upvalueindex(1))];
    if (lua_gettop(L) != 2) return misuse(L, "expected two operands", "e.g. a + b or a:gt(0.5)");
    const auto x = operand(L, 1), y = operand(L, 2);
    const auto* shape = conform(L, {x, y});
    const bool complex = (x.data && x.data->complex) || (y.data && y.data->complex);
    if (complex && !op.complex)
        return misuse(L, "this operation needs real buffers",
                      "complex bins support + - * /. Use X:abs() or X:real() first");
    const double n = static_cast<double>(shape->size());
    admitBuffer(L, 2 * n, (complex ? 16 : 8) * n);
    return produceBuffer(L, op.what, [&] {
        auto out = make(L, shape->size(), shape->rate, complex);
        auto& v = out->values;
        for (std::size_t i = 0; i < shape->size(); ++i) {
            if (!complex) {
                v[i] = op.real(realAt(x, i), realAt(y, i));
                continue;
            }
            const Complex r = op.complex(at(x, i), at(y, i));
            v[2 * i] = r.real();
            v[2 * i + 1] = r.imag();
        }
        return out;
    });
}

// Elementwise functions of one value. `real` maps real values; `part`
// maps complex bins to real values. Missing means the operation refuses
// that kind.
struct Map {
    const char* name;
    double (*real)(double);
    double (*part)(double re, double im);
};
constexpr Map kMaps[] = {
    {"abs", [](double a) { return std::abs(a); },
     [](double re, double im) { return std::hypot(re, im); }},
    {"sqrt", [](double a) { return std::sqrt(a); }, nullptr},
    {"exp", [](double a) { return std::exp(a); }, nullptr},
    {"log", [](double a) { return std::log(a); }, nullptr},
    {"log10", [](double a) { return std::log10(a); }, nullptr},
    {"log2", [](double a) { return std::log2(a); }, nullptr},
    {"sin", [](double a) { return std::sin(a); }, nullptr},
    {"cos", [](double a) { return std::cos(a); }, nullptr},
    {"tan", [](double a) { return std::tan(a); }, nullptr},
    {"tanh", [](double a) { return std::tanh(a); }, nullptr},
    {"atan", [](double a) { return std::atan(a); }, nullptr},
    {"floor", [](double a) { return std::floor(a); }, nullptr},
    {"ceil", [](double a) { return std::ceil(a); }, nullptr},
    {"round", [](double a) { return std::round(a); }, nullptr},
    {"sign", [](double a) { return a > 0   ? 1.
                                   : a < 0 ? -1.
                                           : 0.; }, nullptr},
    {"db", [](double a) { return 20 * std::log10(std::abs(a)); }, nullptr},
    {"undb", [](double a) { return std::pow(10., a / 20); }, nullptr},
    {"real", nullptr, [](double re, double) { return re; }},
    {"imag", nullptr, [](double, double im) { return im; }},
    {"angle", nullptr, [](double re, double im) { return std::atan2(im, re); }},
};

int unary(lua_State* L) {
    const auto& op = kMaps[lua_tointeger(L, lua_upvalueindex(1))];
    arity(L, 1, 1, "this buffer method takes no arguments, e.g. b:abs()");
    const auto* d = checkBuffer(L, 1);
    if (d->complex && !op.part)
        return misuse(L, "this operation needs a real buffer",
                      "take X:abs(), X:angle(), X:real() or X:imag() of complex bins first");
    if (!d->complex && !op.real)
        return misuse(L, "this operation needs complex bins", "use buffer.complex(re, im)");
    const auto n = d->size();
    admitBuffer(L, 4. * static_cast<double>(d->values.size()), 8. * static_cast<double>(n));
    return produceBuffer(L, op.name, [&] {
        auto out = make(L, n, d->rate);
        const auto& x = d->values;
        for (std::size_t i = 0; i < n; ++i)
            out->values[i] = d->complex ? op.part(x[2 * i], x[2 * i + 1]) : op.real(x[i]);
        return out;
    });
}

// Operations that keep a buffer's kind and move or combine whole values.
enum class Shape { Neg, Conj, Reverse, WithRate, Cumsum, Diff };
constexpr std::pair<const char*, Shape> kShapes[] = {{"conj", Shape::Conj},
                                                     {"reverse", Shape::Reverse},
                                                     {"with_rate", Shape::WithRate},
                                                     {"cumsum", Shape::Cumsum},
                                                     {"diff", Shape::Diff}};

int reshape(lua_State* L) {
    const auto op = static_cast<Shape>(lua_tointeger(L, lua_upvalueindex(1)));
    const auto* d = checkBuffer(L, 1);
    double rate = d->rate;
    if (op == Shape::WithRate) {
        arity(L, 2, 2, "use b:with_rate(rate)");
        rate = rateArgument(L, 2);
    } else if (op != Shape::Neg) {  // Lua passes a second, dummy operand to __unm.
        arity(L, 1, 1, "this buffer method takes no arguments, e.g. b:reverse()");
    }
    if (d->complex && (op == Shape::Cumsum || op == Shape::Diff))
        return misuse(L, "this operation needs a real buffer",
                      "take X:abs(), X:angle(), X:real() or X:imag() of complex bins first");
    if (!d->complex && op == Shape::Conj)
        return misuse(L, "this operation needs complex bins", "use buffer.complex(re, im)");
    if (op == Shape::Diff && d->size() < 2)
        return misuse(L, "b:diff() needs at least two values", "use a longer buffer");
    const std::size_t n = op == Shape::Diff ? d->size() - 1 : d->size();
    const double width = d->complex ? 16 : 8;
    admitBuffer(L, 4. * static_cast<double>(d->values.size()), width * static_cast<double>(n));
    const char* what = op == Shape::Neg ? "unm" : kShapes[static_cast<int>(op) - 1].first;
    return produceBuffer(L, what, [&] {
        auto out = make(L, n, rate, d->complex);
        auto& v = out->values;
        const auto& x = d->values;
        const std::size_t w = d->complex ? 2 : 1;
        double sum = 0;
        for (std::size_t i = 0; i < v.size(); ++i) switch (op) {
                case Shape::Neg:
                    v[i] = -x[i];
                    break;
                case Shape::Conj:
                    v[i] = i % 2 ? -x[i] : x[i];
                    break;
                case Shape::Reverse:
                    v[i] = x[(n - 1 - i / w) * w + i % w];
                    break;
                case Shape::WithRate:
                    v[i] = x[i];
                    break;
                case Shape::Cumsum:
                    v[i] = sum += x[i];
                    break;
                case Shape::Diff:
                    v[i] = x[i + 1] - x[i];
                    break;
            }
        return out;
    });
}

int clip(lua_State* L) {
    arity(L, 3, 3, "use b:clip(low, high)");
    const auto* d = checkRealBuffer(L, 1);
    const double lo = number(L, 2), hi = number(L, 3);
    if (!(lo <= hi)) return misuse(L, "b:clip needs low <= high", "swap the limits");
    const double n = static_cast<double>(d->size());
    admitBuffer(L, n, 8 * n);
    return produceBuffer(L, "clip", [&] {
        auto out = make(L, d->size(), d->rate);
        for (std::size_t i = 0; i < d->size(); ++i)
            out->values[i] = std::clamp(d->values[i], lo, hi);
        return out;
    });
}

int normalize(lua_State* L) {
    arity(L, 1, 2, "use b:normalize([peak])");
    const auto* d = checkRealBuffer(L, 1);
    const double target = lua_isnoneornil(L, 2) ? 1 : range(L, 2, 0, 1e6, "use a peak of 0..1e6");
    const double n = static_cast<double>(d->size());
    admitBuffer(L, 2 * n, 8 * n);
    double peak = 0;
    for (const double v : d->values) peak = std::max(peak, std::abs(v));
    if (peak == 0)
        return misuse(L, "cannot normalize a silent buffer", "check that the buffer has signal");
    // Divide by the peak first: a subnormal peak would overflow target / peak.
    return produceBuffer(L, "normalize", [&] {
        auto out = make(L, d->size(), d->rate);
        for (std::size_t i = 0; i < d->size(); ++i) out->values[i] = d->values[i] / peak * target;
        return out;
    });
}

// where(mask, a, b): a where the mask is nonzero, b elsewhere. a and b are
// buffers or numbers; either may be complex.
int where(lua_State* L) {
    arity(L, 3, 3, "use buffer.where(mask, a, b)");
    const Operand mask{checkRealBuffer(L, 1), 0};
    const auto x = operand(L, 2), y = operand(L, 3);
    const auto* shape = conform(L, {mask, x, y});
    const bool complex = (x.data && x.data->complex) || (y.data && y.data->complex);
    const double n = static_cast<double>(shape->size());
    admitBuffer(L, 2 * n, (complex ? 16 : 8) * n);
    return produceBuffer(L, "buffer.where", [&] {
        auto out = make(L, shape->size(), shape->rate, complex);
        for (std::size_t i = 0; i < shape->size(); ++i) {
            const Complex r = at(mask.data->values[i] != 0 ? x : y, i);
            if (complex)
                out->values[2 * i] = r.real(), out->values[2 * i + 1] = r.imag();
            else
                out->values[i] = r.real();
        }
        return out;
    });
}

// ---------------------------------------------------------------------------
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

// Lets Lua's collector catch up with the native bytes of a part that has
// just become garbage. Lua sees only a small handle per buffer, so without
// this a long stream of parts piles up until the memory limit forces a
// full collection. Collection timing never changes a result.
void releasePart(lua_State* L, std::size_t bytes) {
    lua_gc(L, LUA_GCSTEP, static_cast<int>(std::min<std::size_t>(bytes / 1024, 1 << 20)));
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

// ---------------------------------------------------------------------------
// Filters

// Coefficients from a buffer or a Lua list of finite numbers.
std::vector<double> coefficients(lua_State* L, int index, const char* name) {
    const auto* d = toBuffer(L, index);
    if (!d && lua_type(L, index) != LUA_TTABLE)
        luaL_argerror(L, index, "expected a buffer or a list of numbers");
    const auto n = d ? d->size() : static_cast<std::size_t>(lua_rawlen(L, index));
    if (n < 1 || n > 65536)
        tooMany(L, std::string("filter ") + name + " needs 1 to 65536 coefficients",
                "use a shorter filter, or buffer.convolve for a long FIR");
    std::vector<double> out;
    if (d) {
        if (d->complex) misuse(L, std::string("filter ") + name + " must be real", "use real taps");
        out = d->values;
    } else {
        for (std::size_t i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, static_cast<lua_Integer>(i));
            const bool ok = lua_type(L, -1) == LUA_TNUMBER && std::isfinite(lua_tonumber(L, -1));
            out.push_back(lua_tonumber(L, -1));
            lua_pop(L, 1);
            if (!ok)
                misuse(L, std::string("filter ") + name + " needs a list of finite numbers",
                       "e.g. buffer.filter({0.1}, {1, -0.9}, x)");
        }
    }
    return out;
}

// scipy.signal.lfilter(b, a, x) in transposed direct form II, from rest:
// a[1] y[n] = sum b[k+1] x[n-k] - sum_{k>=1} a[k+1] y[n-k].
int filter(lua_State* L) {
    arity(L, 3, 3, "use buffer.filter(b, a, x), e.g. buffer.filter({0.1}, {1, -0.9}, x)");
    auto num = coefficients(L, 1, "b");
    auto den = coefficients(L, 2, "a");
    const auto* x = checkRealBuffer(L, 3);
    if (den[0] == 0)
        return misuse(L, "buffer.filter needs a[1] different from 0",
                      "a[1] scales the output; write the feedback taps after it, e.g. {1, -0.9}");
    const std::size_t m = std::max(num.size(), den.size());
    const double n = static_cast<double>(x->size());
    admitBuffer(L, n * 2 * static_cast<double>(m), 8 * n + 24 * static_cast<double>(m));
    return produceBuffer(
        L, "buffer.filter",
        [&] {
            num.resize(m), den.resize(m);
            const double a0 = den[0];
            for (auto& c : num) c /= a0;
            for (auto& c : den) c /= a0;
            std::vector<double> z(m);  // z[m - 1] stays 0
            auto out = make(L, x->size(), x->rate);
            Pacer pace(L);
            for (std::size_t i = 0; i < x->size(); ++i) {
                const double in = x->values[i];
                const double y = num[0] * in + z[0];
                for (std::size_t k = 1; k < m; ++k) z[k - 1] = num[k] * in - den[k] * y + z[k];
                out->values[i] = y;
                pace.step(m);
            }
            return out;
        },
        "the filter is unstable or overflowed: keep the roots of a inside the unit circle "
        "(for a one-pole {1, -p}, |p| < 1)");
}

// ---------------------------------------------------------------------------
// Transforms

double fftWork(double n) { return 6 * n * std::max(1., std::ceil(std::log2(n))) + 4 * n; }
constexpr double kFftMax = 1 << 22;
constexpr std::size_t kFrameMax = 65536;
// Frames one streamed istft may ask for.
constexpr std::size_t kStreamFrames = std::size_t{1} << 20;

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

int fftFailed(lua_State* L, const char* what) {
    return misuse(L, std::string(what) + " failed", "check the input size");
}

int fft(lua_State* L) {
    enum { Forward, Inverse, RealForward, RealInverse };
    const int kind = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    const char* names[] = {"buffer.fft", "buffer.ifft", "buffer.rfft", "buffer.irfft"};
    arity(L, 1, kind == RealInverse ? 2 : 1,
          kind == RealInverse ? "use buffer.irfft(bins [, size])" : "use buffer.fft(x)");
    const auto* d = kind == RealForward ? checkRealBuffer(L, 1) : checkBuffer(L, 1);
    if (kind == RealInverse && !d->complex)
        return misuse(L, "buffer.irfft needs complex bins", "use the result of buffer.rfft");
    std::size_t n = d->size();
    if (kind == RealInverse)
        n = lua_isnoneornil(L, 2) ? 2 * (d->size() - 1)
                                  : count(L, 2, 1, kFftMax, "use a whole FFT size of at least 1");
    if (n < 1) return misuse(L, "buffer.irfft needs a size", "pass the original length");
    if (static_cast<double>(n) > kFftMax)
        return tooMany(L, "FFT size is limited to 4194304",
                       "transform shorter sections, e.g. with buffer.stft");
    const double size = static_cast<double>(n);
    const double outValues = kind == RealForward   ? 2 * (size / 2 + 1)
                             : kind == RealInverse ? size
                                                   : 2 * size;
    admitBuffer(L, fftWork(size) * (kind <= Inverse ? 2 : 1),
                8 * outValues + (kind <= Inverse ? 40 * size : 8 * size + 16) + fftScratch(n));
    return produceBuffer(L, names[kind], [&]() -> Data {
        if (kind == Forward || kind == Inverse) {
            auto out = make(L, n, d->rate, true);
            std::vector<double> re(n), im(n);
            for (std::size_t i = 0; i < n; ++i) {
                re[i] = d->complex ? d->values[2 * i] : d->values[i];
                im[i] = d->complex ? d->values[2 * i + 1] : 0;
            }
            if (!complexDft(re.data(), im.data(), n, kind == Inverse, out->values))
                fftFailed(L, names[kind]);
            return out;
        }
        dsp::RealFft fft;
        fft.prepare(n);
        std::vector<Complex> bins(n / 2 + 1);
        if (kind == RealForward) {
            if (!fft.forward(d->values, bins)) fftFailed(L, names[kind]);
            auto out = make(L, bins.size(), d->rate, true);
            for (std::size_t k = 0; k < bins.size(); ++k) {
                out->values[2 * k] = bins[k].real();
                out->values[2 * k + 1] = bins[k].imag();
            }
            return out;
        }
        // Missing bins are zero and extra bins are ignored, as in NumPy.
        for (std::size_t k = 0; k < std::min(bins.size(), d->size()); ++k)
            bins[k] = {d->values[2 * k], d->values[2 * k + 1]};
        auto out = make(L, n, d->rate);
        if (!fft.inverse(bins, out->values)) fftFailed(L, names[kind]);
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
    const auto *x = checkRealBuffer(L, 1), *y = checkRealBuffer(L, 2);
    if (x->rate != y->rate)
        return misuse(L, "buffer.convolve needs one sample rate",
                      "resample the impulse response to the signal's rate first");
    int mode = 0;
    if (!lua_isnoneornil(L, 3)) {
        const std::string_view text = luaL_checkstring(L, 3);
        if (text == "same")
            mode = 1;
        else if (text == "valid")
            mode = 2;
        else if (text != "full")
            return luaL_argerror(L, 3, "choose 'full', 'same' or 'valid'");
    }
    const auto na = x->size(), nb = y->size();
    const auto total = na + nb - 1;
    const auto longer = std::max(na, nb), shorter = std::min(na, nb);
    const std::size_t n = mode == 0 ? total : mode == 1 ? longer : longer - shorter + 1;
    const std::size_t from = mode == 0 ? 0 : mode == 1 ? (shorter - 1) / 2 : shorter - 1;
    if (static_cast<double>(total) > kFftMax)
        return tooMany(L, "convolution length is limited to 4194304",
                       "shorten the signal or the impulse response");
    const auto padded = smooth(total);
    const double direct = static_cast<double>(na) * static_cast<double>(nb);
    const double spectral = 3 * fftWork(static_cast<double>(padded)) + 4. * double(padded);
    const bool viaFft = spectral < direct;
    admitBuffer(L, std::min(direct, spectral) + static_cast<double>(n),
                8. * static_cast<double>(n) +
                    (viaFft ? 32. * double(padded) + 16 + fftScratch(padded) : 8. * double(total)));
    return produceBuffer(L, "buffer.convolve", [&] {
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
            if (!ok) fftFailed(L, "buffer.convolve");
        }
        auto out = make(L, n, x->rate);
        std::copy_n(full.begin() + static_cast<std::ptrdiff_t>(from), n, out->values.begin());
        return out;
    });
}

// The offline windowed-sinc resampler shared with the rest of the host
// (audio::resample, ADR-0149).
// It works in 32-bit floats. Equal rates copy the values exactly.
int resample(lua_State* L) {
    arity(L, 2, 2, "use b:resample(rate)");
    const auto* d = checkRealBuffer(L, 1);
    const double target = rateArgument(L, 2);
    const double ratio = target / d->rate;
    if (ratio < .125 || ratio > 8)
        return misuse(L, "resample by a factor from 1/8 to 8 at a time",
                      "resample in two steps for a larger change");
    const double size = static_cast<double>(d->size());
    const double n = target == d->rate ? size : std::round(size * ratio);
    if (n < 1) return misuse(L, "the resampled buffer would be empty", "use a longer buffer");
    if (n > kMaxValues) return tooMany(L, "the resampled buffer would hold too many values");
    const double taps = std::min(4096., 2 * std::ceil(32 / std::min(1., ratio)));
    admitBuffer(L, target == d->rate ? size : 2 * taps * 2048 + n * taps + size,
                8 * n + 8 * taps * 2048 + 4 * (size + n));
    for (const double v : d->values)
        if (std::abs(v) > 1e30)
            return misuse(L, "values are too large to resample", "scale the buffer down first");
    return produceBuffer(L, "resample", [&] {
        if (target == d->rate) {
            auto out = make(L, d->size(), target);
            out->values = d->values;
            return out;
        }
        audio::AudioData in;
        in.sampleRate = d->rate;
        in.channels.emplace_back(d->values.begin(), d->values.end());
        const auto result = audio::resample(in, target);
        if (!result || result->channels.front().empty())
            misuse(L, "resampling failed", "check the rates");
        const auto& samples = result->channels.front();
        auto out = make(L, samples.size(), target);
        std::copy(samples.begin(), samples.end(), out->values.begin());
        return out;
    });
}

// numpy.interp: piecewise linear through (xp, fp), holding the end values.
int interp(lua_State* L) {
    arity(L, 3, 3, "use buffer.interp(x, xp, fp)");
    const bool scalar = lua_type(L, 1) == LUA_TNUMBER;
    const double at = scalar ? number(L, 1) : 0;
    const auto* x = scalar ? nullptr : checkRealBuffer(L, 1);
    const auto *xp = checkRealBuffer(L, 2), *fp = checkRealBuffer(L, 3);
    if (xp->size() != fp->size())
        return misuse(L, "xp and fp need the same length", "pair each position with a value");
    const auto m = xp->size();
    for (std::size_t i = 1; i < m; ++i)
        if (!(xp->values[i] > xp->values[i - 1]))
            return misuse(L, "xp must increase strictly", "sort the positions and remove repeats");
    const double n = scalar ? 1 : static_cast<double>(x->size());
    admitBuffer(L, static_cast<double>(m) + n * (2 + std::ceil(std::log2(double(m) + 1))),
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
    return produceBuffer(L, "buffer.interp", [&] {
        auto out = make(L, x->size(), x->rate);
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
    const auto* d = checkRealBuffer(L, 1);
    const auto size = count(L, 2, 16, double(kFrameMax), "use an even frame size from 16 to 65536");
    if (size % 2) return luaL_argerror(L, 2, "use an even frame size from 16 to 65536");
    const auto hop = count(L, 3, 1, static_cast<double>(size / 2), "use a hop of 1 to size/2");
    const auto frames = (d->size() + hop - 1) / hop + 1;
    if (frames > 16384)
        return tooMany(L, "buffer.stft makes at most 16384 frames",
                       "use a larger hop or a shorter signal");
    const double bins = static_cast<double>(size / 2 + 1);
    admitBuffer(L, static_cast<double>(frames) * (fftWork(double(size)) + 2. * double(size)),
                static_cast<double>(frames) * 16 * bins + 16. * bins + 8. * double(size) +
                    fftScratch(size));
    lua_createtable(L, static_cast<int>(frames), 0);
    dsp::RealFft fft;
    std::vector<double> frame(size);
    std::vector<Complex> spectrum(size / 2 + 1);
    fft.prepare(size);
    const auto n = static_cast<std::ptrdiff_t>(d->size());
    for (std::size_t k = 0; k < frames; ++k) {
        const auto name = "buffer.stft frame " + std::to_string(k + 1);
        produceBuffer(L, name.c_str(), [&] {
            const auto start =
                static_cast<std::ptrdiff_t>(k * hop) - static_cast<std::ptrdiff_t>(size / 2);
            for (std::size_t j = 0; j < size; ++j) {
                const auto s = start + static_cast<std::ptrdiff_t>(j);
                frame[j] =
                    s >= 0 && s < n ? d->values[static_cast<std::size_t>(s)] * window(j, size) : 0.;
            }
            if (!fft.forward(frame, spectrum)) fftFailed(L, "buffer.stft");
            auto out = make(L, spectrum.size(), d->rate, true);
            for (std::size_t i = 0; i < spectrum.size(); ++i) {
                out->values[2 * i] = spectrum[i].real();
                out->values[2 * i + 1] = spectrum[i].imag();
            }
            return out;
        });
        lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
    }
    return 1;
}

// Overlap-adds inverse frames into `sum`, dividing by the summed squared
// window at the end (istft below).
class Synthesis {
  public:
    Synthesis(std::size_t bins, std::size_t hop, std::vector<double>& sum)
        : bins_(bins),
          size_(2 * (bins - 1)),
          hop_(hop),
          sum_(sum),
          weight_(sum.size()),
          frame_(size_),
          spectrum_(bins) {
        fft_.prepare(size_);
    }
    // Frame k counts from 0.
    bool add(const BufferData& f, std::size_t k) {
        for (std::size_t i = 0; i < bins_; ++i)
            spectrum_[i] = {f.values[2 * i], f.values[2 * i + 1]};
        if (!fft_.inverse(spectrum_, frame_)) return false;
        const auto start =
            static_cast<std::ptrdiff_t>(k * hop_) - static_cast<std::ptrdiff_t>(size_ / 2);
        const auto n = static_cast<std::ptrdiff_t>(sum_.size());
        for (std::size_t j = 0; j < size_; ++j) {
            const auto s = start + static_cast<std::ptrdiff_t>(j);
            if (s < 0 || s >= n) continue;
            const double w = window(j, size_);
            sum_[static_cast<std::size_t>(s)] += frame_[j] * w;
            weight_[static_cast<std::size_t>(s)] += w * w;
        }
        return true;
    }
    void finish() {
        for (std::size_t i = 0; i < sum_.size(); ++i) sum_[i] /= weight_[i];
    }

  private:
    std::size_t bins_, size_, hop_;
    std::vector<double>& sum_;
    std::vector<double> weight_, frame_;
    std::vector<Complex> spectrum_;
    dsp::RealFft fft_;
};

// The frame sizes istft accepts, checked on the first frame.
void checkSynthesisBins(lua_State* L, std::size_t bins) {
    if (bins < 9) misuse(L, "the frames are too short", "use a frame size of at least 16");
    if (bins > kFrameMax / 2 + 1)
        tooMany(L, "buffer.istft frames are limited to size 65536",
                "use frames from buffer.stft, at most 32769 bins each");
}

// Charges an inverse of `frames` frames into `n` values: the result
// accumulates the windowed sum in place; the weights, one frame and its
// spectrum are scratch.
void admitSynthesis(lua_State* L, std::size_t frames, std::size_t size, std::size_t n) {
    if (static_cast<double>(n) > kMaxValues)
        tooMany(L, "buffer.istft would hold too many values",
                "pass a shorter length, or use fewer frames or a smaller hop");
    admitBuffer(
        L, static_cast<double>(frames) * (fftWork(double(size)) + 3. * double(size)) + double(n),
        16. * static_cast<double>(n) + 8. * double(size) + 8. * double(size / 2 + 1) * 2 +
            fftScratch(size));
}

// buffer.istft(count, hop, fn [, length]): frame k comes from fn(k) and is
// added as soon as it arrives, so only the result and one frame need to be
// alive. Long freezes and stretches no longer keep a list of every frame.
int istftStream(lua_State* L) {
    arity(L, 3, 4, "use buffer.istft(count, hop, function(k) return frame end [, length])");
    const auto frames =
        count(L, 1, 2, double(kStreamFrames), "use a whole count of 2 to 1048576 frames");
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_settop(L, 4);  // frames go above the arguments; slot 4 stays the length
    constexpr const char* kSame =
        "return complex bins of one size and rate from every call, as buffer.stft makes them";
    const auto next = [&](std::size_t k) {
        lua_pushvalue(L, 3);
        lua_pushinteger(L, static_cast<lua_Integer>(k));
        lua_call(L, 1, 1);
        const auto* f = toBuffer(L, -1);
        if (!f || !f->complex)
            misuse(L, "buffer.istft frame " + std::to_string(k) + " is not complex bins", kSame);
        return f;
    };
    // The first frame fixes the size and rate; it stays on the stack.
    const auto* first = next(1);
    const auto bins = first->size();
    const double rate = first->rate;
    checkSynthesisBins(L, bins);
    const auto size = 2 * (bins - 1);
    const auto hop = count(L, 2, 1, static_cast<double>(size / 2), "use the hop given to stft");
    const auto most = (frames - 1) * hop;
    const auto n = lua_isnoneornil(L, 4) ? most
                                         : count(L, 4, 1, static_cast<double>(most),
                                                 "use a length up to the last centre");
    admitSynthesis(L, frames, size, n);
    return produceBuffer(L, "buffer.istft", [&] {
        auto out = make(L, n, rate);
        Synthesis synth(bins, hop, out->values);
        if (!synth.add(*first, 0)) fftFailed(L, "buffer.istft");
        lua_pop(L, 1);
        for (std::size_t k = 2; k <= frames; ++k) {
            const auto* f = next(k);
            if (f->size() != bins || f->rate != rate)
                misuse(L,
                       "buffer.istft frame " + std::to_string(k) + " has " +
                           std::to_string(f->size()) + " bins at " + show(f->rate) +
                           " Hz; the first had " + std::to_string(bins) + " at " + show(rate) +
                           " Hz",
                       kSame);
            if (!synth.add(*f, k - 1)) fftFailed(L, "buffer.istft");
            const auto bytes = f->bytes;
            lua_pop(L, 1);
            // The frame's own operations checked cancellation; check here too
            // for a function that returns one prepared frame every time.
            admitBuffer(L, 0, 0);
            releasePart(L, bytes);
        }
        synth.finish();
        return out;
    });
}

int istft(lua_State* L) {
    if (lua_type(L, 1) == LUA_TNUMBER) return istftStream(L);
    arity(L, 2, 3, "use buffer.istft(frames, hop [, length])");
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto frames = static_cast<std::size_t>(lua_rawlen(L, 1));
    if (frames < 2 || frames > 16384)
        return misuse(L, "buffer.istft needs 2 to 16384 frames", "use the list from buffer.stft");
    // The list stays an argument, so its handles outlive this call.
    std::vector<const BufferData*> list;
    for (std::size_t k = 1; k <= frames; ++k) {
        lua_rawgeti(L, 1, static_cast<lua_Integer>(k));
        const auto* f = toBuffer(L, -1);
        lua_pop(L, 1);
        if (!f || !f->complex ||
            (k > 1 && (f->size() != list[0]->size() || f->rate != list[0]->rate)))
            return misuse(L, "buffer.istft needs a list of complex frames of one size and rate",
                          "keep each edited frame the same length as buffer.stft made it");
        list.push_back(f);
    }
    const auto bins = list[0]->size();
    const double rate = list[0]->rate;
    checkSynthesisBins(L, bins);
    const auto size = 2 * (bins - 1);
    const auto hop = count(L, 2, 1, static_cast<double>(size / 2), "use the hop given to stft");
    const auto most = (frames - 1) * hop;
    const auto n = lua_isnoneornil(L, 3) ? most
                                         : count(L, 3, 1, static_cast<double>(most),
                                                 "use a length up to the last centre");
    admitSynthesis(L, frames, size, n);
    return produceBuffer(L, "buffer.istft", [&] {
        auto out = make(L, n, rate);
        Synthesis synth(bins, hop, out->values);
        for (std::size_t k = 0; k < frames; ++k)
            if (!synth.add(*list[k], k)) fftFailed(L, "buffer.istft");
        synth.finish();
        return out;
    });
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

void method(lua_State* L, const char* key, lua_CFunction fn, lua_Integer upvalue = -1) {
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
    for (lua_Integer i = 0; i < static_cast<lua_Integer>(std::size(kPairs)); ++i)
        if (kPairs[i].key[0] != '_') method(L, kPairs[i].key, guarded<binary>, i);
    for (lua_Integer i = 0; i < static_cast<lua_Integer>(std::size(kMaps)); ++i)
        method(L, kMaps[i].name, guarded<unary>, i);
    for (const auto& [key, op] : kShapes) method(L, key, guarded<reshape>, static_cast<int>(op));
    method(L, "clip", guarded<clip>);
    method(L, "normalize", guarded<normalize>);
    method(L, "where", guarded<where>);
    method(L, "sub", guarded<sub>);
    method(L, "take", guarded<take>);
    method(L, "pad", guarded<pad>);
    method(L, "tile", guarded<tile>);
    method(L, "concat", guarded<concat>);
    method(L, "mix", guarded<mix>);
    method(L, "filter", guarded<filter>);
    method(L, "fft", guarded<fft>, 0);
    method(L, "ifft", guarded<fft>, 1);
    method(L, "rfft", guarded<fft>, 2);
    method(L, "irfft", guarded<fft>, 3);
    method(L, "convolve", guarded<convolve>);
    method(L, "resample", guarded<resample>);
    method(L, "interp", guarded<interp>);
    method(L, "stft", guarded<stft>);
    method(L, "istft", guarded<istft>);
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
    for (lua_Integer i = 0; i < static_cast<lua_Integer>(std::size(kPairs)); ++i) {
        if (kPairs[i].key[0] != '_') continue;
        lua_pushinteger(L, i);
        lua_pushcclosure(L, guarded<binary>, 1);
        lua_setfield(L, -2, kPairs[i].key);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(Shape::Neg));
    lua_pushcclosure(L, guarded<reshape>, 1);
    lua_setfield(L, -2, "__unm");
    lua_pop(L, 2);  // metatable, methods
    lua_setglobal(L, "buffer");
}

}  // namespace supple::music::detail

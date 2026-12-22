// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Elementwise arithmetic and math on buffers.
#include "buffer_binding.h"

namespace supple::music::detail {
using namespace binding;
namespace {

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
}  // namespace

void binding::addMath(lua_State* L) {
    for (lua_Integer i = 0; i < static_cast<lua_Integer>(std::size(kPairs)); ++i)
        if (kPairs[i].key[0] != '_') method(L, kPairs[i].key, guarded<binary>, i);
    for (lua_Integer i = 0; i < static_cast<lua_Integer>(std::size(kMaps)); ++i)
        method(L, kMaps[i].name, guarded<unary>, i);
    for (const auto& [key, op] : kShapes) method(L, key, guarded<reshape>, static_cast<int>(op));
    method(L, "clip", guarded<clip>);
    method(L, "normalize", guarded<normalize>);
    method(L, "where", guarded<where>);
}

void binding::addOperators(lua_State* L) {
    for (lua_Integer i = 0; i < static_cast<lua_Integer>(std::size(kPairs)); ++i) {
        if (kPairs[i].key[0] != '_') continue;
        lua_pushinteger(L, i);
        lua_pushcclosure(L, guarded<binary>, 1);
        lua_setfield(L, -2, kPairs[i].key);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(Shape::Neg));
    lua_pushcclosure(L, guarded<reshape>, 1);
    lua_setfield(L, -2, "__unm");
}

}  // namespace supple::music::detail

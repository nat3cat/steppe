// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// One member of a document that may not have the expected shape: replies from
// a command, a saved layout, a report from another build. A value that is not
// an object, a missing member and a member of another type all give the
// fallback. Input that should be refused when it is wrong goes through
// core-schema instead.
#pragma once
#include <supple/json/value.h>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace supple::json {
inline std::string text(const Value& object, std::string_view key, std::string_view fallback = {}) {
    const Value* v = object.find(key);
    return v && v->isString() ? v->asString() : std::string(fallback);
}
inline bool flag(const Value& object, std::string_view key, bool fallback = false) {
    const Value* v = object.find(key);
    return v && v->isBool() ? v->asBool() : fallback;
}
inline double number(const Value& object, std::string_view key, double fallback = 0) {
    const Value* v = object.find(key);
    return v && v->isNumber() ? v->asDouble() : fallback;
}
// A whole number, also one written as 3.0; 3.5 gives the fallback.
inline std::int64_t integer(const Value& object, std::string_view key, std::int64_t fallback = 0) {
    const Value* v = object.find(key);
    if (!v || !v->isNumber()) return fallback;
    if (v->isInt()) return v->asInt();
    const double d = v->asDouble();
    return std::trunc(d) == d && std::isfinite(d) ? v->asInt() : fallback;
}
// The items of an array member; none when it is missing or not an array.
inline const Array& items(const Value& object, std::string_view key) {
    static const Array none;
    const Value* v = object.find(key);
    return v && v->isArray() ? v->asArray() : none;
}
}  // namespace supple::json

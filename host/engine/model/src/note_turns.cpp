// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "note_turns.h"

#include <supple/json/utf8.h>
#include <supple/model/schemas.h>
#include <algorithm>
#include <cmath>

namespace supple::model {
namespace detail {
Status checkKnob(const midi::Knob& knob) {
    const auto letter = [](char ch) { return ch >= 'a' && ch <= 'z'; };
    if (knob.key.empty() || knob.key.size() > 63 || !letter(knob.key.front()) ||
        std::any_of(knob.key.begin(), knob.key.end(),
                    [&](char ch) { return !letter(ch) && !(ch >= '0' && ch <= '9') && ch != '_'; }))
        return Error("schema.key", "invalid instrument parameter key", "/key",
                     "use the parameter key from the instrument");
    if (knob.name.empty() || knob.name.size() > 63 ||
        json::firstInvalidUtf8(knob.name) != std::string_view::npos ||
        std::any_of(knob.name.begin(), knob.name.end(),
                    [](unsigned char ch) { return ch < 32 || ch == 127; }))
        return Error("schema.type", "invalid instrument knob name", "/name",
                     "use 1 to 63 UTF-8 bytes without control characters");
    if (!(knob.minimum < knob.maximum) || !std::isfinite(knob.maximum - knob.minimum))
        return Error("schema.out_of_range", "invalid instrument knob range", "/max",
                     "use a finite positive range");
    return {};
}

Status checkTurns(std::span<const midi::Turn> turns, std::string_view path) {
    if (turns.size() > midi::kMaxTurns)
        return Error("schema.out_of_range", "too many knob turns on one note", std::string(path),
                     "turn up to eight knobs per note");
    std::string_view previous;
    for (std::size_t i = 0; i < turns.size(); ++i) {
        const auto& t = turns[i];
        auto at = [&] { return std::string(path) + "/" + std::to_string(i); };
        if (!t.knob) return Error("schema.type", "missing knob for a turn", at(), "supply a knob");
        if (auto valid = checkKnob(*t.knob); !valid) {
            auto error = valid.error();
            error.path = at();
            return error;
        }
        if (t.knob->key <= previous)
            return Error("schema.key", "duplicate or out-of-order note turns", at(),
                         "give each knob once, in parameter key order");
        previous = t.knob->key;
        if (t.amount == 0 || !std::isfinite(t.amount) ||
            std::abs(t.amount) > t.knob->maximum - t.knob->minimum)
            return Error("schema.out_of_range", "invalid amount for a knob turn", at(),
                         "use a nonzero signed amount up to the width of the knob's range");
    }
    return {};
}
}  // namespace detail

template <>
const schema::Schema<midi::Knob>& schemaOf<midi::Knob>() {
    static const auto def =
        schema::object<midi::Knob>("instrument_knob")
            .field("key", &midi::Knob::key, schema::string().minLength(1).maxLength(63))
            .field("name", &midi::Knob::name, schema::string().minLength(1).maxLength(63))
            .field("min", &midi::Knob::minimum, schema::number())
            .field("max", &midi::Knob::maximum, schema::number())
            .check([](const midi::Knob& knob, schema::CheckCtx& ctx) {
                if (auto valid = detail::checkKnob(knob); !valid) {
                    const auto& error = valid.error();
                    schema::CheckCtx at{ctx.errors, ctx.path + error.path, ctx.maxErrors};
                    at.error(error.code, error.message, error.hint);
                }
            })
            .build();
    return def;
}
}  // namespace supple::model

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Some of a session's objects as far as they sound: what the hashes of a freeze and of an edit's
// items are made of. Equal for copies of the same objects, whose IDs have other numbers.
#pragma once
#include <map>
#include <set>
#include <type_traits>

#include "supple/model/schemas.h"
#include "supple/model/session.h"

namespace supple::model {

// The IDs of a set numbered from 1 in each kind, in order.
inline std::map<Id, Id> renumbered(const std::set<Id>& ids) {
    std::map<Id, Id> out;
    Counters counters;
    for (Id id : ids) out[id] = Id{id.kind, ++counters[id.kind]};
    return out;
}

// An object without what does not sound: where a source's file lies when its hash says what it
// holds, a module's place and label, a cable's colour, whether a route's lane shows. IDs are
// written as `numbers` has them; one it lacks (a route's source module, like a side-chain's
// source, lies outside a print) stays as it is.
template <class T>
json::Value soundJson(const T& object, const std::map<Id, Id>& numbers) {
    auto value = toJson(object);
    auto& fields = value.asObject();
    if constexpr (std::is_same_v<T, MediaSource>) {
        if (!object.hash.empty()) fields.erase("path");
    } else if constexpr (std::is_same_v<T, RackModule>) {
        for (const char* key : {"x", "y", "label"}) fields.erase(key);
    } else if constexpr (std::is_same_v<T, Cable>) {
        fields.erase("color");
    } else if constexpr (std::is_same_v<T, Modulation>) {
        fields.erase("lane");
    }
    return remapIds(value, schemaOf<T>().jsonSchema(), numbers);
}

}  // namespace supple::model

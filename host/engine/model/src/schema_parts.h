// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the object schemas are built from.
#pragma once
#include <string>
#include <utility>
#include "supple/midi/midi.h"
#include "supple/schema/schema.h"

namespace supple::model {
using schema::ObjectBuilder;
using schema::Schema;

// Field helpers: `dflt(b, value)` marks the last field optional with that
// default and omits it from the output when equal.
template <class T, class M>
ObjectBuilder<T>& dflt(ObjectBuilder<T>& b, M value) {
    return b.defaultValue(std::move(value)).omitIfDefault();
}

inline Schema<int> intS() { return schema::integerOf<int>(); }
inline Schema<double> num() { return schema::number(); }
inline Schema<std::string> str() { return schema::string(); }
inline Schema<bool> boolean() { return schema::boolean(); }

Schema<midi::Sequence> sequenceSchema();
}  // namespace supple::model

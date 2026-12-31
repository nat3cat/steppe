// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <set>

#include "supple/model/schemas.h"

namespace supple::model::detail {

// For history, omit objects shared with the other version on both sides of
// the comparison. The ordinary project writer includes every object.
json::Value projectDocument(const Session& session, const Session* shared = nullptr);

// A history state inherits whole unchanged sections from the main document.
// Reuse decoded objects before cross-section repairs, so each version is still
// repaired and validated against its own tracks, routes, counters and tempo.
struct ProjectReader {
    explicit ProjectReader(json::Value input) : doc(std::move(input)) {}
    json::Value doc;
    const Session* base = nullptr;
    std::set<std::string_view> inherited;
    Result<Session> decode(std::vector<schema::Warning>* warnings = nullptr,
                           Session* raw = nullptr);
};

// Whether this build reads the format that a document says it has.
Status checkFormat(const json::Value& doc, std::vector<schema::Warning>* warnings = nullptr);

// What reading or writing a project gives instead of std::bad_alloc.
inline Error outOfMemory() {
    return Error("project.memory", "the project does not fit in memory", {},
                 "close other programs, or open it on a machine with more memory");
}

}  // namespace supple::model::detail

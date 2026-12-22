// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The key and chords of a scene's clips on the context track under a section
// (session-model "Writing the context from scenes").
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {

struct ContextWritten {
    bool written = false;
    std::int64_t keys = 0, chords = 0;
    std::optional<std::string> reason;  // why not: present, disagree, holds, no_context
    std::vector<std::string> clips;     // disagree: the two clips
    std::optional<std::int64_t> bar;    // disagree: the project bar
    std::optional<std::string> message;
};
schema::Schema<ContextWritten> contextWrittenSchema();

struct SectionContext {
    ContextWritten note;
    std::vector<model::ContextPoint> points;  // to create; none unless note.written
};
// What to write under [start, end), in beats, for a scene's `clips`: their points,
// repeating with a looping clip, less those that already hold. Nothing where the track
// already has points or two clips disagree. `written` are the points planned for the
// sections before this one.
Result<SectionContext> sectionContext(const model::Session& s, const std::vector<model::Id>& clips,
                                      double start, double end,
                                      const std::vector<model::ContextPoint>& written);

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <string>

#include "supple/diagctx/record.h"
#include "supple/json/json.h"

namespace supple::diagnostics::detail {

inline constexpr const char* kReportSchema = "supple.crash-report/1.0";

// The report of a run that ended badly, from the record it left. `record` came from a file
// that any plug-in in that run could have scribbled on, so nothing in it is trusted: counts
// and indices are checked, unknown names left out, text made printable.
json::Value reportFrom(const diagctx::RunRecord& record);

// What the record says of a bridge process's end: whether it is worth a report. A bridge that
// left no crash and that the host did not see die of one was shut down, or went with its host.
bool endedBadly(const diagctx::RunRecord& record);

// Which death of a bridge this is: the same text for the same plug-ins ending the same way. Of a
// record that could not be read (null), only the end counts.
std::string deathKey(const diagctx::RunRecord* record, const diagctx::RunEnd& end);

// The report of a run by a build before 0.8, which left a marker (`text`, JSON) and no record.
// Null when it is not one.
json::Value reportFromMarker(const std::string& text);

// Printable text: bytes that are not UTF-8 and control characters become '?'.
std::string cleanText(std::string_view text);

}  // namespace supple::diagnostics::detail

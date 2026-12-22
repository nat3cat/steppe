// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include "supple/engine/app.h"
#include "supple/model/versions.h"

namespace supple::engine {
// Unsaved projects that earlier runs left behind (ADR-0078): folders beside `own`, this run's
// scratch folder, whose lock no running app holds. Without an `own` there are none.

// Those with an autosave or another file, oldest first. An unreadable autosave is skipped with a
// warning.
std::vector<RecoverableSession> leftSessions(const std::filesystem::path& own,
                                             std::vector<RecordingWarning>* warnings);
// How many there are, without reading their autosaves.
std::int64_t leftSessionCount(const std::filesystem::path& own);
// The folder of the one named `session`: "recover.unknown_session" when it is not one.
Result<std::filesystem::path> leftSessionFolder(const std::filesystem::path& own,
                                                const std::string& session);
Status deleteLeftSession(const std::filesystem::path& own, const std::string& session);
// Removes those that hold nothing and were not touched for an hour.
void pruneEmptySessions(const std::filesystem::path& own);

// Whether `folder` holds anything but its lock file and what jobs had not
// finished (empty folders do not count), and the size of its files.
bool sessionContent(const std::filesystem::path& folder, std::int64_t* bytes = nullptr);
// A recovered session's media live in its folder (ADR-0078): on each branch
// whose media_dir does not resolve inside it (resolvedInside, as it is on
// disk now: "a/../media" that does is kept), one more version puts it back
// to the default. Only a file not written by this program names such a
// folder. If the default does not resolve inside either (a link out), the
// recordings there are not recovered: recover() asks the same test.
Status confineMedia(model::VersionStore& store, const std::filesystem::path& folder,
                    std::vector<RecordingWarning>& warnings);
}  // namespace supple::engine

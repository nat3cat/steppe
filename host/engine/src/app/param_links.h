// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What refers to a plug-in's parameter from outside the plug-in: envelopes, modulation routes, a
// rack's cables and learned controls. A plug-in that changed may no longer have what they name.
#pragma once
#include <map>
#include <vector>
#include "supple/model/session.h"
#include "supple/model/versions.h"
#include "supple/schema/schema.h"

namespace supple::engine {
class FxQueries;
class PluginLibrary;

// Says which of a session's references are not heard, or not found where people look for them.
void warnParamLinks(const model::Session& s, PluginLibrary& plugins, FxQueries& fx,
                    std::vector<schema::Warning>& warnings);

// Refuses ("branch.conflict") a merge after which something `source` changed would move another
// control than it did there: the branch it is replayed on may hold a revised plug-in under the same
// name. `parent`: the session `source` was an edit of, if any; `remap`: the ids the replay gave.
Status replayedLinksFit(const model::Version& source, const model::Session* parent,
                        const model::Session& replayed, const std::map<model::Id, model::Id>& remap,
                        FxQueries& fx);
}  // namespace supple::engine

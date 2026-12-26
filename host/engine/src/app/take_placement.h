// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "supple/engine/realtime.h"
#include "supple/engine/transport_control.h"
#include "supple/json/json.h"
#include "supple/model/session.h"

namespace supple::engine {
// Runs take.comp with `args` in the open transaction and adds the command's warnings.
using CompTake =
    std::function<Result<json::Value>(json::Value args, std::vector<RecordingWarning>& warnings)>;

struct Placement {
    TransportRange punch;  // as it was when the takes were recorded
    // A pass over an item is a take of it (ADR-0014); else every pass is laid as new items. With
    // `comp`, a pass over a part of the item is heard where it was recorded.
    bool stack = false;
    CompTake comp;
    // midi_overdub merges into every item under a pass, in a loop's repeats too, and what was
    // played beside them is an item. False for a step of an older history, which merged into the
    // item under the pass's start and left out the rest.
    bool overdubAll = true;
    // The session is only played and nobody sees it: midi_overdub gives its notes to the take that
    // plays instead of a copy of it, whose plug-ins would have to be started.
    bool playedOnly = false;
    // The project's media folder, which paths inside it are stored relative to; may be empty.
    std::filesystem::path media;
    // The hash the project has for a media path, or "". May be null.
    std::function<std::string(const std::string& mediaPath)> knownHash;
};
struct PlacedTakes {
    std::vector<RecordedInfo> infos;
    std::vector<std::pair<model::Id, RecordedTake>> unhashed;  // sources that still need a hash
};
// Puts recorded takes on their tracks: edits `txn`, whose session was `session`. A take whose track
// is gone or frozen is left out with a warning.
Result<PlacedTakes> placeTakes(model::EditTxn& txn, const model::Session& session,
                               const std::vector<RecordedTake>& takes, const Placement& how);
// The items `take` would be heard instead of where it lies over them, if placeTakes made takes of
// what it is recorded over.
std::vector<model::Id> itemsReplacedBy(const model::Session& session, const RecordedTake& take,
                                       const TransportRange& punch);
// What the recorder said about a take, naming its track and file.
std::vector<RecordingWarning> recordingWarnings(const RecordedTake& take);
// Whether a take's own positions lie on the timeline.
Status passBounds(const model::Session& session, const RecordedTake& take);
}  // namespace supple::engine

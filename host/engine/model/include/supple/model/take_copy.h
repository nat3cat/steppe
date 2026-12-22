// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Copying a take with what it owns: its FX, the envelopes on both, and the
// modulation routes into its FX (ADR-0096).
#pragma once

#include <map>
#include <string>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {

// Clones a take and its owned FX/envelopes/automation. `copy` may already
// have a new source/offset; `shift` clips its item-relative envelopes for a split.
// The modulation routes into its FX are copied onto the copies,
// after the envelopes, in the originals' id order, and noted on the
// transaction (EditTxn::copiedRoute) for settleCopiedRoutes.
Result<Id> copyTake(const Session& source, EditTxn& txn, Id original, Take copy, double shift = 0);
// Copies each route of `source` whose target is an FX among `fx`'s keys onto
// that FX's copy, its value: the same source, parameter,
// depth, enabled and lane, in the originals' id order, each noted on the
// transaction (EditTxn::copiedRoute) for settleCopiedRoutes. Keys that are
// not FX are skipped. copyTake's last step (take.add {from} copies through
// copyTake).
void copyRoutesInto(const Session& source, EditTxn& txn, const std::map<Id, Id>& fx);
// A route a copy could not keep: `reason` is source, cycle or
// limit; `message` names it, the copy's FX and the remedy.
struct RouteNotCopied {
    Id original, copy;
    RouteWarningReason reason = RouteWarningReason::Source;
    std::string message;
};
// Once a command has placed its copies: removes each copied route whose
// source the destination lacks, then each that closes a cycle, in creation
// order; with `trimToLimit` (a recording, which is never refused), the
// copied routes past kMaxModulations too, the last made first.
// `kept` collects the originals of the copies that stay.
std::vector<RouteNotCopied> settleCopiedRoutes(EditTxn& txn, bool trimToLimit,
                                               std::vector<Id>* kept = nullptr);
// A copied take gets its own copy of an unpooled MIDI source; audio and
// pooled MIDI stay shared.
void unpoolCopiedSource(Take& take, const Session& s, EditTxn& txn);

}  // namespace supple::model

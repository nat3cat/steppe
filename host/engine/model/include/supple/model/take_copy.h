// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Copying what moves an object along with it: envelopes and modulation routes (ADR-0096). And
// copying a take with what it owns: its FX, and the envelopes and routes of both.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {

// Clones a take and its owned FX/envelopes/automation. `copy` may already
// have a new source/offset, and start `shift` beats later over the same sound, as the right side of
// a split does: what is drawn on it stays there, also on what the copy leaves out.
// The modulation routes into its FX are copied onto the copies,
// after the envelopes, in the originals' id order, and noted on the
// transaction (EditTxn::copiedRoute) for settleCopiedRoutes. The copy has no
// warp peers yet (EditTxn::copiedPeer).
// `convert`, when given, rewrites the copy of each envelope; it is told what the original is of.
using EnvelopeConversion = std::function<void(const EnvTarget& original, Envelope& copy)>;
Result<Id> copyTake(const Session& source, EditTxn& txn, Id original, Take copy, double shift = 0,
                    const EnvelopeConversion& convert = {});
// Copies the envelopes of `source` on the objects that are keys of `copies`, each with its
// automation items, onto the object's copy, the value. For objects whose positions are the song's.
void copyEnvelopesInto(const Session& source, EditTxn& txn, const std::map<Id, Id>& copies);
// Copies each route of `source` into an object that is a key of `copies` onto the object's copy:
// the same source, parameter, depth, enabled and lane, in the originals' id order, each noted on
// the transaction (EditTxn::copiedRoute) for settleCopiedRoutes. copyTake's last step (take.add
// {from} copies through copyTake).
void copyRoutesInto(const Session& source, EditTxn& txn, const std::map<Id, Id>& copies);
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

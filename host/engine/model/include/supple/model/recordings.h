// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which files were recorded together (MediaSource::recording), as Steppe knows it from
// recording or importing them, or as somebody says it (audio.recording.*).
#pragma once

#include <set>

#include "supple/model/session.h"

namespace supple::model {

// The files that were recorded with `media`, itself among them.
std::set<Id> recordedWith(const Session& s, Id media);
// Whether these are all of one recording. A file that is not known to be of one isn't.
bool recordedTogether(const Session& s, const std::set<Id>& media);
// Makes one recording of these files and of all that were recorded with one of them. A single
// file of an unknown recording becomes one of its own.
void joinRecordings(EditTxn& txn, const std::set<Id>& media);
// Makes each of these files a recording of its own. Those they leave stay together.
void partRecordings(EditTxn& txn, const std::set<Id>& media);

}  // namespace supple::model

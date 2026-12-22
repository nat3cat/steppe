// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a take linked to a rack capture says now (music-racks.md#linked-captures, ADR-0156): the
// fingerprints of what the capture heard, the take's own output, and what plays or reads the take.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "music/music_publish.h"
#include "supple/engine/app.h"
#include "supple/model/take_owner.h"

namespace supple::engine::rack_capture {

// The link's fingerprints of `s` now (ADR-0156): the rack and its plug-ins and cables, their
// automation, the timing map and master playrate, and the MIDI and routes the rack hears in the
// window. `except` as for link().
model::RackCaptureFingerprint fingerprint(const rack::Catalog& catalog, const model::Session& s,
                                          const model::RackCapture& link,
                                          std::optional<model::Id> except, bool* sibling = nullptr);

// The take's output now, as a link's output_hash compares it: a midi take's notes hash, an
// audio take's media hash, or "" when the take holds neither.
std::string outputHashOf(const model::Session& s, const model::Take& take);

inline constexpr char kSiblingWarning[] =
    "Another linked copy plays into this rack during capture. Mute it before refreshing to exclude "
    "it.";

// A linked take and what it says now.
struct Reading {
    bool sibling = false;
    model::Id take;
    std::optional<model::Id> item, clip;
    const model::RackCapture* link = nullptr;
    bool unsupported = false, missing = false, edited = false, stale = false;
    std::string missingWhy;
    std::vector<std::string> changed;  // the fingerprints that differ
    model::RackCaptureFingerprint now;
    std::string stateHash;  // what a guarded refresh expects
};

Reading read(EngineApp& e, const model::Session& s, const model::TakeOwners& owners,
             model::Id take);

// A row of rack.capture.links.
json::Value describe(const model::Session& s, const Reading& r, music_code::PartHashes& parts);

}  // namespace supple::engine::rack_capture

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What rack.capture renders (rack.md §7.3) and what a linked take renders again (§7.4,
// ADR-0156): one render, shared by the capture command and the link's refresh, and the
// fingerprints that say whether a link still describes its rack.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "supple/engine/app.h"
#include "supple/engine/offline.h"

namespace supple::engine::rack_capture {

// The arguments of a MIDI capture: what rack.capture takes and a link keeps.
struct Spec {
    model::Id rack{model::Kind::Rack, 0};
    std::string pitch, gate;
    std::optional<std::string> velocity, notes;
    double fromBeat = 0, beats = 16;
    std::optional<double> quantize;
    // An item the render leaves silent: a refresh's own item, so the notes it holds now never
    // play into the rack that writes them (the capture that made them did not hear them).
    std::optional<model::Id> silence;
};

// The notes a render wrote, in beats from `fromBeat`, and what it warned about.
struct Notes {
    midi::Sequence sequence;
    std::int64_t voices = 0;
    std::vector<std::string> warnings;
};

using Render = std::function<Result<Notes>(const OfflineSettings&)>;

// Checks `spec` against `s` (the rack, its ports, the 600 second limit) and returns the
// render of a copy of `s` with the listener cabled in; `settings` gets its window. With
// `snapshot`, plug-ins resolve from a catalogue read now, so the render may run on a job
// worker. Errors carry rack.capture's argument paths (/pitch, /gate, /velocity, /beats).
Result<Render> prepare(EngineApp& e, const model::Session& s, const Spec& spec, bool snapshot,
                       OfflineSettings& settings);

// The link a capture of `spec` that wrote `sequence` keeps, fingerprinted against `s`, the
// state it rendered. `except`: the item whose notes these are, never one of its own inputs.
model::RackCapture link(const rack::Catalog& catalog, const model::Session& s, const Spec& spec,
                        const midi::Sequence& sequence, std::optional<model::Id> except);

// The link's fingerprints of `s` now (ADR-0156): the rack and its plug-ins and cables, their
// automation, the timing map and master playrate, and the MIDI and routes the rack hears in the
// window. `except` as for link().
model::RackCaptureFingerprint fingerprint(const rack::Catalog& catalog, const model::Session& s,
                                          const model::RackCapture& link,
                                          std::optional<model::Id> except);

// The Spec a midi link renders.
Spec specOf(const model::RackCapture& link);

}  // namespace supple::engine::rack_capture

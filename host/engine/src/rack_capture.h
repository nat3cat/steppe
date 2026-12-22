// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What rack.capture renders (rack.md §7.3, rack-capture.md) and what a linked take renders
// again (§7.4, ADR-0156): one render per kind, shared by the capture command and the link's
// refresh, and the fingerprints that say whether a link still describes its rack.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "new_media.h"
#include "supple/engine/app.h"
#include "supple/engine/offline.h"
#include "supple/rack/module_type.h"

namespace supple::engine::rack_capture {

// A port signal's name: audio, pitch, gate, cv, unipolar or phase.
const char* signalName(script::detail::PortModel::Signal signal);

// `text` as an output of a module in `rack`: the end and its port.
Result<std::pair<model::CableEnd, const script::detail::PortModel*>> outputEnd(
    EngineApp& e, const model::Session& s, model::Id rack, const std::string& text,
    const std::string& path, const char* code);

// Items on the tracks the rack's Notes modules play, holding `notes`
// (notation) from `fromBeat`: what rack.probe and rack.capture play.
Status addNotes(model::EditTxn& t, const model::Session& s, model::Id rack,
                const std::string& notes, double fromBeat);

// What a render wrote: notes in beats from the capture's start (kind midi), or a port's samples
// as a file (kind audio).
struct Rendered {
    midi::Sequence sequence;
    std::int64_t voices = 0;

    std::optional<NewMedia> samples;  // set for audio only
    std::string signal;               // the port's kind, as signalName
    double peak = 0;

    std::vector<std::string> warnings;
};

using Render = std::function<Result<Rendered>(const OfflineSettings&)>;

// Checks `what` (its kind, rack, ports, window, grid and notes; the hash and fingerprints are
// not read) against `s` and returns the render of a copy of `s` with a listener cabled in;
// `settings` gets its window. `silence`: an item the render leaves silent, a refresh's own, so
// the notes it holds now never play into the rack that writes them. With `snapshot`, plug-ins
// resolve from a catalogue read now, so the render may run on a job worker. Errors carry
// rack.capture's argument paths (/pitch, /gate, /velocity, /port, /beats).
Result<Render> prepare(EngineApp& e, const model::Session& s, const model::RackCapture& what,
                       std::optional<model::Id> silence, bool snapshot, OfflineSettings& settings);

// `what` as the link a take keeps: with the hash of what was written and the fingerprints of
// `s`, the state it was rendered from. `except`: the item the take is in, never one of its own
// inputs.
model::RackCapture linked(const rack::Catalog& catalog, const model::Session& s,
                          model::RackCapture what, std::string outputHash,
                          std::optional<model::Id> except);

}  // namespace supple::engine::rack_capture

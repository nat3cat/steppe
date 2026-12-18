// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What rack.capture renders (rack.md §7.3, rack-capture.md) and what a linked take renders
// again (§7.4, ADR-0156): one render per kind, shared by the capture command and the link's
// refresh, and the fingerprints that say whether a link still describes its rack.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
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
                                          std::optional<model::Id> except, bool* sibling = nullptr);

// The Spec a midi link renders.
Spec specOf(const model::RackCapture& link);

// --- audio and CV (rack-capture.md; kind "audio", ports {audio}) ---------------------------

// The arguments of a port capture: what rack.capture {port} takes and an audio link keeps.
struct SignalSpec {
    model::Id rack{model::Kind::Rack, 0};
    std::string port;
    std::optional<std::string> notes;
    double fromBeat = 0, beats = 16;
    std::optional<model::Id> silence;  // as Spec::silence
};

// A capture's file until it is attached: a dropped capture (cancelled, stale, failed, or
// rolled back with the batch or script it joined) removes what it wrote, a committed one keeps
// it for undo and redo.
struct SignalFile {
    std::filesystem::path pending, published;
    bool kept = false;
    SignalFile() = default;
    SignalFile(const SignalFile&) = delete;
    SignalFile& operator=(const SignalFile&) = delete;
    ~SignalFile() {
        if (!kept) drop();
    }
    void drop();
};

// The samples a port render wrote: the file (pending until published) and its media source.
struct Signal {
    model::MediaSource media;
    std::string signal;  // the port's kind: audio, pitch, gate, cv, unipolar or phase
    double peak = 0;
    std::vector<std::string> warnings;
    std::shared_ptr<SignalFile> file;
};

using SignalRender = std::function<Result<Signal>(const OfflineSettings&)>;

// Checks `spec` against `s` (the rack, the port, the frame limit) and returns the render of a
// copy of `s` that writes the port's samples to a pending WAV in the media folder; `settings`
// gets its window. `snapshot` as for prepare(). Errors carry rack.capture's paths (/port, /beats).
Result<SignalRender> prepareSignal(EngineApp& e, const model::Session& s, const SignalSpec& spec,
                                   bool snapshot, OfflineSettings& settings);

// On the main thread: moves a rendered file from pending into `mediaDir`.
Status publishSignal(Signal& signal, const std::filesystem::path& mediaDir);

// After the commit that attached `file`: keep it for undo and redo, unless the batch or
// script the commit joined rolls back.
void keepSignal(EngineApp& e, const std::shared_ptr<SignalFile>& file);

// rack.capture.signal.commit's and refresh's check that `media` is the file a capture wrote, at
// the project's rate: rack.capture_media or rack.capture_stale at `path`.
Status checkSignalMedia(EngineApp& e, const model::Session& s, const model::MediaSource& media,
                        const std::string& path);

// The audio link a capture of `spec` that wrote `mediaHash` keeps, as link() does.
model::RackCapture signalLink(const rack::Catalog& catalog, const model::Session& s,
                              const SignalSpec& spec, const std::string& mediaHash,
                              std::optional<model::Id> except);

// The SignalSpec an audio link renders.
SignalSpec signalSpecOf(const model::RackCapture& link);

// The take's output now, as a link's output_hash compares it: a midi take's notes hash, an
// audio take's media hash, or "" when the take holds neither.
std::string outputHashOf(const model::Session& s, const model::Take& take);

}  // namespace supple::engine::rack_capture

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files a command brings into the project as sources (item.add, clip.add).
#pragma once

#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine {
class EngineApp;

// An audio file as a media source: the source that already holds the same
// bytes, else a new one (copied into the media folder when the app copies
// imports). `seconds` is the file's length. Errors carry no path; the
// caller adds its field's.
struct AudioImport {
    model::Id source;
    double seconds = 0;
};
Result<AudioImport> importAudioFile(EngineApp& app, model::EditTxn& t, const model::Session& s,
                                    const std::string& path);

// A Standard MIDI File as a MIDI source, its notes in beats; `beats` is the
// file's length (its own end, else its last event's). `atBeat` is where the
// tempo comparison for the warnings is made.
struct MidiFileImport {
    model::MidiSource source;
    double beats = 0;
    std::vector<std::string> warnings;
};
Result<MidiFileImport> readMidiFile(EngineApp& app, const model::Session& s,
                                    const std::string& path, double atBeat);

}  // namespace supple::engine

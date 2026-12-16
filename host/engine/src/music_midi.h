// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/model/session.h>

namespace supple::engine::music_code {
// The hash describes only what plays. Pooling and an optional unedited
// comparison sequence are local to the project.
std::string midiHash(const model::MidiSource& midi);
std::string midiHash(const midi::Sequence& sequence);
const midi::Sequence* originalMidi(const model::MidiSource& source,
                                   const model::MusicRecipe& recipe,
                                   const std::string& currentHash);
// Call before replacing an existing MIDI source in the same tick coordinates.
// For a pool, even an edit through a detached clip can change a generated take.
void preserveMidi(const model::Session& session, const model::Take& owner,
                  const model::MidiSource& before, model::MidiSource& after);
}  // namespace supple::engine::music_code

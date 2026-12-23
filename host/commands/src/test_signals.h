// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What dsp.test and dsp.preview play through a plug-in: generated audio, a file, or notes.
#pragma once

#include <string>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/sandbox/render.h"
#include "supple/schema/schema.h"

namespace supple::dsp_commands::test {

enum class Signal { Sine, Sweep, Impulse, Noise, Silence, Notes, Note, File };
inline constexpr Signal kEffectSignals[] = {Signal::Sine, Signal::Sweep, Signal::Impulse,
                                            Signal::Noise, Signal::Silence};
inline constexpr Signal kInstrumentSignals[] = {Signal::Notes, Signal::Note, Signal::Silence};
inline bool forInstruments(Signal s) { return s == Signal::Notes || s == Signal::Note; }

const char* signalName(Signal s);
schema::Schema<Signal> signalSchema();
// Whether a plug-in can play it: an effect takes audio, an instrument notes, and a file has to be
// given. `path` names the argument that chose it.
Status checkPlayable(Signal s, bool instrument, const std::string& plugin, bool fileGiven,
                     const std::string& path);

// The longest file a file signal plays, and the longest file it reads: a
// longer one would be decoded whole only to be cut.
inline constexpr double kFileSeconds = 60.0;
inline constexpr double kFileReadSeconds = 600.0;

// Stereo, the same on both channels, at the session's rate.
audio::AudioData stimulus(Signal s, double rate, double seconds, double levelDb, double hz);

// What a file signal plays: the file at the render's rate, stereo (a mono
// file on both sides, of more channels the first two), its first 60 s.
Result<audio::AudioData> fileSignal(const std::string& path, double rate,
                                    std::vector<std::string>& log,
                                    const std::string& field = "audio_file");

// An instrument's stimulus: its notes (key, on, at a fraction of `seconds`),
// at velocity 0.8. notes: a note, then a chord, released 0.2 s before the
// end; note: A4 (key 69), released likewise; silence: none.
std::vector<sandbox::TimedEvent> noteEvents(Signal s, double rate, double seconds);
// When the last note is released, as a fraction of `seconds`.
inline constexpr double kReleaseAt = 0.8;

}  // namespace supple::dsp_commands::test

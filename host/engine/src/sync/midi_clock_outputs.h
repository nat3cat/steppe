// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <string>
#include <vector>
#include "supple/engine/midi_ports.h"
#include "supple/engine/realtime.h"
#include "supple/json/json.h"

namespace supple::engine {
// MIDI clock and MTC output (ADR-0070), from the MIDI output records that hardware routing uses
// too (ADR-0068). Model thread.

// Fills `config.outputs` for the engine's MIDI outputs. The warnings of each output, by its index.
std::vector<std::vector<std::string>> resolveClockOutputs(SyncConfig& config, const Engine& engine,
                                                          const MidiPortPreferences& outputs);
// The same warnings for the configuration `engine` runs, for addClockReport().
std::vector<std::vector<std::string>> clockWarnings(const Engine& engine,
                                                    const MidiPortPreferences& outputs);
// What an output is set to send and what it sends now, into its midi.outputs.get record. `index`:
// the output's place on the device, or -1; `engine` may be null.
void addClockReport(json::Value& port, int index, const MidiPortSettings& settings,
                    const Engine* engine, const std::vector<std::vector<std::string>>& warnings);
}  // namespace supple::engine

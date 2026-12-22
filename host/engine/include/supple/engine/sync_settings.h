// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"
#include "supple/engine/sync.h"
#include "supple/json/json.h"

namespace supple::engine {
// External sync (ADR-0070): how this machine is wired, not project state.
// The GUI saves it with its preferences; sync.set changes it.
struct SyncSettings {
    std::string source = "off";   // off | midi_clock | mtc | ltc
    std::string midiInput;        // midi_clock, mtc: a MIDI input port's name
    int ltcInput = 1;             // ltc: the device input channel (1-based)
    bool followTempo = true;      // midi_clock: chase its tempo; off: Start/Stop/Song Position only
    double offsetMs = 0.0;        // positive: Steppe plays that much behind the master
    std::string onLoss = "stop";  // stop | freewheel
    int freewheelFrames = 25;     // freewheel: timecode frames before stopping (1..300)
    bool ltcOutput = false;       // write LTC of the transport to a device output
    int ltcOutputChannel = 3;     // its device output channel (1-based)
    double ltcLevelDb = -18.0;    // peak level of the LTC, dBFS (-60..0)
    bool operator==(const SyncSettings&) const = default;
};
// The source a setting names, or none for a name that is not one.
std::optional<SyncSource> syncSourceNamed(std::string_view name);
// Validates every member (code sync.settings, path /<field>, with a hint).
Status validateSyncSettings(const SyncSettings& settings);
// JSON as sync.get returns it and preferences.json saves it. Absent members
// keep `base`'s values.
Result<SyncSettings> parseSyncSettings(const json::Value& value, SyncSettings base = {});
json::Value syncSettingsJson(const SyncSettings& settings);
// Their JSON Schema, every member optional.
json::Value syncSettingsSchema();

// What sync is doing (engine.status, sync.get).
struct SyncReport {
    std::string source = "off";
    std::string input;  // the MIDI port or input channel it listens to ("" when none)
    bool present = false, running = false, locked = false;
    std::string state = "idle";  // the chase: idle | acquiring | relocating | chasing | locked
    double bpm = 0.0;            // midi_clock: the master's tempo
    std::string timecode;        // mtc, ltc: the latest timecode ("" before one)
    std::string rate;            // mtc, ltc: the frame rate heard
    double chaseRate = 1.0;      // the live playrate the chase applies (times the saved rate)
    double errorMs = 0.0;        // master minus heard position
    double locateMs = 50.0;      // a locate's measured time, which starts and relocates lead by
    bool ltcOutput = false;      // LTC is being written to its output
    std::vector<std::string> warnings;
};
}  // namespace supple::engine

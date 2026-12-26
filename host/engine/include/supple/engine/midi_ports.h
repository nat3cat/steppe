// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"
#include "supple/json/value.h"
namespace supple::model {
struct Session;
}
namespace supple::engine {
// Machine preferences, keyed by the backend's immutable port name. The JSON
// record is retained, so members a later version adds survive edits. One
// record per port carries everything it does: routing (ADR-0068) owns
// enabled, offset_ms and reset_on_stop (offset_ms also moves clock and MTC);
// clock output (ADR-0070) adds clock, transport, spp, mtc and
// clock_while_stopped, all outputs only.
struct MidiPortSettings {
    bool enabled = true;
    double offsetMs = 0;
    bool resetOnStop = true;
    bool clock = false;              // MIDI clock (F8), 24 per quarter note
    bool transport = false;          // Start, Continue, Stop
    bool spp = false;                // Song Position Pointer before Continue and on locates
    bool mtc = false;                // MIDI time code at the project's timecode
    bool clockWhileStopped = false;  // keep clocking at the tempo while stopped
    bool operator==(const MidiPortSettings&) const = default;
};
// Whether a record is at every default (and has no other member): it can go.
bool midiPortRecordIdle(const json::Value& record);
using MidiPortPreferences = std::map<std::string, json::Value, std::less<>>;
// What sets a port up: its own record or, for one of several that share a name, the
// record of that name. Null: neither. A port alone with its name goes by the only record
// there is of a numbered one, but for whether it's on: the port switched off may be the
// one that is gone.
const json::Value* midiPortRecord(const MidiPortPreferences&, std::string_view name);
MidiPortSettings midiPortSettings(const MidiPortPreferences&, std::string_view name);
// Makes the names of ports different: those that share one get a number each,
// "Keys (1)" and "Keys (2)", in the order of their keys. A key is what the system
// knows the device by, so that a device has its number at every start. For a driver
// whose names repeat.
void numberMidiPorts(std::vector<std::string>& names, const std::vector<std::string>& keys);
// "Keys" for "Keys (2)", and any other name as it is.
std::string_view midiPortFamily(std::string_view name);
// What the routes of a project call the devices they listen to or, with `output`, send to.
std::vector<std::string> midiPortNames(const model::Session&, bool output);
// The `ports` that `name` means, as bits. An input is named by a part of its name (""
// and "*": every one), an output by the whole, and a name that several share means each
// of them. A numbered name that no port has means the port that is alone with that name
// and so has no number, unless one of `names`, the project's, is nearer to it: the plain
// name or a lower number. Two tracks set to two devices don't both play what is one.
std::uint64_t midiInputPorts(const std::vector<std::string>& ports, std::string_view name,
                             const std::vector<std::string>& names);
std::uint64_t midiOutputPorts(const std::vector<std::string>& ports, std::string_view name,
                              const std::vector<std::string>& names);
Result<MidiPortPreferences> parseMidiPortPreferences(const json::Value&, bool output);
struct MidiPortPreferenceWarning {
    std::string port;  // empty: invalid whole input/output section
    Error error;
    json::Value raw;       // retained unchanged on writes until explicitly corrected; may be null
    bool section = false;  // raw is an invalid whole section, not one record
};
// The records as saved in <config>/<slug>/midi_ports.json (supple.midi_ports/1.0):
// {"midi_inputs": {"<port>": record}, "midi_outputs": {...}}. EngineApp is
// their only writer.
struct MidiPortRecords {
    MidiPortPreferences inputs, outputs;
    std::array<std::vector<MidiPortPreferenceWarning>, 2> warnings;  // of inputs, of outputs
};
std::filesystem::path defaultMidiPortsFile(std::string_view slug);
// Startup only: retain valid records and report each skipped one. Command
// edits use the strict parser above and still refuse malformed settings.
// While there is no such file, the records earlier versions kept in the
// preferences.json beside it are read, and saved here.
MidiPortRecords loadMidiPorts(const std::filesystem::path& file);
Status saveMidiPorts(const std::filesystem::path& file, const MidiPortRecords& records);
json::Value midiPortPreferencesJson(const MidiPortPreferences&);
}  // namespace supple::engine

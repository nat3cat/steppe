// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio device's settings: what the engine starts with, saved as "audio"
// in preferences.json, and the arguments engine.start takes for them
// (ADR-0050).
#pragma once

#include <span>
#include <string>

#include "supple/engine/portaudio.h"
#include "supple/json/value.h"

namespace supple::gui {

struct AudioDeviceSettings {
    std::string backend;       // jack | portaudio | dummy; empty: the platform's default
    std::string hostApi;       // portaudio: exact name; empty: PortAudio's default
    std::string outputDevice;  // portaudio: exact name; empty: the host API's default
    std::string inputDevice;   // portaudio: exact name; empty: the host API's default
    bool record = true;        // portaudio: open the input device (off: playback only)
    double rate = 0;           // Hz; 0: the device's (or the graph's) own rate
    unsigned block = 256;      // frames, 16..4096
    bool forceGraph = false;   // JACK on PipeWire: force rate and block while running
    bool operator==(const AudioDeviceSettings&) const = default;
};

// The backend an interactive app starts with by default: JACK on Linux, the
// native device (PortAudio) on macOS and Windows.
std::string defaultAudioBackend();
std::string effectiveBackend(const AudioDeviceSettings& settings);

// The "audio" object of preferences.json. Errors are preferences.audio at
// /audio/<field>, with a hint.
Result<AudioDeviceSettings> parseAudioDevice(const json::Value& value);
json::Value audioDeviceJson(const AudioDeviceSettings& settings);

// engine.start's arguments for `settings`. For portaudio, `devices` (from
// engine.devices) gives the input's channel count and the automatic rate (the
// output device's own); an empty host API is WASAPI where it is listed, else
// the first listed (PortAudio's default).
json::Value engineStartArgs(const AudioDeviceSettings& settings,
                            std::span<const engine::AudioDevice> devices);

Status validateAudioDevice(const AudioDeviceSettings& settings);

// The host API the settings mean: an unset one is WASAPI where it lists
// devices (shared mode plays beside other apps; PortAudio lists ASIO first,
// which holds the driver), else the first listed, PortAudio's default.
std::string audioHost(const AudioDeviceSettings& settings,
                      std::span<const engine::AudioDevice> devices);
// ASIO opens one device for input and output.
inline bool isAsio(const std::string& host) { return host == "ASIO"; }

}  // namespace supple::gui

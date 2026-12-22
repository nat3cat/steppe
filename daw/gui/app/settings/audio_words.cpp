// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "settings/audio_words.h"

#include <cctype>
#include <cstdio>

namespace supple::gui {
namespace {

// A message as a sentence: a capital first letter and a full stop.
std::string sentence(std::string text) {
    if (text.empty()) return text;
    text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    const char last = text.back();
    if (last != '.' && last != '!' && last != '?') text += '.';
    return text;
}

}  // namespace

std::string rateText(double rate) {
    char text[32];
    std::snprintf(text, sizeof text, "%.0f Hz", rate);
    return text;
}

std::string rateKept(double rate) {
    char text[40];
    std::snprintf(text, sizeof text, "%.0f%sHz", rate, kNoBreak);
    return text;
}

std::pair<std::string, std::string> audioRowMarks(const Error& e, bool asio) {
    if (e.code == "backend.device.not_found") {
        if (e.path == "/output_device" || asio) return {" (not found)", ""};
        if (e.path == "/input_device") return {"", " (not found)"};
    }
    if (e.code == "backend.device.no_inputs") return {"", " (no inputs)"};
    return {};
}

AudioErrorWords audioErrorWords(const Error& e, const AudioDeviceSettings& s,
                                const AudioErrorPlace& at) {
    auto row = [](std::string cause, std::string step = {}) {
        return AudioErrorWords{std::move(cause), std::move(step), true};
    };
    const AudioErrorWords unknown{sentence(e.message), {}, false};
    const std::string& c = e.code;
    if (at.backend == "jack") {
        if (c == "backend.unavailable")
            return row("The JACK library is missing or incomplete.",
                       "Install PipeWire's JACK support (pipewire-jack) or JACK, then Restart "
                       "audio.");
        if (c == "backend.driver")
            return row("The JACK server did not answer.",
                       "Start PipeWire with its JACK support (pipewire-jack), or a JACK server, "
                       "then Restart audio.");
        // The client connected, then a port or its activation was refused:
        // the engine's message says which.
        if (c == "backend.open")
            return row(sentence(e.message),
                       "Restart audio; if it fails again, restart PipeWire or the JACK server.");
        return unknown;
    }
    if (at.backend != "portaudio") return unknown;
    // The device asked for, by the path: an ASIO driver is one device.
    const bool input = !at.asio() && (e.path == "/input_device" || e.path == "/inputs");
    const std::string name = input ? s.inputDevice : s.outputDevice;
    auto device = [&](const char* rest) {
        if (at.asio())
            return name.empty() ? std::string("No ASIO device") + rest
                                : "The device \"" + name + "\"" + rest;
        if (name.empty())
            return std::string(input ? "The default input device" : "The default output device") +
                   rest;
        return std::string(input ? "The input device \"" : "The output device \"") + name + "\"" +
               rest;
    };
    if (c == "backend.device.not_found")
        return row(
            at.asio() && name.empty() ? "No ASIO device was found." : device(" was not found."),
            "Choose another device, or Refresh once it is connected.");
    if (c == "backend.device.no_inputs")
        return row(at.asio() ? "The device \"" + name + "\" has no inputs."
                             : "The input device \"" + s.inputDevice + "\" has no inputs.",
                   "Choose another input device, or None (playback only).");
    if (c == "backend.device.ambiguous")
        return row("More than one device is named \"" + name + "\".",
                   "Rename one in the system's sound settings, or choose another device.");
    if (c == "backend.device.channels")
        return e.path == "/inputs" ? row("The input device has too few channels.",
                                         "Choose another input device, or None (playback only).")
                                   : row("The output device has too few channels.",
                                         "Choose another output device.");
    if (c == "backend.host_api.not_found")
        return row("The audio system \"" + s.hostApi + "\" was not found.",
                   at.otherHost ? "Choose another audio system." : "");
    if (c == "backend.rate") {
        // On ASIO an interface that is not there reads as a refused rate.
        const std::string cause = s.rate > 0
                                      ? "The device does not run at " + rateKept(s.rate) + "."
                                      : std::string("The device refused the sample rate.");
        if (at.asio())
            return row(cause, s.rate > 0 ? "Choose another sample rate, or check that the "
                                           "interface is connected."
                                         : "Check that the interface is connected.");
        return row(cause,
                   s.rate > 0 ? "Choose another sample rate, or the device's own rate." : "");
    }
    if (c == "backend.driver" && at.asio())
        return row("The ASIO driver did not start.",
                   "If another app is using it, close that app; check that the interface is "
                   "connected; then Restart audio.");
    if (c == "backend.device.invalid")
        return at.wasapi()
                   ? row("The device could not be opened.",
                         "Another app may be using it in exclusive mode, or it was disconnected: "
                         "close that app or reconnect it, then Restart audio.")
                   : row("The device could not be opened.",
                         "It may have been disconnected: reconnect it or choose another device, "
                         "then Restart audio.");
    // WASAPI never reports a busy device (an exclusive holder is
    // backend.device.invalid), so it has no row.
    if (c == "backend.busy" && at.coreAudio())
        return row("The device is in use.",
                   "Another app has taken it over: close that app, then Restart audio.");
    if (c == "backend.busy" && at.asio())
        return row("The ASIO driver is already open in this app.", "Restart audio.");
    return unknown;
}

}  // namespace supple::gui

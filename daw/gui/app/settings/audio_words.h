// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the Audio device dialog says of an engine error, in place of the
// engine's message for command callers
// (docs/specs/gui-dialogs.md#audio-device).
#pragma once

#include <string>
#include <utility>

#include "settings/audio_settings.h"
#include "supple/base/result.h"

namespace supple::gui {

// A no-break space (U+00A0): the status lines break only at plain spaces,
// so a number keeps its unit ("48000 Hz").
constexpr const char* kNoBreak = "\xC2\xA0";

std::string rateText(double rate);  // "48000 Hz"
std::string rateKept(double rate);  // the same, kept on one line

// Where an engine error happened, for its words: the backend and audio
// system it came from, and whether the Audio system menu lists another one
// with devices (Dummy does not count).
struct AudioErrorPlace {
    std::string backend, host;
    bool otherHost = false;
    bool asio() const { return backend == "portaudio" && isAsio(host); }
    bool wasapi() const {
        return backend == "portaudio" && host.find("WASAPI") != std::string::npos;
    }
    bool coreAudio() const { return backend == "portaudio" && host == "Core Audio"; }
};

// An error in the dialog's own words: what went wrong, and what to do next
// where that alone gives no step. One row per cause (the engine's error
// code: engine.md) and audio system; the path only says which device. No
// message text is compared: an error with no row is its message as a sentence,
// with no step. Never a command name or the engine's hint, which is written for
// command callers.
struct AudioErrorWords {
    std::string cause, step;
    bool known = false;  // a row of the table
};
AudioErrorWords audioErrorWords(const Error& e, const AudioDeviceSettings& settings,
                                const AudioErrorPlace& at);

// What the rows say after a failed start, by the error's code and path:
// the output and input rows' suffixes ("(not found)", "(no inputs)"). An
// ASIO driver is one device for input and output: a missing one marks the
// output row, the input row reading "Same device as output".
std::pair<std::string, std::string> audioRowMarks(const Error& e, bool asio);

}  // namespace supple::gui

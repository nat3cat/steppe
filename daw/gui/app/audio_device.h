// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio device (Edit > Audio device…, and a row of Preferences): the
// backend, devices, sample rate and buffer size the engine starts with,
// saved as "audio" in preferences.json (supple.preferences/1.5). A change
// restarts a running engine at once. On Linux the rate and buffer are
// requests to PipeWire through JACK, or forced on the graph while the engine
// runs; on macOS and Windows they open the native device (ADR-0050).
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "audio_settings.h"
#include "audio_words.h"
#include "supple/ui/root.h"
#include "ui_commands.h"

namespace supple::gui {

class AudioDeviceDialog {
  public:
    using Enumerate = std::function<Result<std::vector<engine::AudioDevice>>()>;
    using Save = std::function<Status(const AudioDeviceSettings&)>;
    // `save` persists a change (empty: not saved, as in tests and offscreen
    // runs).
    AudioDeviceDialog(ui::Root& root, UiCommands& commands, AudioDeviceSettings settings,
                      Save save);
    // Starts the engine from the settings. With `fallback` (app start), a
    // refused choice of devices or rate retries the defaults; the saved
    // choice is kept for when the device returns. A refusal is said in the
    // dialog (lastError) and the status line as sentences, without command
    // hints ("The output device "X" was not found. Audio is running on the
    // default device at 48000 Hz. The choice is kept for when it returns.":
    // the rate, the engine's, only when it differs from the one chosen), and
    // the missing device's row reads "X (not found)". So is one of what
    // follows here.
    Status start(bool fallback = false);
    // Saved, then a running engine (or one whose start failed) restarts with
    // it. A failed save changes nothing.
    Status apply(AudioDeviceSettings next);
    // Stop if running, then start with the fallback the last start had (the
    // app starts with one).
    Status restart();
    void stop();
    void open();  // lists the devices present now
    // Refresh: lists the devices again. PortAudio sees a device plugged in
    // since only when nothing holds it, so a running engine stops for the
    // listing and starts again the way it last started (with the defaults
    // as a fallback when that start had them; audio stops for a moment).
    // Refused while
    // recording (audio.recording), which it would put at risk, and while a
    // launcher capture is armed or runs (audio.capture), which an engine
    // stop would cut short; a kept take does not hold it (the stop keeps it).
    // A failed start leaves the engine stopped, the fresh list shown.
    Status rescan();
    bool recording() const;
    // Why Refresh is off now ("" when it is not): recording or a capture.
    std::string refreshBlocked() const;
    bool isOpen() const;
    // The app's frame pass: an open dialog follows the engine. MIDI devices
    // plugged in or taken out while audio runs are not used until it starts
    // again: said once in the status line, and by the dialog.
    void tick();
    const AudioDeviceSettings& settings() const { return settings_; }
    // One line for Preferences: the backend and device, rate and buffer.
    std::string summary() const;
    const std::string& lastError() const { return lastError_; }
    Enumerate enumerate;  // default: engine.devices with backend portaudio
    // engine.start/engine.stop; tests replace them to avoid real devices.
    std::function<Result<json::Value>(const json::Value& args)> startEngine;
    std::function<void()> stopEngine;
    // A launcher capture armed or running, which an engine stop would cut
    // short. Default: the engine's capture; the app adds the Capture
    // toggle's own (CaptureControl::lit). A kept take survives a stop.
    std::function<bool()> captureHeld;

  private:
    // A row of a menu: what choosing it applies; nothing for one that says why
    // there is no choice.
    struct Choice {
        std::string label;
        bool chosen = false;
        std::optional<AudioDeviceSettings> settings;
    };
    using Choices = std::vector<Choice>;
    Choices systems();
    Choices outputs();
    Choices inputs();
    Choices rates(const std::string& automatic);
    Choices blocks(double rate);
    Choices graph();
    void addRow(ui::Node& form, const std::string& id, const std::string& label,
                const std::string& shown, std::function<Choices()> choices);
    void build();
    void refresh();  // an open dialog's live parts
    bool midiDevicesChanged() const;
    std::string statusText() const;
    void listDevices();
    std::string host() const;
    AudioErrorWords words(const Error& e) const;
    Status refused(const Error& e, std::string said);  // returns e

    ui::Root& root_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    AudioDeviceSettings settings_;
    AudioDeviceSettings running_;  // what the engine last started with (a fallback differs)
    Save save_;
    std::vector<engine::AudioDevice> devices_;  // as last listed
    std::string enumerateError_, lastError_;
    bool wanted_ = false;               // a start was asked for: changes restart the engine
    bool startedWithFallback_ = false;  // the last start(): Refresh starts the same way
    bool saidMidiChanged_ = false;      // on this run of the engine
    // The output and input rows' suffixes after a failed start ("(not
    // found)", "(no inputs)"), from the error's code and path.
    std::pair<std::string, std::string> marks_;
};

}  // namespace supple::gui

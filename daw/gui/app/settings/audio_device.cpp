// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "settings/audio_device.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "settings/audio_words.h"
#include "supple/json/get.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

constexpr unsigned kBlocks[] = {32, 64, 128, 256, 512, 1024, 2048};
constexpr double kRates[] = {44100, 48000, 88200, 96000, 176400, 192000};
constexpr const char* kShared = "Request (shared with apps)";

std::string frames(unsigned block, double rate) {
    char text[48];
    std::snprintf(text, sizeof text, "%u frames (%.1f ms)", block, 1000.0 * block / rate);
    return text;
}

// " (8 in)": a device's channels; where it has more than the engine opens, how many it uses.
std::string channelNote(std::uint32_t has, int most, const char* direction) {
    const std::string note = " (" + std::to_string(has) + " " + direction;
    return note + (has > std::uint32_t(most) ? ", 1-" + std::to_string(most) + " used)" : ")");
}

ui::Label& note(ui::Node& form, const std::string& id, const std::string& text) {
    auto& label = form.emplace<ui::Label>(id, text, ui::Font::Ui, "small", "ink-quiet");
    label.layout.width = ui::SizeRule::fraction();
    label.layout.height = ui::SizeRule::fixed(18);
    return label;
}

}  // namespace

AudioDeviceDialog::AudioDeviceDialog(ui::Root& root, UiCommands& commands,
                                     AudioDeviceSettings settings, Save save)
    : root_(root),
      commands_(commands),
      app_(commands.app()),
      settings_(std::move(settings)),
      save_(std::move(save)) {
    enumerate = [this]() -> Result<std::vector<engine::AudioDevice>> {
        const auto listed =
            commands_.tryRun("engine.devices", json::Value::object({{"backend", "portaudio"}}));
        if (!listed) return listed.error();
        std::vector<engine::AudioDevice> out;
        for (const auto& d : json::items(*listed, "devices"))
            out.push_back({.hostApi = json::text(d, "host_api"),
                           .name = json::text(d, "name"),
                           .inputs = static_cast<std::uint32_t>(json::integer(d, "inputs")),
                           .outputs = static_cast<std::uint32_t>(json::integer(d, "outputs")),
                           .defaultRate = json::number(d, "default_rate"),
                           .defaultInput = json::flag(d, "default_input"),
                           .defaultOutput = json::flag(d, "default_output")});
        return out;
    };
    startEngine = [this](const json::Value& args) {
        return commands_.tryRun("engine.start", args);
    };
    stopEngine = [this] { (void)commands_.tryRun("engine.stop"); };
    captureHeld = [this] { return app_.launchCapturing(); };
}

void AudioDeviceDialog::listDevices() {
    auto listed = enumerate();
    devices_ = listed ? std::move(*listed) : std::vector<engine::AudioDevice>{};
    enumerateError_ = listed ? std::string() : words(listed.error()).cause;
}

std::string AudioDeviceDialog::host() const { return audioHost(settings_, devices_); }

AudioErrorWords AudioDeviceDialog::words(const Error& e) const {
    AudioErrorPlace at{.backend = effectiveBackend(settings_), .host = host()};
    at.otherHost =
        std::ranges::any_of(devices_, [&](const auto& d) { return d.hostApi != at.host; });
    return audioErrorWords(e, settings_, at);
}

// The status line says it in the dialog's words. The engine's own message, and
// its hint for command callers, are in the log.
Status AudioDeviceDialog::refused(const Error& e, std::string said) {
    const Notices& notices = commands_.notices();
    if (notices.onLog) notices.onLog("Audio device: " + e.toString());
    if (notices.onError) notices.onError("Audio device: " + said);
    lastError_ = std::move(said);
    return e;
}

Status AudioDeviceDialog::start(bool fallback) {
    wanted_ = true;
    startedWithFallback_ = fallback;
    lastError_.clear();
    // The row a missing device's error points at says "(not found)"; the
    // rows are rebuilt when that changes.
    const auto before = std::exchange(marks_, {});
    auto attempt = [&](const AudioDeviceSettings& s) -> Status {
        const bool native = effectiveBackend(s) == "portaudio";
        if (native) listDevices();
        SUPPLE_TRY(startEngine(
            engineStartArgs(s, native ? devices_ : std::vector<engine::AudioDevice>{})));
        running_ = s;
        return {};
    };
    Status st = attempt(settings_);
    if (!st) {
        const Error error = st.error();
        const AudioErrorWords why = words(error);
        const bool asio = effectiveBackend(settings_) == "portaudio" && isAsio(host());
        marks_ = audioRowMarks(error, asio);
        AudioDeviceSettings defaults;
        defaults.backend = settings_.backend;
        defaults.block = settings_.block;
        if (fallback && !(defaults == settings_) && attempt(defaults)) {
            // The defaults leave the rate to the device; when it runs at
            // another rate than the one chosen, the engine's rate is named.
            std::string said =
                (why.known ? why.cause : "The saved choice was refused: " + error.message + ".") +
                " Audio is running on the default device";
            const double rate = app_.engineHost().device().sampleRate;
            if (settings_.rate > 0 && rate > 0 && rate != settings_.rate)
                said += " at " + rateKept(rate);
            (void)refused(error, said + ". The choice is kept for when it returns.");
            st = {};
        } else {
            (void)refused(error, why.step.empty() ? why.cause : why.cause + " " + why.step);
        }
    }
    if (marks_ != before && isOpen())
        build();
    else
        refresh();
    return st;
}

Status AudioDeviceDialog::restart() {
    if (app_.backend()) stopEngine();
    // With the fallback its last start had: an engine on the defaults because
    // the saved device is missing keeps running when the rate or buffer
    // changes.
    return start(startedWithFallback_);
}

void AudioDeviceDialog::stop() {
    wanted_ = false;
    lastError_.clear();
    marks_ = {};
    stopEngine();
    refresh();
}

Status AudioDeviceDialog::apply(AudioDeviceSettings next) {
    if (Status valid = validateAudioDevice(next); !valid)
        return refused(valid.error(), valid.error().message);
    if (save_)
        if (Status saved = save_(next); !saved)
            return refused(saved.error(),
                           "The choice could not be saved: " + saved.error().message + ".");
    settings_ = std::move(next);
    Status st;
    if (wanted_ || app_.backend()) st = restart();
    if (isOpen())
        build();  // the rows show the saved choice, and depend on the audio system
    else
        refresh();
    return st;
}

std::string AudioDeviceDialog::summary() const {
    const std::string backend = effectiveBackend(settings_);
    std::string out = backend == "jack"           ? "JACK (PipeWire)"
                      : backend == "dummy"        ? "Dummy (no device)"
                      : settings_.hostApi.empty() ? "Native device"
                                                  : settings_.hostApi;
    if (backend == "portaudio")
        out += " · " + (settings_.outputDevice.empty() ? std::string("System default")
                                                       : settings_.outputDevice);
    out += " · " + (settings_.rate > 0 ? rateText(settings_.rate) : std::string("own rate"));
    out += " · " + std::to_string(settings_.block) + " frames";
    return out;
}

bool AudioDeviceDialog::isOpen() const { return root_.find("audio") != nullptr; }

void AudioDeviceDialog::open() {
    if (effectiveBackend(settings_) == "portaudio") listDevices();
    build();
}

bool AudioDeviceDialog::recording() const {
    const auto transport = app_.transport().state();
    return transport && transport->recording;
}

std::string AudioDeviceDialog::refreshBlocked() const {
    if (recording()) return "Refresh is off while recording";
    if (captureHeld && captureHeld()) return "Refresh is off while the launcher captures";
    return {};
}

Status AudioDeviceDialog::rescan() {
    if (const std::string blocked = refreshBlocked(); !blocked.empty()) {
        const bool rec = recording();
        const Error e(rec ? "audio.recording" : "audio.capture", blocked,
                      rec ? "stop recording first: Refresh stops audio for a moment"
                          : "end the capture first (Capture in the launcher): an engine stop "
                            "discards it");
        commands_.notices().error(e, "Audio device");
        return e;
    }
    Status st;
    if (app_.backend())
        st = restart();  // PortAudio rescans only when nothing holds it; start() lists
    else
        listDevices();
    if (isOpen()) build();
    return st;
}

// --- the rows' choices

AudioDeviceDialog::Choices AudioDeviceDialog::systems() {
    const std::string current = effectiveBackend(settings_);
    Choices out;
    auto system = [&](const std::string& label, const std::string& backend, bool chosen) {
        AudioDeviceSettings next = settings_;
        next.backend = backend;
        out.push_back({label, chosen, next});
    };
#if defined(__linux__)
    system("JACK (PipeWire)", "jack", current == "jack");
#else
    listDevices();
    for (const auto& d : devices_) {
        if (std::ranges::any_of(out, [&](const Choice& c) { return c.label == d.hostApi; }))
            continue;
        system(d.hostApi, "portaudio", current == "portaudio" && host() == d.hostApi);
        AudioDeviceSettings& next = *out.back().settings;
        if (next.hostApi != d.hostApi) next.outputDevice = next.inputDevice = {};
        next.hostApi = d.hostApi;
    }
    if (out.empty())
        out.push_back({"Native device: " +
                           (enumerateError_.empty() ? std::string("none found") : enumerateError_),
                       false, std::nullopt});
#endif
    system("Dummy (no device)", "dummy", current == "dummy");
    return out;
}

AudioDeviceDialog::Choices AudioDeviceDialog::outputs() {
    Choices out;
    auto output = [&](const std::string& label, const std::string& name) {
        AudioDeviceSettings next = settings_;
        next.outputDevice = name;
        out.push_back({label, settings_.outputDevice == name, next});
    };
    output("System default", "");
    for (const auto& d : devices_)
        if (d.hostApi == host() && d.outputs > 0)
            output(d.name + channelNote(d.outputs, model::kMaxDeviceOutputs, "out"), d.name);
    return out;
}

AudioDeviceDialog::Choices AudioDeviceDialog::inputs() {
    const bool asio = isAsio(host());
    AudioDeviceSettings none = settings_;
    none.record = false;
    Choices out{{"None (playback only)", !settings_.record, none}};
    auto input = [&](const std::string& label, const std::string& name) {
        AudioDeviceSettings next = settings_;
        next.record = true;
        next.inputDevice = name;
        out.push_back({label, settings_.record && (asio || settings_.inputDevice == name), next});
    };
    if (asio) {
        input("Same device as output", "");
        return out;
    }
    input("System default", "");
    for (const auto& d : devices_)
        if (d.hostApi == host() && d.inputs > 0)
            input(d.name + channelNote(d.inputs, model::kMaxDeviceInputs, "in"), d.name);
    return out;
}

AudioDeviceDialog::Choices AudioDeviceDialog::rates(const std::string& automatic) {
    Choices out;
    auto add = [&](const std::string& label, double rate) {
        AudioDeviceSettings next = settings_;
        next.rate = rate;
        out.push_back({label, settings_.rate == rate, next});
    };
    add(automatic, 0);
    for (const double rate : kRates) add(rateText(rate), rate);
    return out;
}

AudioDeviceDialog::Choices AudioDeviceDialog::blocks(double rate) {
    Choices out;
    for (const unsigned block : kBlocks) {
        AudioDeviceSettings next = settings_;
        next.block = block;
        out.push_back({frames(block, rate), settings_.block == block, next});
    }
    return out;
}

AudioDeviceDialog::Choices AudioDeviceDialog::graph() {
    Choices out;
    for (const bool force : {false, true}) {
        AudioDeviceSettings next = settings_;
        next.forceGraph = force;
        out.push_back({force ? "Force" : kShared, settings_.forceGraph == force, next});
    }
    return out;
}

// --- the dialog

void AudioDeviceDialog::addRow(ui::Node& form, const std::string& id, const std::string& label,
                               const std::string& shown, std::function<Choices()> choices) {
    auto& row = ui::formRow(form, id, label, {.labelWidth = 160});
    auto& button =
        row.emplace<ui::ChoiceButton>(id + ".set", shown, [this, id, choices = std::move(choices)] {
            std::vector<ui::MenuItem> items;
            for (Choice& choice : choices())
                items.push_back({.label = choice.label,
                                 .run = [this, next = choice.settings] { (void)apply(*next); },
                                 .enabled = choice.settings.has_value(),
                                 .checked = choice.chosen});
            const ui::Node* anchor = root_.find(id + ".set");
            root_.openMenu(id + ".menu", std::move(items), anchor ? anchor->bounds() : ui::Rect{});
        });
    button.layout.width = ui::SizeRule::fraction();
    button.layout.height = ui::SizeRule::fixed(26);
}

void AudioDeviceDialog::build() {
    if (root_.popupOpen()) root_.closePopups();
    const std::string backend = effectiveBackend(settings_), host = this->host();
    const bool jack = backend == "jack", native = backend == "portaudio";
    auto form = std::make_unique<ui::Dialog>("audio", ui::Icon::Audio, "Audio device", 638);
    auto& body = form->body();
    // The native devices only: JACK and the dummy list none here.
    if (native)
        form->header()
            .emplace<ui::Button>("audio.refresh", "Refresh", [this] { (void)rescan(); })
            .icon = ui::Icon::Refresh;
    form->addClose([this] { root_.closePopups(); });

    body.emplace<ui::Section>("audio.connections", "Connection", ui::Icon::Cable);
    // JACK on Linux, each native host API elsewhere, or none.
    addRow(body, "audio.system", "Audio system",
           jack           ? "JACK (PipeWire)"
           : !native      ? "Dummy (no device)"
           : host.empty() ? "Native device"
                          : host,
           [this] { return systems(); });
    if (native) {
        const std::string output =
            settings_.outputDevice.empty() ? "System default" : settings_.outputDevice;
        const std::string input = !settings_.record               ? "None (playback only)"
                                  : isAsio(host)                  ? "Same device as output"
                                  : settings_.inputDevice.empty() ? "System default"
                                                                  : settings_.inputDevice;
        addRow(body, "audio.output", "Output device", output + marks_.first,
               [this] { return outputs(); });
        addRow(body, "audio.input", "Input device", input + marks_.second,
               [this] { return inputs(); });
    }

    body.emplace<ui::Section>("audio.timing", "Timing", ui::Icon::Clock);
    const std::string automatic = jack     ? "The graph's own rate"
                                  : native ? "The device's own rate"
                                           : "The project's rate";
    addRow(body, "audio.rate", "Sample rate",
           settings_.rate > 0 ? rateText(settings_.rate) : automatic,
           [this, automatic] { return rates(automatic); });
    const double rate = settings_.rate > 0 ? settings_.rate : 48000;
    addRow(body, "audio.block", "Buffer size", frames(settings_.block, rate),
           [this, rate] { return blocks(rate); });
    if (jack)
        addRow(body, "audio.graph", "PipeWire graph", settings_.forceGraph ? "Force" : kShared,
               [this] { return graph(); });

    // What the choices mean here.
    std::vector<std::string> notes;
    if (jack) {
        notes = {"Rate and buffer size are requests: PipeWire changes rate only while idle",
                 "and allowed. Force holds both on the whole graph."};
    } else if (!native) {
        notes = {"No device: a timer paces the engine and nothing is heard or recorded."};
    } else if (isAsio(host)) {
        notes = {"ASIO uses one device for input and output; the driver may round the buffer."};
    } else if (host.find("WASAPI") != std::string::npos) {
        notes = {"Shared mode: Windows converts other rates; its period can exceed the buffer."};
    } else {
        notes = {"A chosen rate switches the device's rate; the buffer is its I/O size."};
    }
    for (std::size_t i = 0; i < notes.size(); ++i)
        note(body, "audio.note." + std::to_string(i), notes[i]);
    body.emplace<ui::Section>("audio.live", "Engine status", ui::Icon::Listen);
    for (int i = 0; i < 3; ++i) note(body, "audio.status." + std::to_string(i), "");

    auto& actions = form->actions();
    actions.emplace<ui::Node>("audio.actions.space").layout.width = ui::SizeRule::fraction();
    auto& again =
        actions.emplace<ui::Button>("audio.restart", "Restart audio", [this] { (void)restart(); });
    again.primary = true;
    again.icon = ui::Icon::Refresh;
    actions.emplace<ui::Button>("audio.stop", "Stop audio", [this] { stop(); }).icon =
        ui::Icon::Stop;
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
    refresh();
}

bool AudioDeviceDialog::midiDevicesChanged() const {
    return app_.backend() && app_.backend()->status().midiDevicesChanged;
}

void AudioDeviceDialog::tick() {
    const bool said = std::exchange(saidMidiChanged_, midiDevicesChanged());
    if (saidMidiChanged_ && !said)
        commands_.notices().say(
            "MIDI devices changed. Restart audio to use them (Edit > Audio device…).");
    refresh();
}

std::string AudioDeviceDialog::statusText() const {
    std::string text;
    if (app_.backend()) {
        const engine::DeviceReadout status = app_.engineHost().device();
        const std::string name = status.backend == "jack"        ? "JACK"
                                 : status.backend == "portaudio" ? audioHost(running_, devices_)
                                                                 : status.backend;
        char line[192];
        std::snprintf(
            line, sizeof line,
            "Running: %s at %.0f%sHz, block %lld, device period %lld, output %.1f%sms.",
            name.c_str(), status.sampleRate, kNoBreak, static_cast<long long>(status.block),
            static_cast<long long>(status.period),
            status.sampleRate > 0 ? 1000.0 * double(status.deviceLatency) / status.sampleRate : 0.0,
            kNoBreak);
        text = line;
        if (status.restartNeeded)
            text += " The device changed or went away. Restart audio.";
        else if (midiDevicesChanged())
            text += " MIDI devices changed. Restart audio to use them.";
        if (!lastError_.empty()) text += " " + lastError_;
        if (!status.restartNeeded && lastError_.empty()) {
            const auto& d = status.deadline;
            text += "\nCallback load (99th percentile) ";
            if (d.quanta) {
                text += std::to_string(std::lround(d.p99Load * 100));
                text += d.p99Load >= 2 ? "% or more" : "%";
                text += " of buffer time. " + std::to_string(d.overBudget);
                text += d.overBudget == 1 ? " callback over budget." : " callbacks over budget.";
            } else {
                text += "pending.";
            }
        }
    } else {
        text = lastError_.empty() ? "Stopped." : "Not running: " + lastError_;
    }
    return text;
}

void AudioDeviceDialog::refresh() {
    // Refresh stops audio for a moment: off while recording or while a
    // capture is held, its hint (said in the status line) says why.
    if (ui::Node* again = root_.find("audio.refresh")) {
        const std::string blocked = refreshBlocked();
        const bool off = !blocked.empty();
        ui::Hint said{
            off ? blocked : "Refresh: list the audio devices again (audio stops for a moment)", ""};
        if (again->enabled == off || again->hint != said) {
            again->enabled = !off;
            again->hint = said;
            again->invalidate();
        }
    }
    if (!isOpen()) return;
    std::string text = statusText();
    // Labels are single-line; split the text into readable lines.
    for (int i = 0; i < 3; ++i) {
        auto* label = dynamic_cast<ui::Label*>(root_.find("audio.status." + std::to_string(i)));
        if (!label) break;
        std::size_t end = std::min(text.find('\n'), text.size());
        if (end > 84) {
            end = text.rfind(' ', 84);
            if (end == std::string::npos || end == 0) end = 84;
        }
        const bool visible = !text.empty();
        if (label->visible != visible) {
            label->visible = visible;
            label->relayout();
        }
        label->setText(text.substr(0, end));
        text.erase(0, end);
        if (!text.empty() && (text.front() == ' ' || text.front() == '\n')) text.erase(0, 1);
    }
}

}  // namespace supple::gui

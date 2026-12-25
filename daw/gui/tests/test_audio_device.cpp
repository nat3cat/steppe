// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio device dialog: its words, what engine.start gets, and when the
// engine restarts.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dialog_fixture.h"
#include "product_fixture.h"
#include "settings/audio_device.h"
#include "settings/mouse_dialog.h"
#include "settings/preferences.h"
#include "settings/preferences_dialog.h"
#include "supple/base/files.h"
#include "supple/engine/realtime.h"
#include "supple/json/write.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"
#include "supple/views/mouse_map.h"

using namespace supple;

namespace {

struct Fixture : gui::test::DialogFixture {
    Fixture() : DialogFixture("audio-device") {}
};

}  // namespace

namespace {
std::vector<engine::AudioDevice> fakeDevices() {
    // Two host APIs in PortAudio's Windows order: ASIO is listed (and would be
    // its default) first, but an unset host API means WASAPI.
    return {{"ASIO", "Interface ASIO", 18, 20, 48000, true, true},
            {"Windows WASAPI", "Speakers", 0, 2, 48000, false, true},
            {"Windows WASAPI", "Microphone", 1, 0, 44100, true, false},
            {"Windows WASAPI", "Interface", 8, 10, 96000, false, false}};
}
}  // namespace

TEST_CASE("audio device: each start error reads as the dialog says it, per audio system") {
    Fixture f;
    if (!f.ok) return;
    const std::vector<engine::AudioDevice> mac{
        {"Core Audio", "MacBook Pro Speakers", 0, 2, 48000, false, true},
        {"Core Audio", "MacBook Pro Microphone", 1, 0, 48000, true, false}};
    struct Case {
        const char* what;
        gui::AudioDeviceSettings settings;
        std::vector<engine::AudioDevice> devices;
        Error error;
        std::string words;
        std::string output = {}, input = {};  // the rows, where they matter
    };
    auto settings = [](const char* backend, const char* host = "", const char* output = "",
                       const char* input = "", double rate = 0) {
        gui::AudioDeviceSettings s;
        s.backend = backend;
        s.hostApi = host;
        s.outputDevice = output;
        s.inputDevice = input;
        s.rate = rate;
        return s;
    };
    const char* hint = "a hint for command callers";
    // The words key on the code and the audio system only: every message
    // here is the same text, which no row reads.
    const char* text = "driver text";
    auto error = [&](const char* code, const char* path = "") {
        return Error(code, text, path, hint);
    };
    const std::string unknown = "Driver text.";
    const std::vector<Case> cases{
        // JACK (Linux): the server, the library; never another device or system.
        {"jack library",
         settings("jack"),
         {},
         error("backend.unavailable"),
         "The JACK library is missing or incomplete. Install PipeWire's JACK support "
         "(pipewire-jack) or JACK, then Restart audio."},
        {"jack server",
         settings("jack"),
         {},
         error("backend.driver"),
         "The JACK server did not answer. Start PipeWire with its JACK support (pipewire-jack), "
         "or a JACK server, then Restart audio."},
        {"jack ports",
         settings("jack"),
         {},
         error("backend.open"),
         "Driver text. Restart audio; if it fails again, restart PipeWire or the JACK server."},
        {"jack other", settings("jack"), {}, error("backend.config"), unknown},
        // Windows WASAPI (shared mode).
        {"wasapi invalid", settings("portaudio"), fakeDevices(),
         error("backend.device.invalid", "/backend"),
         "The device could not be opened. Another app may be using it in exclusive mode, or it "
         "was disconnected: close that app or reconnect it, then Restart audio."},
        {"wasapi rate", settings("portaudio", "", "", "", 96000), fakeDevices(),
         error("backend.rate", "/rate"),
         "The device does not run at 96000\xC2\xA0Hz. Choose another sample rate, or the "
         "device's own rate."},
        {"wasapi input", settings("portaudio", "", "", "Microphone 2"), fakeDevices(),
         error("backend.device.not_found", "/input_device"),
         "The input device \"Microphone 2\" was not found. Choose another device, or Refresh "
         "once it is connected.",
         "System default", "Microphone 2 (not found)"},
        {"wasapi host", settings("portaudio", "Windows DirectSound"), fakeDevices(),
         error("backend.host_api.not_found", "/host_api"),
         "The audio system \"Windows DirectSound\" was not found. Choose another audio system."},
        // WASAPI never reports a busy device: no row.
        {"wasapi busy", settings("portaudio"), fakeDevices(), error("backend.busy", "/backend"),
         unknown},
        {"wasapi other", settings("portaudio"), fakeDevices(), error("backend.open", "/backend"),
         unknown},
        // Windows ASIO: one device for input and output.
        {"asio missing", settings("portaudio", "ASIO", "Focusrite USB ASIO"), fakeDevices(),
         error("backend.device.not_found", "/input_device"),
         "The device \"Focusrite USB ASIO\" was not found. Choose another device, or Refresh "
         "once it is connected.",
         "Focusrite USB ASIO (not found)", "Same device as output"},
        {"asio unnamed", settings("portaudio", "ASIO"), fakeDevices(),
         error("backend.device.not_found", "/output_device"),
         "No ASIO device was found. Choose another device, or Refresh once it is connected.",
         "System default (not found)", "Same device as output"},
        {"asio no inputs", settings("portaudio", "ASIO", "Interface ASIO"), fakeDevices(),
         error("backend.device.no_inputs", "/input_device"),
         "The device \"Interface ASIO\" has no inputs. Choose another input device, or None "
         "(playback only).",
         "Interface ASIO", "Same device as output (no inputs)"},
        // An absent ASIO interface also reads as a refused rate.
        {"asio rate", settings("portaudio", "ASIO", "Interface ASIO", "", 96000), fakeDevices(),
         error("backend.rate", "/rate"),
         "The device does not run at 96000\xC2\xA0Hz. Choose another sample rate, or check that "
         "the interface is connected."},
        {"asio driver", settings("portaudio", "ASIO", "Interface ASIO"), fakeDevices(),
         error("backend.driver", "/backend"),
         "The ASIO driver did not start. If another app is using it, close that app; check that "
         "the interface is connected; then Restart audio."},
        {"asio busy", settings("portaudio", "ASIO", "Interface ASIO"), fakeDevices(),
         error("backend.busy", "/backend"),
         "The ASIO driver is already open in this app. Restart audio."},
        // macOS Core Audio: the only audio system, so never "another" one.
        {"coreaudio busy", settings("portaudio"), mac, error("backend.busy", "/backend"),
         "The device is in use. Another app has taken it over: close that app, then Restart "
         "audio."},
        {"coreaudio host", settings("portaudio", "Core Audio"), mac,
         error("backend.host_api.not_found", "/host_api"),
         "The audio system \"Core Audio\" was not found."},
        {"coreaudio channels", settings("portaudio", "", "", "MacBook Pro Microphone"), mac,
         error("backend.device.channels", "/inputs"),
         "The input device has too few channels. Choose another input device, or None (playback "
         "only)."},
        {"coreaudio driver", settings("portaudio"), mac, error("backend.driver", "/backend"),
         unknown},
    };
    std::vector<std::string> errors, logs;
    f.notices.onError = [&](const std::string& e) { errors.push_back(e); };
    f.notices.onLog = [&](const std::string& e) { logs.push_back(e); };
    for (const Case& c : cases) {
        CAPTURE(c.what);
        errors.clear();
        logs.clear();
        gui::AudioDeviceDialog audio(*f.root, *f.commands, c.settings, {});
        audio.enumerate = [&] { return Result<std::vector<engine::AudioDevice>>(c.devices); };
        audio.startEngine = [&](const json::Value&) -> Result<json::Value> { return c.error; };
        audio.stopEngine = [] {};
        audio.open();
        CHECK_FALSE(audio.start());
        CHECK(audio.lastError() == c.words);
        REQUIRE(errors.size() == 1);
        CHECK(errors[0] == "Audio device: " + c.words);
        // The hint is for command callers: in the log, not the dialog.
        CHECK(audio.lastError().find(hint) == std::string::npos);
        REQUIRE(logs.size() == 1);
        CHECK(logs[0].find(hint) != std::string::npos);
        if (!c.output.empty()) CHECK(f.node("audio.output.set")->valueText() == c.output);
        if (!c.input.empty()) CHECK(f.node("audio.input.set")->valueText() == c.input);
        f.root->closePopups();
    }
    // Every backend.* code engine.start registers has words for at least one
    // audio system, or is deliberately the message alone: a new or renamed
    // code without words fails here.
    const std::set<std::string> messageAlone{"backend.config", "backend.unsupported"};
    const cmd::CommandInfo* start = f.registry.find("engine.start");
    REQUIRE(start);
    std::size_t walked = 0;
    for (const cmd::ErrorSpec& spec : start->errors) {
        if (!spec.code.starts_with("backend.")) continue;
        CAPTURE(spec.code);
        ++walked;
        const std::string path = spec.code == "backend.host_api.not_found"  ? "/host_api"
                                 : spec.code == "backend.rate"              ? "/rate"
                                 : spec.code == "backend.device.channels"   ? "/outputs"
                                 : spec.code.starts_with("backend.device.") ? "/output_device"
                                                                            : "/backend";
        bool worded = false;
        for (const auto& [s, devices] :
             std::vector<std::pair<gui::AudioDeviceSettings, std::vector<engine::AudioDevice>>>{
                 {settings("jack"), {}},
                 {settings("portaudio", "", "Interface"), fakeDevices()},
                 {settings("portaudio", "ASIO", "Interface ASIO"), fakeDevices()},
                 {settings("portaudio", "Core Audio", "MacBook Pro Speakers"), mac}}) {
            gui::AudioDeviceDialog audio(*f.root, *f.commands, s, {});
            audio.enumerate = [&] { return Result<std::vector<engine::AudioDevice>>(devices); };
            audio.startEngine = [&](const json::Value&) -> Result<json::Value> {
                return Error(spec.code, text, path, hint);
            };
            audio.stopEngine = [] {};
            CHECK_FALSE(audio.start());
            worded = worded || audio.lastError() != unknown;
        }
        CHECK(worded != messageAlone.contains(spec.code));
    }
    CHECK(walked >= 12);
}

TEST_CASE("audio device: settings become engine.start arguments") {
    const auto devices = fakeDevices();
    auto args = [&](const gui::AudioDeviceSettings& s) {
        return json::writeCanonical(gui::engineStartArgs(s, devices));
    };
    auto canon = [](std::string_view text) {
        return json::writeCanonical(json::parse(text).value());
    };
    gui::AudioDeviceSettings s;
    s.backend = "portaudio";
    // Defaults: WASAPI, its default devices, the output's own rate.
    CHECK(args(s) == canon(R"({"backend":"portaudio","block":256,"host_api":"Windows WASAPI",)"
                           R"("inputs":1,"rate":48000.0})"));
    // Named devices; every input channel and output (up to 64 each); a
    // chosen rate wins.
    s.outputDevice = "Interface";
    s.inputDevice = "Interface";
    s.rate = 44100;
    s.block = 64;
    CHECK(args(s) == canon(R"({"backend":"portaudio","block":64,"host_api":"Windows WASAPI",)"
                           R"("output_device":"Interface","input_device":"Interface","inputs":8,)"
                           R"("outputs":10,"rate":44100.0})"));
    // A console's 48 inputs are all asked for, and as many as the engine takes of a larger one.
    for (const auto& [has, asks] : {std::pair{48u, 48}, std::pair{128u, 64}}) {
        const std::vector<engine::AudioDevice> console{
            {"ALSA", "Console", has, 2, 48000, true, true}};
        gui::AudioDeviceSettings all;
        all.backend = "portaudio";
        CHECK(json::integer(gui::engineStartArgs(all, console), "inputs") == asks);
    }
    // Playback only opens no input.
    s.record = false;
    s.rate = 0;
    CHECK(args(s) == canon(R"({"backend":"portaudio","block":64,"host_api":"Windows WASAPI",)"
                           R"("output_device":"Interface","outputs":10,"rate":96000.0})"));
    // ASIO: one device both ways, whatever input was chosen before.
    s = {};
    s.backend = "portaudio";
    s.hostApi = "ASIO";
    s.inputDevice = "Microphone";
    CHECK(args(s) == canon(R"({"backend":"portaudio","block":256,"host_api":"ASIO",)"
                           R"("input_device":"Interface ASIO","inputs":18,"outputs":20,)"
                           R"("rate":48000.0})"));
    // A device that is not listed now is still asked for: engine.start names it.
    s = {};
    s.backend = "portaudio";
    s.inputDevice = "Unplugged";
    CHECK(args(s) == canon(R"({"backend":"portaudio","block":256,"host_api":"Windows WASAPI",)"
                           R"("input_device":"Unplugged","inputs":2,"rate":48000.0})"));
    // JACK: a rate is a request; force_graph only when chosen. Dummy: the block.
    s = {};
    s.backend = "jack";
    CHECK(args(s) == canon(R"({"backend":"jack","block":256})"));
    s.rate = 96000;
    s.forceGraph = true;
    CHECK(args(s) == canon(R"({"backend":"jack","block":256,"force_graph":true,"rate":96000.0})"));
    s = {};
    s.backend = "dummy";
    s.block = 512;
    CHECK(args(s) == canon(R"({"backend":"dummy","block":512})"));
    // Without WASAPI (macOS), the first listed host API.
    const std::vector<engine::AudioDevice> mac{{"Core Audio", "Built-in", 1, 2, 44100, true, true}};
    s = {};
    s.backend = "portaudio";
    CHECK(json::writeCanonical(gui::engineStartArgs(s, mac)) ==
          canon(R"({"backend":"portaudio","block":256,"host_api":"Core Audio",)"
                R"("inputs":1,"rate":44100.0})"));
    // The platform's default backend.
    CHECK(gui::effectiveBackend({}) == gui::defaultAudioBackend());
}

TEST_CASE("audio device: Refresh stops the engine, lists the devices again and starts it") {
    Fixture f;
    if (!f.ok) return;
    gui::AudioDeviceSettings initial;
    initial.backend = "portaudio";
    gui::AudioDeviceDialog audio(*f.root, *f.commands, initial, {});
    std::vector<std::string> calls;  // the order: stop, list, start
    std::vector<engine::AudioDevice> present = fakeDevices();
    bool refuse = false;
    audio.enumerate = [&] {
        calls.push_back("list");
        return Result<std::vector<engine::AudioDevice>>(present);
    };
    const cmd::Origin test{cmd::Origin::Type::Test, "t", {}};
    audio.startEngine = [&](const json::Value& args) -> Result<json::Value> {
        calls.push_back("start");
        if (refuse)
            return Error("backend.device.not_found", "device was not found", "/output_device",
                         "choose an exact name from engine.devices");
        json::Value dummy = json::Value::object();  // a device-free engine stands in
        dummy["backend"] = "dummy";
        dummy["block"] = args.find("block")->asInt();
        return f.dispatcher->execute({"engine.start", dummy, test});
    };
    audio.stopEngine = [&] {
        calls.push_back("stop");
        (void)f.dispatcher->execute({"engine.stop", json::Value::object(), test});
    };
    std::vector<std::string> errors, logs;
    f.notices.onError = [&](const std::string& e) { errors.push_back(e); };
    f.notices.onLog = [&](const std::string& e) { logs.push_back(e); };
    REQUIRE(audio.start());
    audio.open();
    f.root->frame(false);
    REQUIRE(f.root->find("audio.refresh"));
    CHECK(f.node("audio.refresh")->enabled);
    CHECK(f.node("audio.refresh")->hint.name.find("audio stops for a moment") != std::string::npos);
    CHECK(f.node("audio.refresh")->valueText() == "Refresh");
    // A device plugged in since: Refresh stops the engine, lists, starts.
    present.push_back({"Windows WASAPI", "USB Mic", 2, 0, 48000, false, false});
    present.push_back({"Windows WASAPI", "Console", 128, 0, 48000, false, false});
    calls.clear();
    REQUIRE(f.root->click("audio.refresh"));
    f.root->frame(false);
    REQUIRE(calls.size() >= 3);
    CHECK(calls[0] == "stop");
    CHECK(calls[1] == "list");
    CHECK(calls.back() == "start");
    CHECK(f.app->backend() != nullptr);  // running again
    CHECK(errors.empty());
    REQUIRE(audio.isOpen());
    REQUIRE(f.root->click("audio.input.set"));
    ui::Node* inputs = f.root->find("audio.input.menu");
    REQUIRE(inputs);
    std::vector<std::string> labels;
    for (const ui::MenuItem& item : ui::menuItems(*inputs)) labels.push_back(item.label);
    CHECK(std::ranges::count(labels, "USB Mic (2 in)") == 1);
    CHECK(std::ranges::count(labels, "Console (128 in, 1-64 used)") == 1);
    f.root->closePopups();
    audio.open();
    f.root->frame(false);
    // The start refused: said in the dialog and the status line, the engine
    // left stopped, the dialog open with the fresh list.
    refuse = true;
    present.push_back({"Windows WASAPI", "Headphones", 0, 2, 48000, false, false});
    calls.clear();
    REQUIRE(f.root->click("audio.refresh"));
    f.root->frame(false);
    CHECK(calls.front() == "stop");
    CHECK(f.app->backend() == nullptr);
    REQUIRE(errors.size() == 1);
    // In the dialog's words, with what to do next; the hint, written for
    // command callers, only in the log.
    CHECK(audio.lastError() ==
          "The default output device was not found. Choose another device, "
          "or Refresh once it is connected.");
    CHECK(errors[0] == "Audio device: " + audio.lastError());
    REQUIRE(logs.size() == 1);
    CHECK(logs[0].find("choose an exact name from engine.devices") != std::string::npos);
    REQUIRE(audio.isOpen());
    CHECK(f.node("audio.status.0")->valueText().find("Not running: The default output") == 0);
    // Restart audio says it the same way.
    errors.clear();
    REQUIRE(f.root->click("audio.restart"));
    REQUIRE(errors.size() == 1);
    CHECK(errors[0] == "Audio device: " + audio.lastError());
    CHECK(errors[0].find("engine.") == std::string::npos);
    CHECK(logs.size() == 2);  // each refusal is logged
    // An engine on the defaults because the saved device was refused at app
    // start: Refresh starts it the same way, so it keeps running, and on the
    // saved device once that is back.
    gui::AudioDeviceSettings saved = initial;
    saved.outputDevice = "Interface";
    gui::AudioDeviceDialog fallback(*f.root, *f.commands, saved, {});
    bool missing = true;
    std::vector<std::string> starts;
    fallback.enumerate = audio.enumerate;
    fallback.stopEngine = audio.stopEngine;
    fallback.startEngine = [&](const json::Value& args) -> Result<json::Value> {
        starts.push_back(json::writeCompact(args));
        if (missing && args.find("output_device"))
            return Error("backend.device.not_found", "device was not found", "/output_device",
                         "choose an exact name from engine.devices");
        json::Value dummy = json::Value::object();
        dummy["backend"] = "dummy";
        dummy["block"] = args.find("block")->asInt();
        return f.dispatcher->execute({"engine.start", dummy, test});
    };
    errors.clear();
    REQUIRE(fallback.start(true));  // as at app start
    REQUIRE(f.app->backend() != nullptr);
    // Said in the dialog's own words, as sentences: no command or hint.
    CHECK(fallback.lastError() ==
          "The output device \"Interface\" was not found. Audio is running on the default "
          "device. The choice is kept for when it returns.");
    REQUIRE(errors.size() == 1);
    CHECK(errors[0] == "Audio device: " + fallback.lastError());
    CHECK(errors[0].find("engine.") == std::string::npos);
    // The row says it too, so the row and the status agree.
    fallback.open();
    CHECK(f.node("audio.output.set")->valueText() == "Interface (not found)");
    // A new buffer size while the saved device is still missing: the restart
    // falls back as the start did, so audio keeps running, and says so.
    gui::AudioDeviceSettings bigger = fallback.settings();
    bigger.block = 512;
    errors.clear();
    REQUIRE(fallback.apply(bigger));
    CHECK(f.app->backend() != nullptr);
    CHECK(starts.back().find(R"("block":512)") != std::string::npos);
    CHECK(starts.back().find("output_device") == std::string::npos);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("running on the default device.") != std::string::npos);
    CHECK(fallback.lastError().find("running on the default device.") != std::string::npos);
    CHECK(fallback.lastError().find("Hz") == std::string::npos);  // no rate chosen
    CHECK(f.node("audio.output.set")->valueText() == "Interface (not found)");
    // A chosen rate the fallback does not run at: the note names the
    // engine's rate, not the choice, which stays saved for the device.
    gui::AudioDeviceSettings faster = fallback.settings();
    faster.rate = 96000;
    errors.clear();
    REQUIRE(fallback.apply(faster));
    REQUIRE(f.app->backend() != nullptr);
    const double runs = f.app->engineStatus().sampleRate;
    REQUIRE(runs > 0);
    REQUIRE(runs != 96000);
    char note[80];
    // The number keeps its unit: a no-break space between (U+00A0).
    std::snprintf(note, sizeof note, "running on the default device at %.0f\xC2\xA0Hz.", runs);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find(note) != std::string::npos);
    CHECK(fallback.lastError().find(note) != std::string::npos);
    CHECK(fallback.settings().rate == 96000);
    CHECK(f.node("audio.rate.set")->valueText() == "96000 Hz");  // the saved choice
    // The status lines wrap at plain spaces only: no line starts with a unit.
    for (int i = 0; i < 3; ++i) {
        const std::string line = f.node("audio.status." + std::to_string(i))->valueText();
        CHECK_FALSE(line.starts_with("Hz"));
        CHECK_FALSE(line.starts_with("ms"));
    }
    starts.clear();
    REQUIRE(fallback.rescan());
    CHECK(f.app->backend() != nullptr);  // still running, on the defaults
    REQUIRE(starts.size() == 2);         // the saved device, then the defaults
    CHECK(starts.back().find("output_device") == std::string::npos);
    missing = false;  // plugged in again
    starts.clear();
    REQUIRE(fallback.rescan());
    CHECK(f.app->backend() != nullptr);
    REQUIRE(starts.size() == 1);
    CHECK(starts[0].find(R"("output_device":"Interface")") != std::string::npos);
    CHECK(fallback.lastError().empty());
    CHECK(f.node("audio.output.set")->valueText() == "Interface");  // found again
    fallback.stop();
    // Stopped, Refresh only lists: nothing is started behind the user's back.
    refuse = false;
    errors.clear();
    calls.clear();
    REQUIRE(audio.rescan());
    CHECK(calls == std::vector<std::string>{"list"});
    CHECK(f.app->backend() == nullptr);
    // Recording: Refresh is off, says why, and stops nothing.
    REQUIRE(audio.start());
    json::Value arm = json::Value::object();  // the master records its output
    arm["track"] = "tr_0";
    arm["armed"] = true;
    REQUIRE(f.dispatcher->execute({"track.set", arm, test}));
    REQUIRE(f.dispatcher->execute({"transport.record", json::Value::object(), test}));
    REQUIRE(audio.recording());
    audio.open();
    f.root->frame(false);
    CHECK_FALSE(f.node("audio.refresh")->enabled);
    CHECK(f.node("audio.refresh")->hint.name == "Refresh is off while recording");
    calls.clear();
    errors.clear();
    const Status refused = audio.rescan();
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "audio.recording");
    CHECK(calls.empty());
    CHECK(f.app->backend() != nullptr);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("off while recording") != std::string::npos);
    (void)f.dispatcher->execute({"transport.stop", json::Value::object(), test});
    arm["armed"] = false;
    REQUIRE(f.dispatcher->execute({"track.set", arm, test}));
    // A launcher capture: an engine stop would discard it, so Refresh is off
    // the same way. The engine's own running capture, then one the app holds
    // (the Capture toggle armed, or a refused commit kept).
    auto on = json::Value::object({{"on", true}});
    REQUIRE(f.dispatcher->execute({"launch.capture", on, test}));
    REQUIRE(f.dispatcher->execute({"transport.play", json::Value::object(), test}));
    REQUIRE(f.app->launchCapturing());
    CHECK_FALSE(audio.recording());
    audio.tick();
    CHECK_FALSE(f.node("audio.refresh")->enabled);
    CHECK(f.node("audio.refresh")->hint.name.find("launcher captures") != std::string::npos);
    calls.clear();
    errors.clear();
    const Status held = audio.rescan();
    REQUIRE_FALSE(held);
    CHECK(held.error().code == "audio.capture");
    CHECK(calls.empty());
    CHECK(f.app->backend() != nullptr);
    REQUIRE(errors.size() == 1);
    (void)f.dispatcher->execute({"transport.stop", json::Value::object(), test});
    on["on"] = false;
    (void)f.dispatcher->execute({"launch.capture", on, test});
    REQUIRE_FALSE(f.app->launchCapturing());
    bool kept = true;  // as the app's hook says while the toggle is armed
    audio.captureHeld = [&] { return kept; };
    audio.tick();
    CHECK_FALSE(f.node("audio.refresh")->enabled);
    CHECK(audio.rescan().error().code == "audio.capture");
    kept = false;
    audio.tick();
    CHECK(f.node("audio.refresh")->enabled);
    calls.clear();
    REQUIRE(audio.rescan());
    CHECK(calls.front() == "stop");
    CHECK(calls.back() == "start");
}

TEST_CASE("audio device: MIDI devices that changed are said once, with what to do") {
    struct Backend : engine::DummyBackend {
        using DummyBackend::DummyBackend;
        bool changed = false;
        engine::BackendStatus status() const override {
            engine::BackendStatus out = DummyBackend::status();
            out.midiDevicesChanged = changed;
            return out;
        }
    };
    Fixture f;
    if (!f.ok) return;
    std::vector<std::string> said;
    f.notices.onSay = [&](const std::string& text) { said.push_back(text); };
    gui::AudioDeviceSettings settings;
    settings.backend = "dummy";
    gui::AudioDeviceDialog audio(*f.root, *f.commands, settings, {});
    audio.tick();
    CHECK(said.empty());  // stopped
    Backend backend({.mode = engine::DummyBackend::Mode::Manual});
    const engine::BackendConfig config{.sampleRate = 48000, .blockSize = 256};
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, config, {.anticipative = false}));
    audio.tick();
    CHECK(said.empty());
    backend.changed = true;
    audio.tick();
    audio.tick();
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("Restart audio to use them") != std::string::npos);
    audio.open();
    f.root->frame(false);
    std::string status;
    for (int i = 0; i < 3; ++i)
        status += f.node("audio.status." + std::to_string(i))->valueText() + " ";
    CHECK(status.find("MIDI devices changed.") != std::string::npos);
    f.root->closePopups();
    // A run that started with them says nothing; the next change is said.
    backend.changed = false;
    audio.tick();
    backend.changed = true;
    audio.tick();
    CHECK(said.size() == 2);
}

TEST_CASE("audio device: the dialog saves each choice and restarts the engine with it") {
    Fixture f;
    if (!f.ok) return;
    views::MouseMap map;
    gui::MouseDialog mouse(*f.root, map, f.notices);
    const auto file = f.dir / "config" / "preferences.json";
    gui::PreferencesStore store(*f.app, gui::Preferences{}, file);
    gui::PreferencesDialog prefs(*f.root, store, mouse, f.notices);
    prefs.onLinux = true;  // the rows every platform can test
    gui::AudioDeviceSettings initial;
    initial.backend = "portaudio";
    gui::AudioDeviceDialog audio(*f.root, *f.commands, initial,
                                 [&](const gui::AudioDeviceSettings& s) {
                                     return store.change([&](gui::Preferences& p) { p.audio = s; });
                                 });
    std::vector<std::string> starts;
    int stops = 0;
    bool running = false, refuse = false;
    audio.enumerate = [] { return Result<std::vector<engine::AudioDevice>>(fakeDevices()); };
    audio.startEngine = [&](const json::Value& args) -> Result<json::Value> {
        starts.push_back(json::writeCompact(args));
        if (refuse && args.find("output_device"))
            return Error("backend.device.not_found", "device was not found", "/output_device",
                         "choose an exact name from engine.devices");
        // A device-free engine stands in for the device.
        json::Value dummy = json::Value::object();
        dummy["backend"] = "dummy";
        dummy["block"] = args.find("block")->asInt();
        auto st =
            f.dispatcher->execute({"engine.start", dummy, {cmd::Origin::Type::Test, "t", {}}});
        running = static_cast<bool>(st);
        return st;
    };
    audio.stopEngine = [&] {
        ++stops;
        (void)f.dispatcher->execute(
            {"engine.stop", json::Value::object(), {cmd::Origin::Type::Test, "t", {}}});
        running = false;
    };
    std::vector<std::string> errors;
    f.notices.onError = [&](const std::string& e) { errors.push_back(e); };

    REQUIRE(audio.start(true));
    REQUIRE(starts.size() == 1);
    CHECK(running);
    // Preferences shows the device and opens the dialog from its row.
    prefs.onAudioDevice = [&] { audio.open(); };
    prefs.audioSummary = [&] { return audio.summary(); };
    prefs.open();
    f.root->frame(false);
    CHECK(f.node("prefs.audio.open")->valueText().find("Native device") != std::string::npos);
    REQUIRE(f.root->click("prefs.audio.open"));
    f.root->frame(false);
    REQUIRE(audio.isOpen());
    CHECK_FALSE(prefs.isOpen());
    CHECK(f.node("audio.status.0")->valueText().find("Running") == 0);
    const auto readout = f.node("audio.status.1")->valueText();
    CHECK(readout.starts_with("Callback load (99th percentile)"));
    CHECK((readout.find("over budget") != std::string::npos ||
           readout.find("pending") != std::string::npos));
    f.snapshot("audio-callback-budget.png");
    // Choose an output from the menu: saved, and the engine restarts with it.
    REQUIRE(f.root->click("audio.output.set"));
    auto* menu = dynamic_cast<ui::List*>(f.root->find("audio.output.menu"));
    REQUIRE(menu);
    auto activate = menu->onActivate;
    activate(2);  // System default, Speakers, Interface
    f.root->frame(false);
    CHECK(audio.settings().outputDevice == "Interface");
    REQUIRE(starts.size() == 2);
    CHECK(stops == 1);
    CHECK(starts.back().find(R"("output_device":"Interface")") != std::string::npos);
    CHECK(gui::Preferences::load(file)->audio.outputDevice == "Interface");
    REQUIRE(audio.isOpen());  // rebuilt with the new choice
    CHECK(f.node("audio.output.set")->valueText() == "Interface");
    // Rate and buffer size from their menus.
    REQUIRE(f.root->click("audio.rate.set"));
    menu = dynamic_cast<ui::List*>(f.root->find("audio.rate.menu"));
    REQUIRE(menu);
    activate = menu->onActivate;
    activate(4);  // automatic, 44100, 48000, 88200, 96000
    f.root->frame(false);
    CHECK(audio.settings().rate == 96000);
    REQUIRE(f.root->click("audio.block.set"));
    menu = dynamic_cast<ui::List*>(f.root->find("audio.block.menu"));
    REQUIRE(menu);
    activate = menu->onActivate;
    activate(1);  // 64 frames
    f.root->frame(false);
    CHECK(audio.settings().block == 64);
    CHECK(starts.back().find(R"("block":64)") != std::string::npos);
    CHECK(starts.back().find(R"("rate":96000.0)") != std::string::npos);
    const auto saved = gui::Preferences::load(file);
    REQUIRE(saved.problems.empty());
    CHECK(saved->audio == audio.settings());
    // A refused device: the engine started with the fallback (app start), so
    // a restart runs on the defaults and says so in the dialog and through
    // onError (the status line); the choice is kept. (A start without the
    // fallback leaving the engine stopped: the Refresh test.)
    refuse = true;
    errors.clear();
    REQUIRE(audio.restart());
    CHECK(running);
    CHECK(starts.back().find("output_device") == std::string::npos);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("running on the default device") != std::string::npos);
    std::string status;  // the running line comes first; the note wraps onto the next
    for (int i = 0; i < 3; ++i)
        status += f.node("audio.status." + std::to_string(i))->valueText() + " ";
    CHECK(status.find("running on the default device") != std::string::npos);
    CHECK(audio.settings().outputDevice == "Interface");
    CHECK(status.find("engine.") == std::string::npos);
    CHECK(f.node("audio.output.set")->valueText() == "Interface (not found)");
    // At app start (the engine stopped) a refused choice falls back to the
    // defaults, and says so.
    audio.stopEngine();
    errors.clear();
    REQUIRE(audio.start(true));
    CHECK(running);
    CHECK(starts.back().find("output_device") == std::string::npos);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("running on the default device") != std::string::npos);
    CHECK(audio.settings().outputDevice == "Interface");
    refuse = false;
    // Stop audio: later changes are saved without starting the engine.
    f.root->frame(false);
    REQUIRE(f.root->click("audio.stop"));
    CHECK_FALSE(running);
    const auto count = starts.size();
    gui::AudioDeviceSettings dummy = audio.settings();
    dummy.backend = "dummy";
    REQUIRE(audio.apply(dummy));
    CHECK(starts.size() == count);
    CHECK(gui::Preferences::load(file)->audio.backend == "dummy");
    // An invalid value is refused before anything is saved.
    gui::AudioDeviceSettings bad = audio.settings();
    bad.block = 8;
    auto refused = audio.apply(bad);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().path == "/audio/block");
    CHECK(gui::Preferences::load(file)->audio.block == 64);
    // Applying the new device rebuilt the form. Hit its laid-out Close key.
    f.root->frame(false);
    REQUIRE(f.root->click("audio.close"));
    CHECK_FALSE(f.root->popupOpen());
}

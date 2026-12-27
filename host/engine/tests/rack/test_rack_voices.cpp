// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plugin module's voices (docs/specs/music-racks.md#play-a-voice-note-by-note): per voice, a
// held note follows its pitch cable as CLAP tuning, every voice hears its
// pressure, and a cable into a per-note parameter reaches each voice with
// its own channel. Off (the default), a saved patch plays as it did.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <supple/engine/offline.h>

#include "app_rig.h"
#include "engine_fixture.h"
#include "playback/plan.h"
#include "playback/plan_internal.h"
#include "playback/playback_fixture.h"

using namespace supple;
using namespace supple::engine;
using model::Id;
using model::kMaster;

namespace {

constexpr const char* kVoiceSine = "com.suppleaudio.test.voice-sine";
constexpr double kRate = 48000;

Id voicesChannel(model::EditTxn& t) {
    model::Track tr;
    tr.parent = kMaster;
    const Id id = t.create(tr);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(id); });
    return id;
}

Id voicesModule(model::EditTxn& t, Id rack, std::string_view type) {
    model::RackModule m;
    m.rack = rack;
    m.type = std::string(type);
    m.version = "1.0.0";
    return t.create(m);
}

// The voice sine fixture in a plugin module, per voice or not.
Id voicesPlugin(model::EditTxn& t, Id rack, bool perVoice) {
    model::FxInstance fx;
    fx.plugin.id = kVoiceSine;
    const Id fxId = t.create(fx);
    model::RackModule m;
    m.rack = rack;
    m.type = std::string(model::kPluginModule);
    m.version = "1.0.0";
    m.fx = fxId;
    if (perVoice) m.params = json::Value::object({{"per_voice", true}});
    return t.create(m);
}

Id voicesCable(model::EditTxn& t, Id from, std::string fromKey, Id to, std::string toKey,
               std::optional<double> amount = std::nullopt) {
    return t.create(model::Cable{{from, std::move(fromKey)}, {to, std::move(toKey)}, amount, ""});
}

void voicesListen(model::EditTxn& t, Id out, Id channel) {
    model::Route r;
    r.from.module = out;
    r.to.track = channel;
    const Id route = t.create(r);
    t.modify<model::Track>(channel, [&](model::Track& tr) { tr.record.input = route; });
}

std::vector<float> voicesRender(const model::Session& s, double seconds,
                                std::uint32_t block = 512) {
    InstancePool pool = engine_fixture::makePool();
    OfflineSettings settings;
    settings.endSeconds = seconds;
    settings.blockSize = block;
    auto r = requireValue(renderOffline(s, pool, settings));
    for (const auto& w : r.warnings) MESSAGE(w);
    return r.audio.channels[0];
}

// Upward zero crossings in [from, to): the frequency times the window's length.
int crossings(const std::vector<float>& x, std::size_t from, std::size_t to) {
    int n = 0;
    for (std::size_t i = std::max<std::size_t>(from, 1); i < to && i < x.size(); ++i)
        if (x[i - 1] < 0 && x[i] >= 0) ++n;
    return n;
}

double peak(const std::vector<float>& x, std::size_t from, std::size_t to) {
    double p = 0;
    for (std::size_t i = from; i < to && i < x.size(); ++i)
        p = std::max(p, std::fabs(double(x[i])));
    return p;
}

// The amplitude of a sine at `hz` in [from, to), through a Hann window.
double amplitudeAt(const std::vector<float>& x, double hz, std::size_t from, std::size_t to) {
    double re = 0, im = 0, w = 0;
    const double n = double(to - from);
    for (std::size_t i = from; i < to; ++i) {
        const double k = double(i - from);
        const double hann = 0.5 - 0.5 * std::cos(2 * M_PI * k / n);
        const double a = 2 * M_PI * hz * double(i) / kRate;
        re += hann * double(x[i]) * std::cos(a);
        im += hann * double(x[i]) * std::sin(a);
        w += hann;
    }
    return 2 * std::hypot(re, im) / w;
}

// Transport plays one note from the song's start: its gate is `playing`,
// and its beat phase (0..1 each half second at 120 BPM) rides `into`.
model::Session transportVoice(bool perVoice, const char* into) {
    model::Project project;
    project.setConsole9(false);
    model::EditTxn t(model::Session::create(project), 1);
    const Id channel = voicesChannel(t);
    const Id rack = t.create(model::Rack{channel, ""});
    const Id transport = voicesModule(t, rack, "com.suppleaudio.rack.transport");
    const Id sine = voicesPlugin(t, rack, perVoice);
    const Id out = voicesModule(t, rack, "com.suppleaudio.rack.out");
    voicesCable(t, transport, "playing", sine, "gate");
    if (into) voicesCable(t, transport, "beat_phase", sine, into);
    voicesCable(t, sine, "out_l", out, "l");
    voicesListen(t, out, channel);
    return requireValue(t.commit());
}

// One note a bar (120 BPM: its gate the bar phase, from frame 48000 to
// 96000 of each 96000), its pitch the bar phase (struck at key 66; per voice
// it glides towards 72) and Level moved by the transport playing, 0.25 times
// Level's range: 0.25 * 0.8 * (1 + 0.5) = 0.3 in either mode.
model::Session barVoice(bool perVoice) {
    model::Project project;
    project.setConsole9(false);
    model::EditTxn t(model::Session::create(project), 1);
    const Id channel = voicesChannel(t);
    const Id rack = t.create(model::Rack{channel, ""});
    const Id transport = voicesModule(t, rack, "com.suppleaudio.rack.transport");
    const Id sine = voicesPlugin(t, rack, perVoice);
    const Id out = voicesModule(t, rack, "com.suppleaudio.rack.out");
    voicesCable(t, transport, "bar_phase", sine, "gate");
    voicesCable(t, transport, "bar_phase", sine, "pitch");
    voicesCable(t, transport, "playing", *t.preview().modules.find(sine)->fx, "3", 0.25);
    voicesCable(t, sine, "out_l", out, "l");
    voicesListen(t, out, channel);
    return requireValue(t.commit());
}

// The session with its plugin module's per_voice set (a knob edit: the
// module and its plug-in instance survive it).
model::Session withPerVoice(const model::Session& s, bool perVoice) {
    model::EditTxn edit(s, 2);
    for (const auto& entry : s.modules)
        if (entry.value->type == model::kPluginModule)
            edit.modify<model::RackModule>(entry.id, [&](model::RackModule& m) {
                m.params = json::Value::object();
                if (perVoice) m.params["per_voice"] = true;
            });
    return requireValue(edit.commit());
}

// Plays `first` live from the start, loads `second` once `at` frames have
// played, and returns `total` frames of the left output from the start.
std::vector<float> playSwitched(const model::Session& first, const model::Session& second,
                                std::int64_t at, std::int64_t total) {
    constexpr std::int64_t kBlock = 128;
    auto [pool, media, backend, engine] = engine_fixture::ManualRig(
        {.anticipative = false, .workers = 0}, {.sampleRate = 48000, .blockSize = kBlock},
        {.captureFrames = total + 4096});
    REQUIRE(engine.load(first));
    REQUIRE(engine.awaitPlan());
    engine.play();
    std::int64_t played = 0;
    auto run = [&](std::int64_t until) {
        for (; played < until; played += kBlock) {
            backend.run(1);
            engine.service();
        }
    };
    run(at);
    REQUIRE(engine.load(second));
    REQUIRE(engine.awaitPlan());
    run(total + 2048);
    engine.stop();
    CHECK(engine.processErrors() == 0);
    const auto& cap = backend.capture().channels[0];
    const auto delay = engine.outputLatency();
    REQUIRE(cap.size() >= delay + static_cast<std::size_t>(total));
    return std::vector<float>(cap.begin() + delay, cap.begin() + delay + total);
}

}  // namespace

TEST_CASE("rack voices: a held note follows its pitch cable per voice, and only per voice") {
    // From C4 the beat phase raises the pitch an octave over half a second.
    const auto glide = voicesRender(transportVoice(true, "pitch"), 0.5);
    const auto legacy = voicesRender(transportVoice(false, "pitch"), 0.5);
    const int early = crossings(glide, 2400, 7200), late = crossings(glide, 16800, 21600);
    // Around 0.2 and 0.8 octaves above C4: about 30 and 46 cycles in 0.1 s.
    CHECK(early == doctest::Approx(261.63 * std::pow(2.0, 0.2) * 0.1).epsilon(0.08));
    CHECK(late == doctest::Approx(261.63 * std::pow(2.0, 0.8) * 0.1).epsilon(0.08));
    // Off, the key struck at the rise (C4) holds.
    CHECK(std::abs(crossings(legacy, 2400, 7200) - crossings(legacy, 16800, 21600)) <= 1);
    CHECK(crossings(legacy, 16800, 21600) == doctest::Approx(26.2).epsilon(0.08));
    // Sampled on the rack's grid: the host's blocks do not move it.
    CHECK(bool(glide == voicesRender(transportVoice(true, "pitch"), 0.5, 37)));
}

TEST_CASE("rack voices: pressure reaches the voice, by its key or by its note") {
    for (const bool perVoice : {false, true}) {
        CAPTURE(perVoice);
        const auto pressed = voicesRender(transportVoice(perVoice, "pressure"), 0.5);
        const auto plain = voicesRender(transportVoice(perVoice, nullptr), 0.5);
        // 0.25 * velocity 0.8 * (1 + pressure).
        CHECK(peak(plain, 2400, 21600) == doctest::Approx(0.2).epsilon(0.01));
        CHECK(peak(pressed, 2400, 3600) == doctest::Approx(0.2 * 1.15).epsilon(0.03));
        CHECK(peak(pressed, 19200, 20400) == doctest::Approx(0.2 * 1.83).epsilon(0.03));
        CHECK(bool(pressed == voicesRender(transportVoice(perVoice, "pressure"), 0.5, 37)));
    }
}

TEST_CASE("rack voices: a key's pressure at a note's start reaches the note Notes begins with it") {
    // Two notes of one key without a gap, each pressed as it begins, then one that is not.
    model::Project project;
    project.setConsole9(false);
    model::EditTxn t(model::Session::create(project), 1);
    const Id channel = voicesChannel(t);
    const Id rack = t.create(model::Rack{channel, ""});
    const Id notes = voicesModule(t, rack, "com.suppleaudio.rack.notes");
    const Id sine = voicesPlugin(t, rack, true);
    const Id out = voicesModule(t, rack, "com.suppleaudio.rack.out");
    for (const char* port : {"pitch", "gate", "velocity", "pressure"})
        voicesCable(t, notes, port, sine, port);
    voicesCable(t, sine, "out_l", out, "l");
    voicesListen(t, out, channel);
    model::MidiSource src;
    src.sequence.ppq = 960;
    src.sequence.length = 2880;
    src.sequence.notes = {
        {0, 960, 0, 69, 127, 0}, {960, 960, 0, 69, 127, 0}, {1920, 960, 0, 69, 127, 0}};
    src.sequence.controls = {{0, midi::ControlKind::PolyPressure, 0, 69, 127},
                             {960, midi::ControlKind::PolyPressure, 0, 69, 64}};
    model::Take take;
    take.source = t.create(src);
    const Id takeId = t.create(take);
    model::Item item;
    item.track = channel;
    item.length = 3;
    item.takes = {takeId};
    item.activeTake = takeId;
    t.create(item);
    const auto heard = voicesRender(requireValue(t.commit()), 1.5);
    CHECK(peak(heard, 4800, 21600) == doctest::Approx(0.25 * 2).epsilon(0.01));
    CHECK(peak(heard, 28800, 45600) == doctest::Approx(0.25 * (1 + 64 / 127.)).epsilon(0.01));
    CHECK(peak(heard, 52800, 69600) == doctest::Approx(0.25).epsilon(0.01));
}

TEST_CASE("rack voices: a cable into a per-note parameter reaches each voice with its channel") {
    // C4 and C5 struck together from a track's MIDI through Notes; Notes'
    // poly pitch (0 and 1 octave) into Level by 0.25: per voice C4's amount
    // is 0 and C5's 0.25 * 1 * Level's range (2); otherwise both hear the
    // first voice's.
    auto build = [](bool perVoice) {
        model::Project project;
        project.setConsole9(false);
        model::EditTxn t(model::Session::create(project), 1);
        const Id channel = voicesChannel(t);
        const Id rack = t.create(model::Rack{channel, ""});
        const Id notes = voicesModule(t, rack, "com.suppleaudio.rack.notes");
        const Id sine = voicesPlugin(t, rack, perVoice);
        const Id out = voicesModule(t, rack, "com.suppleaudio.rack.out");
        for (const char* port : {"pitch", "gate", "velocity"})
            voicesCable(t, notes, port, sine, port);
        voicesCable(t, notes, "pitch", *t.preview().modules.find(sine)->fx, "3", 0.25);
        voicesCable(t, sine, "out_l", out, "l");
        voicesListen(t, out, channel);
        model::MidiSource src;
        src.sequence.ppq = 960;
        src.sequence.length = 960;
        src.sequence.notes = {{0, 960, 0, 60, 127, 0}, {0, 960, 0, 72, 127, 0}};
        const Id mi = t.create(src);
        model::Take take;
        take.source = mi;
        const Id tk = t.create(take);
        model::Item item;
        item.track = channel;
        item.position = 1;
        item.length = 1;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
        return requireValue(t.commit());
    };
    const double c4 = 261.6256, c5 = 523.2511;
    const auto perVoice = voicesRender(build(true), 1.5);
    const auto legacy = voicesRender(build(false), 1.5);
    const double a = amplitudeAt(perVoice, c4, 28800, 43200),
                 b = amplitudeAt(perVoice, c5, 28800, 43200);
    CHECK(a == doctest::Approx(0.25).epsilon(0.03));
    CHECK(b / a == doctest::Approx(1.5).epsilon(0.03));
    const double la = amplitudeAt(legacy, c4, 28800, 43200),
                 lb = amplitudeAt(legacy, c5, 28800, 43200);
    CHECK(lb / la == doctest::Approx(1.0).epsilon(0.03));
    CHECK(bool(perVoice == voicesRender(build(true), 1.5, 37)));
}

TEST_CASE("rack voices: a plugin module's note ids pass its stage unchanged") {
    // prepareNoteIds renumbers a chain's notes; a plugin module's stage keeps
    // the module's ids, so its expressions and amounts find their notes.
    using Event = host::Event;
    engine::detail::Stage st;
    st.ownNoteIds = true;
    st.blockEvents.reserve(64);
    st.sourceIds.reserve(64);
    st.pendingVoices.reserve(8);
    st.nextNoteId = 500;
    auto event = [](Event::Kind kind, std::int32_t id, std::uint32_t time) {
        Event e;
        e.kind = kind;
        e.noteId = id;
        e.time = time;
        e.key = 62;
        return e;
    };
    Event expression = event(Event::Kind::NoteExpression, 7, 0);
    expression.paramId = CLAP_NOTE_EXPRESSION_TUNING;
    expression.value = 0.3;
    Event amount = event(Event::Kind::ParamMod, 7, 0);
    amount.paramId = 3;
    amount.value = 0.5;
    Event badVelocity = event(Event::Kind::NoteOn, 9, 4);
    badVelocity.velocity = std::nan("");
    st.blockEvents = {event(Event::Kind::NoteOn, 7, 0), expression, amount, badVelocity,
                      event(Event::Kind::NoteOff, 7, 12)};
    engine::detail::prepareNoteIds(st);
    REQUIRE(st.blockEvents.size() == 4);
    CHECK(st.blockEvents[0].noteId == 7);
    CHECK(st.blockEvents[1].kind == Event::Kind::NoteExpression);
    CHECK(st.blockEvents[1].noteId == 7);
    CHECK(st.blockEvents[2].noteId == 7);
    CHECK(st.blockEvents[3].kind == Event::Kind::NoteOff);
    CHECK(st.blockEvents[3].noteId == 7);
    CHECK(st.nextNoteId == 500);
    CHECK(st.voiceDropped == 0);
}

TEST_CASE_FIXTURE(app_test::AppRig, "rack voices: per_voice is a plugin module's one knob") {
    run("track.add", "{}");
    run("rack.add", R"({"track": "tr_1"})");
    auto added = run("module.add", R"({"rack": "rk_1",
        "plugin": "com.suppleaudio.test.voice-sine", "params": {"per_voice": true}})");
    const std::string module = added["module"].asString();
    CHECK(added["inputs"].asArray().size() == 10);
    CHECK(added["knobs"].asArray().empty());
    auto paramsOf = [&] {
        auto got = run("rack.get", R"({"rack": "rk_1"})");
        for (auto& m : got["modules"].asArray())
            if (m.find("module")->asString() == module)
                return m.find("params") ? *m.find("params") : json::Value::object();
        FAIL("no module");
        return json::Value();
    };
    {
        auto params = paramsOf();
        CHECK(params.asObject().size() == 1);
        CHECK(params.find("per_voice")->asBool());
    }
    auto setParams = [&](json::Value params) {
        return json::Value::object({{"module", module}, {"params", std::move(params)}});
    };
    run("module.set", setParams(json::Value::object({{"per_voice", false}})));
    CHECK(paramsOf().asObject().empty());  // the default is not written
    auto wrongKey = refusal("module.set", setParams(json::Value::object({{"gain", 1}})));
    CHECK(wrongKey.code == "rack.param");
    CHECK(wrongKey.path == "/args/params/gain");
    auto notSwitch = refusal("module.set", setParams(json::Value::object({{"per_voice", 1}})));
    CHECK(notSwitch.code == "rack.param");
    // rack.patch takes it too, and a pressure cable goes to the module's port.
    auto patched = run("rack.patch", R"({"rack": "rk_1", "modules": {
        "keys": {"type": "notes"},
        "synth": {"plugin": "com.suppleaudio.test.voice-sine", "params": {"per_voice": true}}},
        "cables": [["keys.pressure", "synth.pressure"], ["keys.gate", "synth.gate"]]})");
    const std::string synth = patched["modules"]["synth"].asString();
    bool pressureToPort = false;
    auto rack = run("rack.get", R"({"rack": "rk_1"})");
    for (auto& c : rack["cables"].asArray())
        pressureToPort |= c.find("to")->asString() == synth + ".pressure";
    CHECK(pressureToPort);
}

TEST_CASE("rack voices: per_voice switched while a note is held waits for its release" *
          doctest::description("rt")) {
    // The switch lands 12000 frames into the first note (48000..96000); the
    // second note (144000..192000) is the first struck after it. Late in a
    // note (bar phase 0.8..0.9) a gliding voice is near key 70.2 (about 94
    // cycles in 0.2 s) and a keyed one holds key 66 (74).
    constexpr std::int64_t kSwitch = 60000, kTotal = 196000;
    const double glide = 440 * std::pow(2.0, 1.2 / 12) * 0.2,
                 held = 440 * std::pow(2.0, -3.0 / 12) * 0.2;
    auto lateIn = [](std::size_t note) {
        return std::pair<std::size_t, std::size_t>(note + 28800, note + 38400);
    };
    for (const bool from : {false, true}) {
        CAPTURE(from);
        const auto first = barVoice(from);
        const auto x = playSwitched(first, withPerVoice(first, !from), kSwitch, kTotal);
        const auto [a0, a1] = lateIn(48000);
        const auto [b0, b1] = lateIn(144000);
        // The held note keeps its addressing: Level is neither lost (0.2:
        // the keyed note without the global amount) nor doubled (0.4: the
        // per-note amount and the global one), and its pitch keeps (or
        // keeps not) gliding as it was struck.
        CHECK(peak(x, kSwitch + 1000, 94000) == doctest::Approx(0.3).epsilon(0.02));
        CHECK(crossings(x, a0, a1) == doctest::Approx(from ? glide : held).epsilon(0.04));
        // The next strike takes the new mode, at the same level.
        CHECK(peak(x, 144000, 190000) == doctest::Approx(0.3).epsilon(0.02));
        CHECK(crossings(x, b0, b1) == doctest::Approx(from ? held : glide).epsilon(0.04));
        // Before the switch it played as its mode does.
        CHECK(peak(x, 48000, kSwitch) == doctest::Approx(0.3).epsilon(0.02));
    }
}

TEST_CASE("rack voices: a held voice's pressure returns to 0 when its cable goes" *
          doctest::description("rt")) {
    // One note held from the start, pressed fully (0.2 * (1 + 1) = 0.4);
    // its pressure cable is removed while it sounds, the plug-in instance
    // and the module surviving: the note goes back to 0.2, by key and by note.
    for (const bool perVoice : {false, true}) {
        CAPTURE(perVoice);
        model::Project project;
        project.setConsole9(false);
        model::EditTxn t(model::Session::create(project), 1);
        const Id channel = voicesChannel(t);
        const Id rack = t.create(model::Rack{channel, ""});
        const Id transport = voicesModule(t, rack, "com.suppleaudio.rack.transport");
        const Id sine = voicesPlugin(t, rack, perVoice);
        const Id out = voicesModule(t, rack, "com.suppleaudio.rack.out");
        voicesCable(t, transport, "playing", sine, "gate");
        const Id press = voicesCable(t, transport, "playing", sine, "pressure");
        voicesCable(t, sine, "out_l", out, "l");
        voicesListen(t, out, channel);
        const auto pressed = requireValue(t.commit());
        model::EditTxn edit(pressed, 2);
        edit.remove<model::Cable>(press);
        const auto released = requireValue(edit.commit());
        constexpr std::int64_t kCut = 24000;
        const auto x = playSwitched(pressed, released, kCut, 72000);
        CHECK(peak(x, 4800, kCut) == doctest::Approx(0.4).epsilon(0.02));
        CHECK(peak(x, 48000, 72000) == doctest::Approx(0.2).epsilon(0.02));
        // Still one note: the cable going struck nothing.
        CHECK(crossings(x, 48000, 57600) == doctest::Approx(52.3).epsilon(0.04));
    }
}

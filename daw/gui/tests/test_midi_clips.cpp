// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor on a launcher clip: its loop, its own key and chords, its
// take's envelopes and take FX lanes, and an audio clip's waveform.
#include <doctest/doctest.h>
#include "midi_fixture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <thread>

#include "arrange/clip_context_edit.h"
#include "midi/midi_editor.h"
#include "supple/audio/audio_file.h"
#include "supple/json/write.h"
#include "supple/params/params.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"
#include "supple/views/chord_field.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;
using gui::test::kTest;

TEST_CASE("MIDI editor: a clip's take envelopes and take FX parameters get lanes in clip beats") {
    Fixture f(
        {SUPPLE_SESSION_CLAP_DIR, std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"});
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","name":"Riff",)"
                               R"("notation":"voice v; 1: D4:q F4:q r:h | 2: G4:w"})")
            .find("clip")
            ->asString();
    const model::Id take = *f.app->head().clips.find(*model::Id::parse(clip))->activeTake;
    // A stock effect with a continuous parameter on the clip's take, and a
    // stock instrument for the take envelopes later (partial builds lack them).
    std::string fxId, key, name, instrument;
    const json::Value listed = f.exec("plugin.list", "{}");
    for (const json::Value& p : listed.find("plugins")->asArray()) {
        const bool isInstrument = p.find("instrument") && p.find("instrument")->asBool();
        if (isInstrument) {
            if (instrument.empty()) instrument = p.find("id")->asString();
            continue;
        }
        if (!fxId.empty()) continue;
        auto added =
            f.dispatcher->execute({"fx.add",
                                   json::parse(R"({"take":")" + take.str() + R"(","plugin":")" +
                                               p.find("id")->asString() + R"("})")
                                       .value(),
                                   kTest});
        if (!added) continue;
        const std::string id = (*added)["fx"].asString();
        const json::Value d = f.exec("fx.describe", R"({"fx":")" + id + R"(","full":true})");
        bool found = false;
        if (const json::Value* ps = d.find("params"); ps && ps->isObject())
            for (const auto& m : ps->asObject()) {
                auto desc = params::fromDescription(m.key, m.value);
                if (!desc || (*desc)->spec.type != params::Type::Float ||
                    ((*desc)->spec.flags & (params::kReadonly | params::kHidden)))
                    continue;
                fxId = id;
                key = m.key;
                name = (*desc)->name.empty() ? m.key : (*desc)->name;
                found = true;
                break;
            }
        if (!found) f.exec("fx.remove", R"({"fx":")" + id + R"("})");
    }
    if (fxId.empty() || instrument.empty()) {
        MESSAGE("skipped: no stock effect with a continuous parameter or no instrument");
        return;
    }
    REQUIRE(f.editor->open(clip));
    f.frame();
    auto& s = f.editor->state();
    CHECK(s.envLanes.empty());
    const model::FxInstance& fx = *f.app->head().fx.find(*model::Id::parse(fxId));
    const std::string effect = fx.label.empty() ? fx.plugin.name : fx.label;
    // Without an instrument in the take FX the take envelopes are offered
    // disabled, and the menu says why; the effect's parameters are listed.
    {
        REQUIRE(f.root->click("midi.lanes"));
        f.root->frame(false);
        ui::Node* menu = f.root->find("midi.lanes.menu");
        REQUIRE(menu);
        std::map<std::string, bool> enabled;
        for (const auto& m : ui::menuItems(*menu))
            if (!m.separator) enabled[m.label] = m.enabled;
        f.root->closePopup();
        CHECK(enabled.at("Take volume") == false);
        CHECK(enabled.at("Take envelopes need an instrument in Take FX") == false);
        CHECK(enabled.at(effect + ": parameters…"));
    }
    // The parameter list makes its envelope: one point at the clip's start
    // at the parameter's value now, and a lane in clip beats.
    f.pickLane(effect + ": parameters…");
    ui::Node* params = f.root->find("midi.lanes.params");
    REQUIRE(params);
    std::function<void()> pick;
    for (const auto& m : ui::menuItems(*params))
        if (m.label == name) pick = m.run;
    REQUIRE(pick);
    f.root->closePopup();
    pick();
    f.frame();
    REQUIRE(s.envLanes.size() == 1);
    const model::Id env = s.envLanes[0].env;
    CHECK(s.envLanes[0].title == effect + " · " + name + " (take)");
    const auto points = [&] { return f.app->head().envelopes.find(env)->points; };
    REQUIRE(points().size() == 1);
    CHECK(points()[0].pos == 0);
    ui::Node* lane = f.root->find("midi.env." + env.str());
    REQUIRE(lane);
    CHECK(lane->visible);
    CHECK(lane->bounds().h > 40);
    // A click in the lane's upper quarter at beat 4 adds a point there, three
    // quarters up the parameter's curve; one undo step.
    const views::EnvScale scale = s.envLanes[0].scale;
    const auto s0 = f.steps();
    const ui::Rect r = lane->bounds();
    const float top = r.y + 14, bottom = r.bottom() - 4;
    const auto yAt = [&](double norm) {
        return bottom - static_cast<float>(norm) * (bottom - top);
    };
    const auto xAt = [&](double beat) { return f.at(beat, 60).x; };
    f.click({xAt(4), yAt(0.75)});
    REQUIRE(points().size() == 2);
    CHECK(points()[1].pos == doctest::Approx(4));
    CHECK(scale.toNorm(points()[1].value) == doctest::Approx(0.75).epsilon(0.05));
    CHECK(f.steps() == s0 + 1);
    // Dragged to beat 6 (snapped to the grid), then past the clip's end: it
    // stops at the end, beat 8.
    f.pointer(ui::PointerEvent::Type::Down, {xAt(4), yAt(0.75)});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(6.02), yAt(0.5)});
    f.pointer(ui::PointerEvent::Type::Up, {xAt(6.02), yAt(0.5)});
    REQUIRE(points().size() == 2);
    CHECK(points()[1].pos == doctest::Approx(6));
    CHECK(scale.toNorm(points()[1].value) == doctest::Approx(0.5).epsilon(0.05));
    f.pointer(ui::PointerEvent::Type::Down, {xAt(6), yAt(0.5)});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(11), yAt(0.5)});
    f.pointer(ui::PointerEvent::Type::Up, {xAt(11), yAt(0.5)});
    CHECK(points()[1].pos == doctest::Approx(8));
    f.snapshot("midi-editor-clip-lanes.png");
    // Alt+click on a point removes it (a right-click opens the lane's menu).
    f.click({xAt(8), yAt(0.5)}, {.mods = ui::kAlt});
    f.frame();
    CHECK(points().size() == 1);
    // A press in the lane deselects the notes, on the screen too.
    s.selected = {0};
    f.root->damageAll();
    f.frame();
    const ui::Point first{xAt(0), yAt(scale.toNorm(points()[0].value))};
    f.pointer(ui::PointerEvent::Type::Down, first);
    CHECK(s.selected.empty());
    const auto partial = f.root->readBack();
    f.root->damageAll();
    f.root->frame(false);
    CHECK(partial.rgba == f.root->readBack().rgba);
    f.pointer(ui::PointerEvent::Type::Up, first);
    // With an instrument in the take FX, the take's volume has a lane: before
    // the effect's, at 0 dB.
    f.exec("fx.add",
           R"({"take":")" + take.str() + R"(","plugin":")" + instrument + R"(","index":0})");
    f.frame();
    const model::FxInstance& synthFx =
        *f.app->head().fx.find(f.app->head().takes.find(take)->chain.front());
    const std::string synth = synthFx.label.empty() ? synthFx.plugin.name : synthFx.label;
    f.pickLane("Take volume");
    REQUIRE(s.envLanes.size() == 2);
    CHECK(s.envLanes[0].title == "Volume (take)");
    CHECK(s.envLanes[1].env == env);
    const model::Id volumeEnv = s.envLanes[0].env;
    const model::Envelope& volume = *f.app->head().envelopes.find(volumeEnv);
    CHECK(volume.target == model::EnvTarget{take, "volume"});
    REQUIRE(volume.points.size() == 1);
    CHECK(volume.points[0].value == doctest::Approx(0));
    CHECK(f.lanesMenu() ==
          std::vector<std::string>{
              "[x] Velocity", "[x] CC 1 mod", "CC 7 volume", "CC 10 pan", "CC 11 expression",
              "CC 64 sustain", "Finger pressure", "[x] Take volume", "Take pan", "Take mute",
              // The instrument (first in the chain), then the effect.
              synth + ": parameters…", "[x] " + effect + " · " + name, effect + ": parameters…"});
    // "hide" in a lane's header hides it; the envelope stays and still plays.
    ui::Node* volumeLane = f.root->find("midi.env." + volumeEnv.str());
    REQUIRE(volumeLane);
    const ui::Rect vr = volumeLane->bounds();
    f.click({vr.x + 10, vr.y + 10});
    REQUIRE(s.envLanes.size() == 1);
    CHECK(s.envLanes[0].env == env);
    CHECK_FALSE(f.root->find("midi.env." + volumeEnv.str()));
    const model::Envelope* hidden = f.app->head().envelopes.find(volumeEnv);
    REQUIRE(hidden);
    CHECK_FALSE(hidden->visible);
    CHECK(hidden->active);
    // An item's take lanes are on the timeline, not in its roll.
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK(s.envLanes.empty());
    CHECK_FALSE(f.root->find("midi.env." + env.str()));
    CHECK(f.lanesMenu().size() == 7);
}

TEST_CASE("MIDI editor: a clip's roll marks its end as an audio clip's pane does") {
    // Shaded past the end over the grid, a line and "end".
    Fixture f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add",
               R"({"track":")" + track +
                   R"(","scene":"sc_1","name":"Riff","notation":"voice v; 1: C4:q D4:q r:h"})")
            .find("clip")
            ->asString();
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.pixelsPerBeat = 60;
    s.scrollBeat = -0.25;
    f.frame();
    // One bar: the end at beat 4, in view.
    REQUIRE(s.endMarkX);
    CHECK(*s.endMarkX == doctest::Approx(static_cast<double>(f.at(4, 60).x)).epsilon(0.001));
    f.golden("midi-clip-end-dark.png");
    // Scrolled so the end is left of the view: no mark.
    s.scrollBeat = 6;
    f.root->damageAll();  // the state set from here: nothing asked for the repaint
    f.frame();
    CHECK_FALSE(s.endMarkX);
    // An item's roll marks its end the same way.
    REQUIRE(f.editor->open(f.item));
    s.scrollBeat = s.itemLength - 2;
    f.root->damageAll();
    f.frame();
    REQUIRE(s.endMarkX);
    CHECK(*s.endMarkX ==
          doctest::Approx(static_cast<double>(f.at(s.itemLength, 60).x)).epsilon(0.001));
}

TEST_CASE("MIDI editor: a clip in another key than the project's: degrees preview what commits") {
    // The preview counts by the clip's own key, as the engine commits. Here
    // the project is in C major and the clip in Eb major: D4 dragged one row
    // up, to Eb4, is one degree in Eb major, and none in C major (Eb4 is as
    // near D4 as E4 there).
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"C","scale":"major"})");
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add",
               R"({"track":")" + track +
                   R"(","scene":"sc_1","name":"Riff",)"
                   R"("notation":"voice v; 1: C4:q D4:q r:h","context":"1: key Eb major ~:w"})")
            .find("clip")
            ->asString();
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.scrollBeat = -0.25;
    s.topPitch = 72;
    f.frame();
    CHECK(f.editor->keyText() == "Eb major");
    CHECK(harmony::spell(63, s.keyAt(1.0)) == "Eb4");
    ui::Toggle* key = f.editor->keyButton();
    REQUIRE(key->enabled);
    const ui::Rect box = key->bounds();
    f.click({box.x + box.w / 2, box.y + box.h / 2});
    REQUIRE(s.degrees);
    auto pitch = [&](int i) {
        const json::Value notes = f.exec("midi.notes", R"({"item":")" + clip + R"("})")["notes"];
        return static_cast<int>(notes.at(static_cast<std::size_t>(i)).find("pitch")->asInt());
    };
    // A drag from D4 one row up: the preview counts in Eb major (Eb4, one
    // degree), and the commit lands where the preview showed.
    f.pointer(ui::PointerEvent::Type::Down, f.at(1.5, 62));
    f.pointer(ui::PointerEvent::Type::Move, f.at(1.5, 63));
    CHECK(s.dDegrees == 1);
    f.pointer(ui::PointerEvent::Type::Up, f.at(1.5, 63));
    CHECK(pitch(1) == 63);
    // The arrow goes by the same key: Eb4 up one degree is F4.
    f.root->key(SDLK_UP, 0);
    f.frame();
    CHECK(pitch(1) == 65);
    // The clip's context cleared: degree mode goes off, and the status line
    // says why (midi.edit would refuse with midi.no_key).
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    f.exec("clip.set", R"({"clip":")" + clip + R"(","context":""})");
    f.frame();
    CHECK_FALSE(s.degrees);
    CHECK_FALSE(key->enabled);
    CHECK(f.editor->keyText() == "No key");
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("the clip has no key") != std::string::npos);
}

// A looped clip plays its loop window of the content, so its context (in clip
// beats) is read through the window. Its context: C major and C at clip beat
// 0, Eb major and Eb at clip beat 1; it is two beats long and loops content
// beats 2 to 4, so a D4 at content beat 2.5 sounds at clip beat 0.5, in C, and
// one at 3.5 at clip beat 1.5, in Eb.
static std::string loopedClip(Fixture& f) {
    f.exec("key.set", R"({"at":0,"tonic":"A","scale":"minor"})");
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","name":"Loop",)"
                               R"("notation":"voice v; 1: r:h r:e D4:e r:e D4:e",)"
                               R"("context":"1: key C major {C}:q key Eb major {Eb}:h."})")
            .find("clip")
            ->asString();
    f.exec("clip.set",
           R"({"clip":")" + clip + R"(","length":2,"loop":{"on":true,"start":2,"length":2}})");
    return clip;
}

TEST_CASE(
    "MIDI editor: a looped clip's key is read through its loop: degrees preview what "
    "commits") {
    Fixture f;
    if (!f.ok) return;
    const std::string clip = loopedClip(f);
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.scrollBeat = -0.25;
    s.topPitch = 72;
    f.frame();
    const auto tonic = [&](double beat) {
        const auto key = s.keyAt(beat);
        return key ? harmony::printPitchClass(key->tonic) : std::string("none");
    };
    CHECK(tonic(2.5) == "C");
    CHECK(tonic(3.5) == "Eb");
    // The strip shows the clip's points on the content they sound over.
    REQUIRE(s.keyMarks.size() == 2);
    CHECK(s.keyMarks[0].beat == doctest::Approx(2.0));
    CHECK(s.keyMarks[1].beat == doctest::Approx(3.0));
    REQUIRE(s.chords.size() == 2);
    CHECK(s.chords[0].beat == doctest::Approx(2.0));
    CHECK(s.chords[1].beat == doctest::Approx(3.0));
    CHECK(s.contextEnd == doctest::Approx(4.0));
    // Outside the key: Eb4 at 2.5 is outside C major, at 3.5 inside Eb major.
    gui::RollNote eb;
    eb.pitch = 63;
    eb.start = 2.5;
    CHECK(s.outsideKey(eb));
    eb.start = 3.5;
    CHECK_FALSE(s.outsideKey(eb));
    // Degrees: the preview counts in the key midi.edit commits in.
    ui::Toggle* key = f.editor->keyButton();
    REQUIRE(key->enabled);
    const ui::Rect box = key->bounds();
    f.click({box.x + box.w / 2, box.y + box.h / 2});
    REQUIRE(s.degrees);
    auto pitch = [&](int i) {
        const json::Value notes = f.exec("midi.notes", R"({"item":")" + clip + R"("})")["notes"];
        return static_cast<int>(notes.at(static_cast<std::size_t>(i)).find("pitch")->asInt());
    };
    // D4 at 2.5, in C major: two rows up is E4, one degree.
    f.pointer(ui::PointerEvent::Type::Down, f.at(2.6, 62));
    f.pointer(ui::PointerEvent::Type::Move, f.at(2.6, 64));
    CHECK(s.dDegrees == 1);
    f.pointer(ui::PointerEvent::Type::Up, f.at(2.6, 64));
    CHECK(pitch(0) == 64);
    // D4 at 3.5, in Eb major: one row up is Eb4, one degree.
    f.pointer(ui::PointerEvent::Type::Down, f.at(3.6, 62));
    f.pointer(ui::PointerEvent::Type::Move, f.at(3.6, 63));
    CHECK(s.dDegrees == 1);
    f.pointer(ui::PointerEvent::Type::Up, f.at(3.6, 63));
    CHECK(pitch(1) == 63);
}

TEST_CASE("MIDI editor: a looped clip's chords and keys drag inside its loop") {
    Fixture f;
    if (!f.ok) return;
    const std::string clip = loopedClip(f);
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.scrollBeat = -0.25;
    s.grid = 0.5;
    f.frame();
    ui::Node* strip = f.root->find("midi.bars");
    REQUIRE(strip);
    const float chordRow = strip->bounds().y + 24 + 9, keyRow = strip->bounds().y + 24 + 18 + 9;
    const auto x = [&](double beat) { return f.at(beat, 60).x; };
    const auto points = [&] {
        std::vector<std::pair<double, std::string>> out;
        for (const model::ContextPoint& p :
             f.app->head().clips.find(*model::Id::parse(clip))->context)
            out.emplace_back(p.beat,
                             p.type == model::ContextType::Key ? "key " + p.tonic : p.symbol);
        return out;
    };
    auto drag = [&](double from, double to, float y, unsigned mods = 0) {
        f.pointer(ui::PointerEvent::Type::Down, {x(from + 0.1), y}, {.mods = mods});
        f.pointer(ui::PointerEvent::Type::Move, {x(from + 0.1 + (to - from) / 2), y},
                  {.mods = mods});
        f.pointer(ui::PointerEvent::Type::Move, {x(to + 0.1), y}, {.mods = mods});
        f.pointer(ui::PointerEvent::Type::Up, {x(to + 0.1), y}, {.mods = mods});
        f.frame();
    };
    // The Eb major key, shown at content beat 3 (clip beat 1), to content
    // 3.5: clip beat 1.5.
    drag(3, 3.5, keyRow);
    CHECK(points() == std::vector<std::pair<double, std::string>>{
                          {0, "key C"}, {0, "C"}, {1, "Eb"}, {1.5, "key Eb"}});
    // The C chord Alt-copied from content 2 to 2.5: clip beat 0.5.
    drag(2, 2.5, chordRow, ui::kAlt);
    CHECK(points() == std::vector<std::pair<double, std::string>>{
                          {0, "key C"}, {0, "C"}, {0.5, "C"}, {1, "Eb"}, {1.5, "key Eb"}});
    // Before the loop the clip never sounds: refused, nothing moved.
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    drag(3, 1, chordRow);
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("inside its loop") != std::string::npos);
    CHECK(points().size() == 5);
}

TEST_CASE("clip context axis: the roll reads each note's key where midi.edit does") {
    // Pins the roll's reading (gui::ClipContextAxis, clipKeySpans) against
    // the engine's (model::ClipWindow, through midi.edit's
    // transpose_degrees): a D4 every half beat of eight content beats, in a
    // clip six beats long looping content 2 to 5 twice, keyed C major at
    // clip beats 0 and 3 and Eb major at 1 and 4, so each pass reads alike.
    // Notes before and after the window never sound and read the clip at
    // their content beat, kept inside it.
    Fixture f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    std::string notes = "voice v; 1:";
    for (int i = 0; i < 8; ++i) notes += " D4:e";
    notes += " | 2:";
    for (int i = 0; i < 8; ++i) notes += " D4:e";
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track + R"(","scene":"sc_1","notation":")" + notes +
                               R"(","context":"1: key C major ~:q key Eb major ~:h key C major )"
                               R"(~:q\n2: key Eb major ~:w"})")
            .find("clip")
            ->asString();
    f.exec("clip.set",
           R"({"clip":")" + clip + R"(","length":6,"loop":{"on":true,"start":2,"length":3}})");
    const model::Clip& c = *f.app->head().clips.find(*model::Id::parse(clip));
    const gui::ClipContextAxis axis = gui::clipContextAxis(f.app->head(), c);
    CHECK(axis.plays.all(3.5) == std::vector<double>{1.5, 4.5});
    CHECK(axis.plays.all(1.5).empty());
    REQUIRE(f.editor->open(clip));
    f.frame();
    const auto& s = f.editor->state();
    int sixtyThree = 0;
    for (int i = 0; i < 16; ++i) {
        const double content = 0.5 * i;
        const auto key = s.keyAt(content);
        REQUIRE(key);
        const auto expected = harmony::transposeDegrees(62, *key, 1);
        REQUIRE(expected);
        f.exec("midi.edit", R"({"item":")" + clip +
                                R"(","ops":[{"op":"transpose_degrees","notes":[)" +
                                std::to_string(i) + R"(],"degrees":1}]})");
        const json::Value after = f.exec("midi.notes", R"({"item":")" + clip + R"("})")["notes"];
        INFO("content beat " << content);
        CHECK(after.at(static_cast<std::size_t>(i)).find("pitch")->asInt() == *expected);
        sixtyThree += *expected == 63;
    }
    // Both keys were met: Eb4 (Eb major) and E4 (C major).
    CHECK(sixtyThree > 0);
    CHECK(sixtyThree < 16);
}

// An audio clip for the pane: eight decaying hits over two
// seconds, as a drum break, in the Verse scene on the Keys.
static std::string audioClip(Fixture& f) {
    audio::AudioData hits;
    hits.sampleRate = 48000;
    hits.channels.assign(1, std::vector<float>(96000, 0.0f));
    for (std::size_t i = 0; i < hits.channels[0].size(); ++i) {
        const double t = static_cast<double>(i % 12000) / 48000;
        hits.channels[0][i] =
            static_cast<float>(0.8 * std::exp(-t * 18) * std::sin(static_cast<double>(i) * 0.09));
    }
    const auto wav = f.dir / "break.wav";
    REQUIRE(audio::writeWav(wav, hits));
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    auto add = json::Value::object(
        {{"track", track}, {"scene", "sc_1"}, {"name", "Break"}, {"audio_file", wav.string()}});
    return f.exec("clip.add", *json::write(add))["clip"].asString();
}

// Frames until the pane's waveform has its peaks. The deadline only guards
// a hang: the peak worker can take seconds under a parallel ctest.
static void settleWave(Fixture& f) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < deadline) {
        f.root->damageAll();
        f.frame();
        if (!f.editor->state().wavePending && f.editor->state().waveColumns > 0) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    FAIL("the waveform's peaks never arrived");
}

TEST_CASE("MIDI editor: an audio clip opens as its take's waveform in seconds, its end marked") {
    Fixture f;
    if (!f.ok) return;
    peaks::PeakService peaks(f.dir / "peaks", [](std::function<void()>) {});
    f.editor->setPeaks(&peaks);
    const std::string clip = audioClip(f);
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    CHECK(s.audio);
    CHECK(s.itemLength == doctest::Approx(2.0));  // seconds, the clip's unit
    REQUIRE(s.wave);
    CHECK(s.wave->label == "Take 1");
    s.pixelsPerBeat = 300;  // seconds on this axis
    s.scrollBeat = -0.1;
    settleWave(f);
    // Only what an audio clip has: the title, Snap (its lanes' seconds grid),
    // the key button, Lanes, Close; no grid lengths, Quantize, notation,
    // event list, velocity or CC.
    const std::string title = f.root->find("midi.title")->valueText();
    CHECK(title == "Audio · Keys — Break · clip · 2.00 s");
    for (const char* id : {"midi.grid.1/4", "midi.quantize", "midi.notation.toggle",
                           "midi.list.toggle", "midi.notation", "midi.velocity", "midi.cc"}) {
        INFO(id);
        CHECK_FALSE(f.root->find(id)->visible);
    }
    for (const char* id : {"midi.snap", "midi.key", "midi.lanes", "midi.close", "midi.roll"}) {
        INFO(id);
        CHECK(f.root->find(id)->visible);
    }
    CHECK(f.editor->keyText() == "No key");
    CHECK(f.editor->keyButton()->enabled);  // it sets the clip's key
    f.golden("audio-clip-pane-dark.png");
    // A press on the waveform edits nothing; the note actions do nothing.
    const auto version = f.app->head().version;
    const ui::Rect roll = f.root->find("midi.roll")->bounds();
    f.click({roll.x + 100, roll.y + 60});
    f.actions->invoke("ui.midi.quantize");
    CHECK(f.app->head().version == version);
    // A MIDI item again: the roll, its controls and the notation are back.
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK_FALSE(s.audio);
    for (const char* id :
         {"midi.grid.1/4", "midi.snap", "midi.notation.toggle", "midi.notation", "midi.velocity"}) {
        INFO(id);
        CHECK(f.root->find(id)->visible);
    }
    // Alt+E reopens the audio clip it had last.
    REQUIRE(f.editor->open(clip));
    f.editor->close();
    f.actions->invoke("ui.midi.toggle");
    CHECK(f.editor->state().item == clip);

    f.editor->setPeaks(nullptr);
}

TEST_CASE("MIDI editor: an audio clip's hits and stretch markers are dragged on its waveform") {
    Fixture f;
    if (!f.ok) return;
    peaks::PeakService peaks(f.dir / "peaks", [](std::function<void()>) {});
    f.editor->setPeaks(&peaks);
    const std::string clip = audioClip(f);
    const model::Id take = *f.app->head().clips.find(*model::Id::parse(clip))->activeTake;
    const auto markers = [&] { return f.app->head().takes.find(take)->stretchMarkers; };
    f.exec("take.hits.set", R"({"take":")" + take.str() + R"(","positions":[0.5,1.25]})");
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    const auto view = [&] {
        s.pixelsPerBeat = 300;  // seconds on this axis, a snap line each tenth
        s.scrollBeat = -0.1;
        f.frame();
    };
    view();
    const auto at = [&](double seconds) {
        return ui::Point{f.at(seconds, 60).x, f.centre(f.editor->roll()).y};
    };
    const auto drag = [&](double from, double to, unsigned mods = 0) {
        const auto steps = f.steps();
        f.drag(at(from), at(to), {.mods = mods});
        CHECK(f.steps() == steps + 1);
        view();
    };
    SUBCASE("in a clip that plays its audio once in a period") {
        CHECK(f.root->find("midi.roll")->cursorAt(at(.5)) == ui::Cursor::ResizeHorizontal);
        CHECK(f.root->find("midi.roll")->cursorAt(at(.6)) == ui::Cursor::Arrow);
        drag(.5, .62);  // to the line
        REQUIRE(markers().size() == 3);
        CHECK(markers()[1].sourcePos == .5);
        CHECK(markers()[1].itemPos == doctest::Approx(.6));
        drag(.6, .67, ui::kAlt);  // beside it, and the same marker
        REQUIRE(markers().size() == 3);
        CHECK(markers()[1].itemPos == doctest::Approx(.67).epsilon(.01));
        // A hit that isn't a marker is where the map has it.
        drag(.67, .8);
        drag(.8 + .75 * 1.2 / 1.5, 1.2);
        REQUIRE(markers().size() == 4);
        CHECK(markers()[2].sourcePos == 1.25);
        CHECK(markers()[2].itemPos == doctest::Approx(1.2));
        settleWave(f);
        gui::test::snapshot(*f.root, "audio-clip-warp.png");
        // A press elsewhere is no edit, and neither is one that is let go where it was.
        const auto steps = f.steps();
        f.drag(at(.3), at(.4));
        f.click(at(.8));
        CHECK(f.steps() == steps);
    }
    SUBCASE("in any pass of a loop of a part") {
        f.exec("clip.set",
               R"({"clip":")" + clip + R"(","loop":{"on":true,"start":0.25,"length":0.5}})");
        view();
        REQUIRE(s.wave->marks.size() == 4);  // the hit at .5, a quarter into each pass
        drag(.75, .85);
        CHECK(markers()[1].sourcePos == .5);
        CHECK(markers()[1].itemPos == doctest::Approx(.65));  // of the take, .25 before the loop
        // It stays in its pass, whose end is a marker already.
        f.hold(at(.4), at(1.6));
        REQUIRE(s.warp);
        CHECK(s.warp->at == doctest::Approx(.5));
        f.pointer(Fixture::Pointer::Up, at(.45));
        CHECK_FALSE(s.warp);
    }
    SUBCASE("in any pass of a loop of the whole audio") {
        f.exec("clip.set",
               R"({"clip":")" + clip + R"(","loop":{"on":true,"start":0,"length":2},"length":4})");
        view();
        REQUIRE(s.wave->marks.size() == 4);
        drag(2.5, 2.7);
        REQUIRE(markers().size() == 3);
        CHECK(markers()[1].sourcePos == .5);
        CHECK(markers()[1].itemPos == doctest::Approx(.7));
        CHECK(s.wave->marks.back().at == doctest::Approx(2.7));
    }
    SUBCASE("from the menu") {
        f.editor->audioEdits = [](model::Id) {
            return std::vector<ui::MenuItem>{{.label = "Quantize audio…"}};
        };
        f.click(at(.9), {.button = 3});
        gui::test::snapshot(*f.root, "audio-clip-menu.png");
        const auto rows = ui::menuItems(*f.root->find("midi.wave.menu"));
        REQUIRE(rows.size() == 3);
        CHECK(rows[2].label == "Quantize audio…");
        const auto add = rows[0].run;  // the rows go with the menu
        f.root->closePopup();
        add();
        REQUIRE(markers().size() == 3);
        CHECK(markers()[1].itemPos == doctest::Approx(.9).epsilon(.01));
        CHECK(markers()[1].sourcePos == doctest::Approx(markers()[1].itemPos));
    }
    f.editor->setPeaks(nullptr);
}

TEST_CASE("MIDI editor: a modulated clip take FX parameter gets its lane, band and live value") {
    // A route's lane on a clip's take FX is in clip
    // time, as its envelopes are; without an envelope it draws the parameter's
    // value and the band, takes no press, and hides with its header.
    Fixture f(
        {SUPPLE_SESSION_CLAP_DIR, std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"});
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","name":"Riff",)"
                               R"("notation":"voice v; 1: D4:q F4:q r:h | 2: G4:w"})")
            .find("clip")
            ->asString();
    const model::Id take = *f.app->head().clips.find(*model::Id::parse(clip))->activeTake;
    auto added = f.dispatcher->execute(
        {"fx.add", json::parse(R"({"take":")" + take.str() + R"(","plugin":"Hickory"})").value(),
         kTest});
    if (!added) {
        MESSAGE("skipped: no Hickory in this build");
        return;
    }
    const std::string fx = (*added)["fx"].asString();
    const json::Value d = f.exec("fx.describe", R"({"fx":")" + fx + R"(","full":true})");
    std::string key, name;
    if (const json::Value* ps = d.find("params"); ps && ps->isObject())
        for (const auto& m : ps->asObject()) {
            const json::Value* mod = m.value.find("modulatable");
            auto desc = params::fromDescription(m.key, m.value);
            if (key.empty() && mod && mod->asBool() && desc &&
                (*desc)->spec.type == params::Type::Float) {
                key = m.key;
                name = (*desc)->name.empty() ? m.key : (*desc)->name;
            }
        }
    if (key.empty()) {
        MESSAGE("skipped: Hickory has no modulatable float parameter in this build");
        return;
    }
    // The feed the app gives from the arrange: no source is 0..1 here, and
    // the live offsets as the engine would report them.
    const views::UnipolarSource unipolar;
    std::map<model::Id, double> live;
    f.editor->setModulation(&unipolar, &live);
    REQUIRE(f.editor->open(clip));
    f.frame();
    auto& s = f.editor->state();
    CHECK(s.envLanes.empty());
    const std::string route =
        f.exec("modulate", R"({"target":{"fx":")" + fx + R"(","param":")" + key +
                               R"("},"source":"lfo","depth":0.2})")["modulation"]
            .asString();
    f.frame();
    REQUIRE(s.envLanes.size() == 1);
    const gui::RollEnvLane lane = s.envLanes[0];
    CHECK(lane.modOnly);
    CHECK(lane.target == model::EnvTarget{*model::Id::parse(fx), key});
    CHECK(lane.key() == "midi.mod." + fx + "." + key);
    ui::Node* node = f.root->find(lane.key());
    REQUIRE(node);
    CHECK(node->visible);
    f.root->damageAll();
    f.root->frame(false);
    CHECK(s.lanesBanded.contains(lane.key()));
    CHECK_FALSE(s.lanesLive.contains(lane.key()));  // stopped: no live value
    // The Lanes menu lists it, checked; so does the effect's parameter list.
    {
        REQUIRE(f.root->click("midi.lanes"));
        f.root->frame(false);
        ui::Node* menu = f.root->find("midi.lanes.menu");
        REQUIRE(menu);
        bool listed = false;
        for (const auto& m : ui::menuItems(*menu))
            if (m.label == "Hickory · " + name) listed = m.checked;
        f.root->closePopup();
        CHECK(listed);
    }
    // Playing: the live value at the playhead (the engine's offset there).
    live[*model::Id::parse(route)] = 0.1;
    s.playheadBeat = s.itemPosition + 2;
    f.root->damageAll();
    f.root->frame(false);
    CHECK(s.lanesLive.contains(lane.key()));
    f.snapshot("midi-editor-clip-mod-lane.png");
    live.clear();
    s.playheadBeat = -1;
    // The parameter list has it checked.
    auto paramRow = [&]() -> std::pair<std::function<void()>, bool> {
        f.pickLane("Hickory: parameters…");
        ui::Node* params = f.root->find("midi.lanes.params");
        REQUIRE(params);
        std::pair<std::function<void()>, bool> row{nullptr, false};
        for (const auto& item : ui::menuItems(*params))
            if (item.label == name) row = {item.run, item.checked};
        f.root->closePopup();
        return row;
    };
    CHECK(paramRow().second);
    // A press there (a click, a drag) adds nothing and asks for nothing:
    // there is no envelope to add a point to.
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    const auto s0 = f.steps();
    const ui::Rect r = node->bounds();
    f.click({f.at(4, 60).x, r.y + r.h / 2});
    f.drag({f.at(2, 60).x, r.y + r.h / 2}, {f.at(5, 60).x, r.y + 20});
    CHECK(f.steps() == s0);
    CHECK(f.app->head().envelopes.size() == 0);
    CHECK(said.empty());
    // Its header's hide turns the route's lane off, one undo step; the route
    // plays on.
    f.click({r.x + 8, r.y + 10});
    CHECK(f.steps() == s0 + 1);
    const model::Modulation* m = f.app->head().modulations.find(*model::Id::parse(route));
    REQUIRE(m);
    CHECK_FALSE(m->lane);
    CHECK(m->enabled);
    CHECK(s.envLanes.empty());
    CHECK(f.root->find(lane.key()) == nullptr);
    // Shown again from the parameter list: the route's lane, no envelope.
    auto [pick, checked] = paramRow();
    REQUIRE(pick);
    CHECK_FALSE(checked);
    pick();
    f.frame();
    CHECK(said.empty());
    CHECK(f.app->head().modulations.find(*model::Id::parse(route))->lane);
    CHECK(f.app->head().envelopes.size() == 0);
    REQUIRE(s.envLanes.size() == 1);
    CHECK(s.envLanes[0].modOnly);
    // With an envelope on it too (made from the timeline's side, say), the
    // lane is the envelope's, with the band under its curve; hiding it hides
    // both, so no modulation-only lane is left behind.
    f.exec("env.add",
           R"({"fx":")" + fx + R"(","param":")" + key + R"(","points":[{"beat":0,"value":0.5}]})");
    f.frame();
    REQUIRE(s.envLanes.size() == 1);
    CHECK_FALSE(s.envLanes[0].modOnly);
    const std::string envKey = s.envLanes[0].key();
    f.root->damageAll();
    f.root->frame(false);
    CHECK(s.lanesBanded.contains(envKey));
    ui::Node* envNode = f.root->find(envKey);
    REQUIRE(envNode);
    const ui::Rect er = envNode->bounds();
    f.click({er.x + 8, er.y + 10});
    CHECK_FALSE(f.app->head().modulations.find(*model::Id::parse(route))->lane);
    CHECK(s.envLanes.empty());
}

TEST_CASE("MIDI editor: an audio clip's Lanes menu and clip-time lanes are in seconds") {
    // The golden includes the name and the Time knob's initial value.
    Fixture f({std::filesystem::path(SUPPLE_SESSION_CLAP_DIR) / "Bracken.clap"});
    if (!f.ok) return;
    peaks::PeakService peaks(f.dir / "peaks", [](std::function<void()>) {});
    f.editor->setPeaks(&peaks);
    const std::string clip = audioClip(f);
    const model::Id take = *f.app->head().clips.find(*model::Id::parse(clip))->activeTake;
    // A stock effect with a continuous parameter on the clip's take.
    std::string fxId, name;
    const json::Value listed = f.exec("plugin.list", "{}");
    for (const json::Value& p : listed.find("plugins")->asArray()) {
        if (!fxId.empty() || (p.find("instrument") && p.find("instrument")->asBool())) continue;
        auto added =
            f.dispatcher->execute({"fx.add",
                                   json::parse(R"({"take":")" + take.str() + R"(","plugin":")" +
                                               p.find("id")->asString() + R"("})")
                                       .value(),
                                   kTest});
        if (!added) continue;
        const std::string id = (*added)["fx"].asString();
        const json::Value d = f.exec("fx.describe", R"({"fx":")" + id + R"(","full":true})");
        if (const json::Value* ps = d.find("params"); ps && ps->isObject())
            for (const auto& m : ps->asObject()) {
                auto desc = params::fromDescription(m.key, m.value);
                if (!desc || (*desc)->spec.type != params::Type::Float ||
                    ((*desc)->spec.flags & (params::kReadonly | params::kHidden)))
                    continue;
                fxId = id;
                name = (*desc)->name.empty() ? m.key : (*desc)->name;
                break;
            }
        if (fxId.empty()) f.exec("fx.remove", R"({"fx":")" + id + R"("})");
    }
    if (fxId.empty()) {
        MESSAGE("skipped: no stock effect with a continuous parameter");
        return;
    }
    const model::FxInstance& fx = *f.app->head().fx.find(*model::Id::parse(fxId));
    const std::string effect = fx.label.empty() ? fx.plugin.name : fx.label;
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.pixelsPerBeat = 300;
    s.scrollBeat = -0.1;
    f.frame();
    // No velocity or CC rows; an audio take's envelopes need no instrument.
    {
        REQUIRE(f.root->click("midi.lanes"));
        f.root->frame(false);
        ui::Node* menu = f.root->find("midi.lanes.menu");
        REQUIRE(menu);
        std::map<std::string, bool> enabled;
        for (const auto& m : ui::menuItems(*menu))
            if (!m.separator) enabled[m.label] = m.enabled;
        f.root->closePopup();
        CHECK(enabled == std::map<std::string, bool>{{"Take volume", true},
                                                     {"Take pan", true},
                                                     {"Take mute", true},
                                                     {effect + ": parameters…", true}});
    }
    // Take volume: an envelope with a point at the clip's start, in seconds.
    f.pickLane("Take volume");
    f.frame();
    REQUIRE(s.envLanes.size() == 1);
    CHECK(s.envLanes[0].title == "Volume (take)");
    const model::Id volume = s.envLanes[0].env;
    const auto points = [&](model::Id env) { return f.app->head().envelopes.find(env)->points; };
    REQUIRE(points(volume).size() == 1);
    CHECK(points(volume)[0].pos == 0);
    // The lanes snap to a seconds grid set by the zoom: 0.1 s at 300 px a
    // second, so a click at 1.23 s adds a point at 1.2 s, not on a beat.
    ui::Node* lane = f.root->find("midi.env." + volume.str());
    REQUIRE(lane);
    const ui::Rect r = lane->bounds();
    const float y = r.y + 14 + (r.bottom() - 4 - r.y - 14) / 2;
    auto click = [&](double seconds) {
        f.click({f.at(seconds, 60).x, y});
        f.frame();
    };
    CHECK(s.audioGrid() == doctest::Approx(0.1));
    click(1.23);
    REQUIRE(points(volume).size() == 2);
    CHECK(points(volume)[1].pos == doctest::Approx(1.2));
    // Zoomed in to 1000 px a second the grid is 0.02 s.
    s.pixelsPerBeat = 1000;
    s.scrollBeat = 1.0;
    f.frame();
    CHECK(s.audioGrid() == doctest::Approx(0.02));
    click(1.333);
    REQUIRE(points(volume).size() == 3);
    CHECK(points(volume)[2].pos == doctest::Approx(1.34));
    // Snap off (the title says so): a click lands where it is.
    REQUIRE(f.root->click("midi.snap"));
    f.frame();
    CHECK(f.root->find("midi.title")->valueText().ends_with("· snap off"));
    click(1.457);
    REQUIRE(points(volume).size() == 4);
    CHECK(points(volume)[3].pos == doctest::Approx(1.457).epsilon(0.002));
    REQUIRE(f.root->click("midi.snap"));
    s.pixelsPerBeat = 300;
    s.scrollBeat = -0.1;
    f.frame();
    // The effect's parameter: its envelope is in time (an audio clip's FX),
    // its lane under the take's.
    f.pickLane(effect + ": parameters…");
    ui::Node* params = f.root->find("midi.lanes.params");
    REQUIRE(params);
    std::function<void()> pick;
    for (const auto& m : ui::menuItems(*params))
        if (m.label == name) pick = m.run;
    REQUIRE(pick);
    f.root->closePopup();
    pick();
    f.frame();
    REQUIRE(s.envLanes.size() == 2);
    CHECK(s.envLanes[0].env == volume);
    CHECK(s.envLanes[1].title == effect + " · " + name + " (take)");
    const model::Envelope& drive = *f.app->head().envelopes.find(s.envLanes[1].env);
    CHECK(drive.timebase == model::Timebase::Time);
    REQUIRE(drive.points.size() == 1);
    CHECK(drive.points[0].pos == 0);
    settleWave(f);
    f.golden("audio-clip-lanes-dark.png");
    f.editor->setPeaks(nullptr);
}

TEST_CASE("MIDI editor: an audio clip's key button sets its one key point") {
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"A","scale":"minor"})");
    const std::string clip = audioClip(f);
    const model::Id id = *model::Id::parse(clip);
    // Nothing open yet: Alt+E opens the audio clip picked in the launcher
    // (before the MIDI item it would open otherwise).
    f.selection.selectClips(gui::test::ids({clip}));
    f.actions->invoke("ui.midi.toggle");
    CHECK(f.editor->state().item == clip);
    f.editor->close();
    REQUIRE(f.editor->open(clip));
    f.frame();
    auto& s = f.editor->state();
    const auto context = [&] { return f.app->head().clips.find(id)->context; };
    // The button opens the clip's key menu; it never turns degrees on.
    auto menu = [&] {
        REQUIRE(f.root->click("midi.key"));
        f.root->frame(false);
        ui::Node* m = f.root->find("midi.key.menu");
        REQUIRE(m);
        std::map<std::string, std::function<void()>> rows;
        for (const auto& item : ui::menuItems(*m))
            if (!item.separator) rows[item.label] = item.run;
        f.root->closePopup();
        CHECK_FALSE(s.degrees);
        CHECK_FALSE(f.editor->keyButton()->on());
        return rows;
    };
    auto type = [&](const char* typed) {
        f.root->frame(false);
        f.root->text(typed);
        f.root->key(SDLK_RETURN);
        f.frame();
    };
    auto rows = menu();
    CHECK(rows.size() == 2);
    REQUIRE(rows.contains("Key…"));
    REQUIRE(rows.contains("Take from the project at bar 1"));
    // Key…: the field starts from the project's key; D minor becomes the
    // clip's key at 0, written as bar 1 of holds.
    rows.at("Key…")();
    REQUIRE(f.root->find("midi-key-field"));
    CHECK(f.root->find("midi-key-field")->valueText() == "A minor");
    type("D minor");
    CHECK_FALSE(f.root->popupOpen());
    REQUIRE(context().size() == 1);
    CHECK(context()[0].type == model::ContextType::Key);
    CHECK(context()[0].beat == 0);
    CHECK(context()[0].tonic == "D");
    CHECK(f.editor->keyText() == "D minor");
    // What the button sent, which the engine read back to the point above.
    CHECK(gui::clipLeadSheet(context(), *f.app->head().timeMap, 0.0) == "1: key D minor ~:w\n");
    // A bad key is refused into the status line, the field kept.
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    menu().at("Key…")();
    type("H major");  // the field's text is selected: it is replaced
    CHECK(f.root->popupOpen());
    REQUIRE(said.size() == 1);
    f.root->closePopup();
    // Remove key D minor: none; Take from the project: A minor again.
    rows = menu();
    REQUIRE(rows.contains("Remove key D minor"));
    rows.at("Remove key D minor")();
    f.frame();
    CHECK(context().empty());
    CHECK(f.editor->keyText() == "No key");
    menu().at("Take from the project at bar 1")();
    f.frame();
    REQUIRE(context().size() == 1);
    CHECK(context()[0].tonic == "A");
    CHECK(f.editor->keyText() == "A minor");
}

TEST_CASE("MIDI editor: a clip-time lane selects points, moves them together, shapes them") {
    // As the timeline's lanes: a click selects, Ctrl+click
    // adds, a drag moves the selection, the menu shapes it, Delete removes it.
    Fixture f;
    if (!f.ok) return;
    const std::string clip = audioClip(f);  // its take envelopes need no instrument
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.pixelsPerBeat = 300;
    s.scrollBeat = -0.1;
    f.frame();
    f.pickLane("Take volume");
    REQUIRE(s.envLanes.size() == 1);
    const model::Id env = s.envLanes[0].env;
    f.exec("env.points.set",
           R"({"env":")" + env.str() +
               R"(","points":[{"seconds":0,"value":0},{"seconds":0.5,"value":-6},)"
               R"({"seconds":1,"value":-6},{"seconds":1.5,"value":0}]})");
    f.frame();
    const views::EnvScale scale = s.envLanes[0].scale;
    ui::Node* lane = f.root->find("midi.env." + env.str());
    REQUIRE(lane);
    const ui::Rect r = lane->bounds();
    const float top = r.y + 14, bottom = r.bottom() - 4;
    const auto yAt = [&](double value) {
        return bottom - static_cast<float>(scale.toNorm(value)) * (bottom - top);
    };
    const auto at = [&](double seconds, double value) {
        return ui::Point{f.at(seconds, 60).x, yAt(value)};
    };
    const auto points = [&] { return f.app->head().envelopes.find(env)->points; };
    auto click = [&](ui::Point p, unsigned mods = 0) {
        f.click(p, {.mods = mods});
        f.frame();
    };
    // A click selects a point; Ctrl+click adds another; neither edits.
    const auto s0 = f.steps();
    click(at(0.5, -6));
    CHECK(s.envSel.size() == 1);
    click(at(1.0, -6), ui::kCtrl);
    CHECK(s.envSel.size() == 2);
    CHECK(f.steps() == s0);
    // Dragging one moves both by the same time (Shift: off the grid) and the
    // same share of the lane: one step.
    f.pointer(ui::PointerEvent::Type::Down, at(0.5, -6), {.mods = ui::kShift});
    f.pointer(ui::PointerEvent::Type::Move, at(0.6, -6), {.mods = ui::kShift});
    f.pointer(ui::PointerEvent::Type::Move, at(0.75, -6), {.mods = ui::kShift});
    f.pointer(ui::PointerEvent::Type::Up, at(0.75, -6), {.mods = ui::kShift});
    f.frame();
    REQUIRE(points().size() == 4);
    CHECK(points()[1].pos == doctest::Approx(0.75).epsilon(0.01));
    CHECK(points()[2].pos == doctest::Approx(1.25).epsilon(0.01));
    CHECK(points()[1].value == doctest::Approx(-6).epsilon(0.05));
    CHECK(points()[0].pos == 0);
    CHECK(points()[3].pos == doctest::Approx(1.5));
    CHECK(f.steps() == s0 + 1);
    CHECK(s.envSel.size() == 2);  // the selection follows its points
    // A press beside a point's centre moves nothing by itself: neither a
    // click with a pixel of travel nor a sideways drag changes the value.
    const auto before = points();
    const ui::Point beside{at(1.25, -6).x + 2, at(1.25, -6).y - 4};
    f.pointer(ui::PointerEvent::Type::Down, beside);
    f.pointer(ui::PointerEvent::Type::Move, {beside.x + 1, beside.y});
    f.pointer(ui::PointerEvent::Type::Up, {beside.x + 1, beside.y});
    f.frame();
    CHECK(points() == before);
    CHECK(f.steps() == s0 + 1);
    // One point alone stops at the point beside it.
    f.pointer(ui::PointerEvent::Type::Down, beside, {.mods = ui::kShift});
    f.pointer(ui::PointerEvent::Type::Move, {at(1.7, -6).x, beside.y}, {.mods = ui::kShift});
    f.pointer(ui::PointerEvent::Type::Up, {at(1.7, -6).x, beside.y}, {.mods = ui::kShift});
    f.frame();
    REQUIRE(points().size() == 4);
    CHECK(points()[2].pos == doctest::Approx(1.5));
    CHECK(points()[2].value == doctest::Approx(-6));
    f.exec("history.undo", "{}");
    f.frame();
    click(at(0.75, -6));
    click(at(1.25, -6), ui::kCtrl);
    // The lane's menu: Point shape… > Square shapes the two selected only.
    auto menu = [&](ui::Point p) {
        ui::PointerEvent right{ui::PointerEvent::Type::Down, p, 3};
        f.root->pointer(right);
        right.type = ui::PointerEvent::Type::Up;
        f.root->pointer(right);
        f.root->frame(false);
        ui::Node* m = f.root->find("midi.env.menu");
        REQUIRE(m);
        std::map<std::string, std::pair<bool, std::function<void()>>> rows;
        for (const auto& item : ui::menuItems(*m))
            if (!item.separator) rows[item.label] = {item.enabled, item.run};
        f.root->closePopup();
        return rows;
    };
    auto rows = menu(at(1.8, -12));
    for (const char* row :
         {"Insert point", "Select all points", "Delete points", "Point shape…", "Hide"}) {
        INFO(row);
        REQUIRE(rows.contains(row));
        CHECK(rows.at(row).first);
    }
    rows.at("Point shape…").second();
    ui::Node* shapes = f.root->find("midi.env.shape.menu");
    REQUIRE(shapes);
    std::function<void()> square;
    for (const auto& m : ui::menuItems(*shapes))
        if (m.label == "Square") square = m.run;
    REQUIRE(square);
    f.root->closePopup();
    square();
    f.frame();
    CHECK(points()[0].shape == model::PointShape::Linear);
    CHECK(points()[1].shape == model::PointShape::Square);
    CHECK(points()[2].shape == model::PointShape::Square);
    CHECK(points()[3].shape == model::PointShape::Linear);
    f.snapshot("midi-editor-lane-selection.png");
    // Delete removes the selected points, one step.
    const auto s1 = f.steps();
    f.root->key(SDLK_DELETE);
    f.frame();
    REQUIRE(points().size() == 2);
    CHECK(points()[1].pos == doctest::Approx(1.5));
    CHECK(f.steps() == s1 + 1);
    CHECK(s.envSel.empty());
    // Select all points, then a press on the waveform takes the selection away.
    menu(at(1.8, -12)).at("Select all points").second();
    CHECK(s.envSel.size() == 2);
    const ui::Rect roll = f.root->find("midi.roll")->bounds();
    click({roll.x + 80, roll.y + 40});
    CHECK(s.envSel.empty());
    // Without a selection, Delete points and Point shape… are disabled.
    rows = menu(at(1.8, -12));
    CHECK_FALSE(rows.at("Delete points").first);
    CHECK_FALSE(rows.at("Point shape…").first);
}

TEST_CASE("MIDI editor: a clip-time lane takes a marquee, and copies, cuts and pastes points") {
    // As the timeline's lanes: a right-drag or a Ctrl-drag from
    // empty space selects the points inside; the editor's keys and the lane's
    // menu copy, cut and paste them.
    Fixture f;
    if (!f.ok) return;
    const std::string clip = audioClip(f);
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.pixelsPerBeat = 300;
    s.scrollBeat = -0.1;
    f.frame();
    f.pickLane("Take volume");
    f.pickLane("Take pan");
    REQUIRE(s.envLanes.size() == 2);
    const model::Id volume = s.envLanes[0].env, pan = s.envLanes[1].env;
    f.exec("env.points.set",
           R"({"env":")" + volume.str() +
               R"(","points":[{"seconds":0,"value":0},{"seconds":0.5,"value":-6},)"
               R"({"seconds":1,"value":-6},{"seconds":1.5,"value":0}]})");
    f.frame();
    const ui::Rect r = f.root->find("midi.env." + volume.str())->bounds();
    const float top = r.y + 15, bottom = r.bottom() - 5;
    const auto x = [&](double seconds) { return f.at(seconds, 60).x; };
    const auto points = [&](model::Id env) { return f.app->head().envelopes.find(env)->points; };
    const auto s0 = f.steps();
    auto rightButton = [&](ui::PointerEvent::Type type, ui::Point p) {
        ui::PointerEvent e{type, p, 3};
        f.root->pointer(e);
        f.frame();
    };
    // A right-drag over 0.4-1.1 s takes the two points there, drawn while held.
    rightButton(ui::PointerEvent::Type::Down, {x(0.4), top});
    rightButton(ui::PointerEvent::Type::Move, {x(0.8), bottom});
    rightButton(ui::PointerEvent::Type::Move, {x(1.1), bottom});
    f.snapshot("midi-editor-lane-marquee.png");
    rightButton(ui::PointerEvent::Type::Up, {x(1.1), bottom});
    CHECK_FALSE(f.root->find("midi.env.menu"));  // a drag, not a click
    CHECK(s.envSel.size() == 2);
    CHECK(s.envSelLane == volume);
    // A Ctrl-drag from empty space adds the one at 1.5 s, and adds no point.
    f.pointer(ui::PointerEvent::Type::Down, {x(1.3), top}, {.mods = ui::kCtrl});
    f.pointer(ui::PointerEvent::Type::Move, {x(1.7), bottom}, {.mods = ui::kCtrl});
    f.pointer(ui::PointerEvent::Type::Up, {x(1.7), bottom}, {.mods = ui::kCtrl});
    f.frame();
    CHECK(s.envSel.size() == 3);
    CHECK(points(volume).size() == 4);
    CHECK(f.steps() == s0);
    // Ctrl+X takes them out, one step; Ctrl+V puts them back where they were.
    f.root->key(SDLK_X, ui::kCtrl);
    f.frame();
    REQUIRE(points(volume).size() == 1);
    CHECK(f.steps() == s0 + 1);
    f.root->key(SDLK_V, ui::kCtrl);
    f.frame();
    REQUIRE(points(volume).size() == 4);
    CHECK(points(volume)[1].pos == doctest::Approx(0.5));
    CHECK(points(volume)[2].value == doctest::Approx(-6));
    CHECK(points(volume)[3].pos == doctest::Approx(1.5));
    CHECK(s.envSel.size() == 3);  // the pasted points are the selection
    CHECK(f.steps() == s0 + 2);
    // The pan lane's menu (a right-click without a drag): Paste points at the
    // pointer, 0.2 s, keeping their offsets.
    const ui::Rect pr = f.root->find("midi.env." + pan.str())->bounds();
    ui::PointerEvent right{ui::PointerEvent::Type::Down, {x(0.2), pr.y + 30}, 3};
    f.root->pointer(right);
    right.type = ui::PointerEvent::Type::Up;
    f.root->pointer(right);
    f.root->frame(false);
    ui::Node* menu = f.root->find("midi.env.menu");
    REQUIRE(menu);
    std::map<std::string, std::pair<bool, std::function<void()>>> rows;
    for (const auto& item : ui::menuItems(*menu))
        if (!item.separator) rows[item.label] = {item.enabled, item.run};
    f.root->closePopup();
    for (const char* row : {"Copy points", "Cut points", "Paste points"}) {
        INFO(row);
        REQUIRE(rows.contains(row));
    }
    CHECK(rows.at("Paste points").first);
    rows.at("Paste points").second();
    f.frame();
    std::vector<double> at;
    for (const model::EnvPoint& p : points(pan)) at.push_back(p.pos);
    REQUIRE(at.size() >= 3);
    CHECK(std::count_if(at.begin(), at.end(), [](double v) { return std::abs(v - 0.2) < 1e-6; }) ==
          1);
    CHECK(std::count_if(at.begin(), at.end(), [](double v) { return std::abs(v - 0.7) < 1e-6; }) ==
          1);
    CHECK(std::count_if(at.begin(), at.end(), [](double v) { return std::abs(v - 1.2) < 1e-6; }) ==
          1);
    CHECK(s.envSelLane == pan);
    // A press on the waveform gives the keys back to the notes: no lane paste.
    const ui::Rect roll = f.root->find("midi.roll")->bounds();
    f.click({roll.x + 80, roll.y + 40});
    f.frame();
    CHECK_FALSE(s.envLastLane);
    const auto s1 = f.steps();
    f.root->key(SDLK_V, ui::kCtrl);
    f.frame();
    CHECK(f.steps() == s1);
}

TEST_CASE("MIDI editor: a clip's key and chords are edited in its roll") {
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"F","scale":"major"})");
    f.exec("chord.set", R"({"at":0,"symbol":"Bb"})");
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","name":"Riff",)"
                               R"("notation":"voice v; 1: D4:q F4:q r:h | 2: G4:w"})")
            .find("clip")
            ->asString();
    const model::Id id = *model::Id::parse(clip);
    REQUIRE(f.editor->open(clip));
    f.frame();
    auto& s = f.editor->state();
    const auto context = [&] { return f.app->head().clips.find(id)->context; };
    const auto text = [&] {
        const json::Value got = f.exec("midi.get", R"({"item":")" + clip + R"("})");
        const json::Value* c = got.find("context");
        const json::Value* t = c ? c->find("text") : nullptr;
        return t ? t->asString() : std::string();
    };
    auto type = [&](const char* typed) {
        f.root->frame(false);
        f.root->text(typed);
        f.root->key(SDLK_RETURN);
        f.frame();
    };
    ui::Node* strip = f.root->find("midi.bars");
    REQUIRE(strip);
    auto stripAt = [&](double beat) {
        const ui::Rect b = strip->bounds();
        return ui::Point{f.at(beat, 60).x, b.y + 8};
    };
    auto menuAt = [&](ui::Point at) {
        ui::PointerEvent right{ui::PointerEvent::Type::Down, at, 3};
        f.root->pointer(right);
        right.type = ui::PointerEvent::Type::Up;
        f.root->pointer(right);
        f.root->frame(false);
        ui::Node* m = f.root->find("midi.context.menu");
        REQUIRE(m);
        std::map<std::string, std::pair<bool, std::function<void()>>> rows;
        for (const auto& item : ui::menuItems(*m))
            if (!item.separator) rows[item.label] = {item.enabled, item.run};
        f.root->closePopup();
        return rows;
    };
    auto menu = [&](double beat) { return menuAt(stripAt(beat)); };
    // No context yet: Key…, Chord… and Take from the project; nothing to clear.
    auto rows = menu(0.5);
    REQUIRE(rows.contains("Key…"));
    REQUIRE(rows.contains("Chord…"));
    REQUIRE(rows.contains("Take from the project at bar 1"));
    CHECK_FALSE(rows.at("Clear context").first);
    // The key field: "D dorian" makes the clip's key at its start.
    rows.at("Key…").second();
    REQUIRE(f.root->find("midi-key-field"));
    CHECK(f.root->find("midi-key-field")->valueText() == "F major");  // the project's
    type("D dorian");
    CHECK_FALSE(f.root->popupOpen());
    REQUIRE(context().size() == 1);
    CHECK(context()[0].tonic == "D");
    CHECK(context()[0].scale == "dorian");
    CHECK(f.editor->keyText() == "D dorian");
    // A double-click on the strip of a clip with no chords starts its first,
    // at the grid beat there.
    f.click(stripAt(4.02), {.clicks = 2});
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText().empty());
    type("Gm7");
    CHECK_FALSE(f.root->popupOpen());
    REQUIRE(s.chords.size() == 1);
    CHECK(s.chords[0].beat == doctest::Approx(4));
    CHECK(s.chords[0].text == "Gm7");
    // The chord row is there now: a double-click on the chord holds it.
    f.frame();
    const float row = strip->bounds().y + 24 + 9;
    f.click({f.at(4.1, 60).x, row}, {.clicks = 2});
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText() == "Gm7");
    type("C7");
    REQUIRE(s.chords.size() == 1);
    CHECK(s.chords[0].text == "C7");
    // What the roll printed is the engine's own lead sheet for the clip.
    CHECK(text() == "1: key D dorian ~:w\n2: {C7}:w\n");
    CHECK(views::chordSymbolAt(f.app->head(), 4).empty());  // the project's are untouched
    // The menu over the chord removes it, and the key at the clip's start.
    rows = menuAt({f.at(4.1, 60).x, row});
    REQUIRE(rows.contains("Remove chord C7"));
    rows.at("Remove chord C7").second();
    CHECK(s.chords.empty());
    rows = menu(0.5);
    REQUIRE(rows.contains("Remove key D dorian"));
    rows.at("Remove key D dorian").second();
    CHECK(context().empty());
    CHECK_FALSE(f.editor->keyButton()->enabled);
    // Take from the project at the playhead: its key and chord there.
    menu(0.5).at("Take from the project at bar 1").second();
    REQUIRE(context().size() == 2);
    CHECK(f.editor->keyText() == "F major");
    REQUIRE(s.chords.size() == 1);
    CHECK(s.chords[0].text == "Bb");
    // A bad key is refused into the status line, and the field stays.
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    menu(0.5).at("Key…").second();
    type("Dorian");
    CHECK(f.root->popupOpen());
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("is not a key") != std::string::npos);
    f.root->closePopup();
    // Clear context: back to none, one undo step.
    const auto versions = f.steps();
    menu(0.5).at("Clear context").second();
    CHECK(context().empty());
    CHECK(f.steps() == versions + 1);
}

TEST_CASE("MIDI editor: a clip's chords and keys drag to another beat in its strip") {
    Fixture f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","name":"Riff",)"
                               R"("notation":"voice v; 1: D4:w | 2: G4:w",)"
                               R"("context":"1: key D dorian {Dm7}:h {G7}:h\n2: ~:w"})")
            .find("clip")
            ->asString();
    REQUIRE(f.editor->open(clip));
    auto& s = f.editor->state();
    s.scrollBeat = -0.25;
    s.grid = 0.5;
    f.frame();
    ui::Node* strip = f.root->find("midi.bars");
    REQUIRE(strip);
    // The bar numbers, the chord row and the key row.
    CHECK(strip->bounds().h == doctest::Approx(24 + 18 + 18));
    REQUIRE(s.keyMarks.size() == 1);
    CHECK(s.keyMarks[0].text == "D dorian");
    const float chordRow = strip->bounds().y + 24 + 9, keyRow = strip->bounds().y + 24 + 18 + 9;
    const auto x = [&](double beat) { return f.at(beat, 60).x; };
    const auto points = [&] {
        std::vector<std::pair<double, std::string>> out;
        for (const model::ContextPoint& p :
             f.app->head().clips.find(*model::Id::parse(clip))->context)
            out.emplace_back(p.beat,
                             p.type == model::ContextType::Key ? "key " + p.tonic : p.symbol);
        return out;
    };
    auto drag = [&](double from, double to, float y, unsigned mods = 0) {
        f.pointer(ui::PointerEvent::Type::Down, {x(from + 0.1), y}, {.mods = mods});
        f.pointer(ui::PointerEvent::Type::Move, {x(from + 0.1 + (to - from) / 2), y},
                  {.mods = mods});
        f.pointer(ui::PointerEvent::Type::Move, {x(to + 0.1), y}, {.mods = mods});
        f.pointer(ui::PointerEvent::Type::Up, {x(to + 0.1), y}, {.mods = mods});
        f.frame();
    };
    // G7 from beat 2 to beat 5, on the grid: one step.
    auto v = f.steps();
    drag(2, 5, chordRow);
    CHECK(points() ==
          std::vector<std::pair<double, std::string>>{{0, "key D"}, {0, "Dm7"}, {5, "G7"}});
    CHECK(f.steps() == v + 1);
    // Alt copies: Dm7 again at beat 4, the first kept.
    drag(0, 4, chordRow, ui::kAlt);
    CHECK(points() == std::vector<std::pair<double, std::string>>{
                          {0, "key D"}, {0, "Dm7"}, {4, "Dm7"}, {5, "G7"}});
    // The key from the clip's start to its second bar: no key at the start
    // now, so the key button has none.
    drag(0, 4, keyRow);
    CHECK(points() == std::vector<std::pair<double, std::string>>{
                          {0, "Dm7"}, {4, "key D"}, {4, "Dm7"}, {5, "G7"}});
    CHECK(f.editor->keyText() == "No key");
    // Past the clip's end it is refused into the status line, nothing moved.
    std::vector<std::string> said;
    f.notices.onError = [&](const std::string& message) { said.push_back(message); };
    v = f.steps();
    drag(5, 9, chordRow);
    CHECK(f.steps() == v);
    REQUIRE(said.size() == 1);
    CHECK(said[0].rfind("Context: ", 0) == 0);
    CHECK(points().size() == 4);
    // A click without a move changes nothing, and a double-click still edits.
    drag(5, 5, chordRow);
    CHECK(f.steps() == v);
    f.click({x(5.1), chordRow}, {.clicks = 2});
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText() == "G7");
}

TEST_CASE("MIDI editor: a clip opens with all its notes in view under its taller strip") {
    // The strip grows a chord row and a key row for a clip with a context;
    // the roll centres the notes in the height it will have, not the height
    // it had before the strip grew (the lowest note was cut off once).
    Fixture f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip = f.exec("clip.add", R"({"track":")" + track +
                                                    R"(","scene":"sc_1","name":"Wide",)"
                                                    R"("notation":"voice v; 1: D4:q F#5:q r:h",)"
                                                    R"("context":"1: key C major {C}:h {Am}:h"})")
                                 .find("clip")
                                 ->asString();
    REQUIRE(f.editor->open(clip));
    f.frame();
    const auto& s = f.editor->state();
    const ui::Rect roll = f.root->find("midi.roll")->bounds();
    const double rows = static_cast<double>(roll.h / s.rowHeight);
    INFO("top " << s.topPitch << " rows " << rows);
    // F#5 (78) and D4 (62) both have their whole row inside the roll.
    CHECK(s.topPitch >= 78);
    CHECK(s.topPitch - rows + 1 <= 62);
}

TEST_CASE("clip context edit: the printed lead sheet covers the clip's bars in the meters") {
    model::ContextPoint key;
    key.type = model::ContextType::Key;
    key.tonic = "Eb";
    key.scale = "harmonic_minor";
    model::ContextPoint chord;
    chord.type = model::ContextType::Chord;
    chord.beat = 2;
    chord.symbol = "Cm";
    model::ContextPoint rest;
    rest.type = model::ContextType::Chord;
    rest.beat = 5;
    const time::TimeMap map;  // 4/4
    const auto points = gui::withContextPoint(gui::withContextPoint({chord, rest}, key), chord);
    REQUIRE(points.size() == 3);
    CHECK(points[0].type == model::ContextType::Key);
    CHECK(gui::clipLeadSheet(points, map, 12) ==
          "1: key Eb harmonic_minor ~:h {Cm}:h\n2: ~:q r:h.\n3: ~:w\n");
    CHECK(gui::clipLeadSheet({}, map, 4).empty());
    CHECK(gui::withContextPoint(points, chord, true).size() == 2);
}

TEST_CASE("MIDI editor: a clip laid in another key shows its notes outside the key") {
    // Items keep no link to their clip, so the item's roll shows the mismatch
    // by what it can see: notes outside the key at their beat.
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"A","scale":"minor"})");
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","name":"Riff",)"
                               R"("notation":"voice k; 1: D4:q F#4:q A4:q C#5:q",)"
                               R"("context":"1: key D major ~:w"})")
            .find("clip")
            ->asString();
    // In its own key, the clip has none outside it.
    REQUIRE(f.editor->open(clip));
    f.frame();
    auto& s = f.editor->state();
    for (const gui::RollNote& n : s.notes) CHECK_FALSE(s.outsideKey(n));
    CHECK(f.root->find("midi.title")->valueText().find("outside") == std::string::npos);
    // Laid in A minor (the engine warns context.mismatch): F#4 and C#5 are
    // outside A minor, outlined, and the title counts them.
    const json::Value laid = f.exec(
        "item.add", R"({"track":")" + track + R"(","position":16,"clip":")" + clip + R"("})");
    bool warned = false;
    if (const json::Value* w = laid.find("warnings"))
        for (const json::Value& e : w->asArray())
            warned |= e.find("code") && e.find("code")->asString() == "context.mismatch";
    CHECK(warned);
    REQUIRE(f.editor->open(laid.find("item")->asString()));
    f.frame();
    std::vector<int> outside;
    for (const gui::RollNote& n : s.notes)
        if (s.outsideKey(n)) outside.push_back(n.pitch);
    CHECK(outside == std::vector<int>{66, 73});
    CHECK(f.root->find("midi.title")->valueText().find("· 2 outside A minor") != std::string::npos);
    // Drums (channel 10) are never counted.
    const std::string drums =
        f.exec("item.add", R"({"track":")" + track +
                               R"(","position":24,"notation":"voice d ch 10; 1: C#2:q D#2:q r:h"})")
            .find("item")
            ->asString();
    REQUIRE(f.editor->open(drums));
    f.frame();
    CHECK(f.root->find("midi.title")->valueText().find("outside") == std::string::npos);
}

TEST_CASE("MIDI editor: a launcher clip opens at beat 0 in its own key and chords") {
    Fixture f;
    if (!f.ok) return;
    // The project is in Eb major, then A major, with chords. A clip has no
    // place in time: it reads only its own context, never the project's.
    f.exec("key.set", R"({"at":0,"tonic":"Eb","scale":"major"})");
    f.exec("key.set", R"({"at":2,"tonic":"A","scale":"major"})");
    f.exec("chord.set", R"({"at":0,"symbol":"Ebmaj7"})");
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    // Without a context: no key, no chords, no degrees.
    const json::Value bare = f.exec(
        "clip.add", R"({"track":")" + track +
                        R"(","scene":"sc_1","name":"Bare","notation":"voice v; 1: D4:q r:q r:h"})");
    REQUIRE(f.editor->open(bare.find("clip")->asString()));
    f.frame();
    auto& s = f.editor->state();
    CHECK(s.clip);
    CHECK_FALSE(s.keyAt(0.0));
    CHECK(s.chords.empty());
    CHECK_FALSE(f.editor->keyButton()->enabled);
    CHECK(f.root->find("midi.bars")->bounds().h == doctest::Approx(24));  // no chord row
    // With one: G minor, a chord change at its second bar; the project's keys
    // and chords play no part.
    f.exec("scene.add", R"({"name":"Chorus"})");
    const json::Value made = f.exec(
        "clip.add",
        R"({"track":")" + track +
            R"(","scene":"sc_2","name":"Riff","notation":"voice v; 1: D4:q F4:q r:h | 2: G4:w",)"
            R"("context":"1: key G minor {Gm}:w\n2: {Cm}:w"})");
    const std::string clip = made.find("clip")->asString();
    REQUIRE(f.editor->open(clip));
    f.frame();
    CHECK(s.clip);
    CHECK(s.itemPosition == 0);
    CHECK(s.itemLength == doctest::Approx(8));  // two 4/4 bars
    CHECK(s.notes.size() == 3);
    REQUIRE(s.keys.size() == 1);
    REQUIRE(s.keyAt(5.0));
    CHECK(harmony::spell(70, s.keyAt(5.0)) == "Bb4");  // G minor's spelling
    CHECK(s.keyAt(5.0)->scale == harmony::Scale::Minor);
    REQUIRE(s.chords.size() == 2);
    CHECK(s.chords[0].text == "Gm");
    CHECK(s.chords[1].beat == doctest::Approx(4));
    CHECK(s.chords[1].text == "Cm");
    CHECK(f.root->find("midi.bars")->bounds().h > 24);  // the chord row
    CHECK(f.editor->keyButton()->enabled);
    CHECK(f.editor->keyText() == "G minor");
    // Edits go to the clip's own take.
    REQUIRE(
        f.editor->edit(json::parse(R"([{"op":"add","pitch":72,"start":4,"length":1}])").value()));
    f.frame();
    CHECK(s.notes.size() == 4);
    const auto owner = gui::midiOwner(f.app->head(), clip);
    REQUIRE(owner);
    CHECK(owner->source->sequence.notes.size() == 4);
    // The clip removed: the editor closes, as for an item.
    f.exec("clip.remove", R"({"clip":")" + clip + R"("})");
    f.frame();
    CHECK_FALSE(f.editor->isOpen());
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An instrument on a track, opened as code and put back.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

TEST_CASE("music editor: a selected track instrument returns with the player's current sound") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto made = f.addVoice();
    auto fx = made["fx"];
    auto other = f.addVoice()["fx"];
    f.setRing(fx, .42);
    auto before = f.read(fx);
    auto twin = f.read(other);
    auto version = f.app->head().version;
    f.selection.selectTracks(ids({made["track"].asString()}));
    f.actions->invoke("ui.music.instrument");
    REQUIRE(f.panel->isOpen());
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.text("music.write") == "Update voice");
    REQUIRE(f.code().text() == before["source"].asString());
    CHECK(f.text("music.ctrl.1.value") == "0.42");
    CHECK(f.music->draftKey().empty());
    CHECK_FALSE(f.node("music.mix").visible);
    CHECK_FALSE(f.node("music.target").enabled);
    gui::test::snapshot(f.r(), "music-track-voice.png");
    f.click("music.preview");
    f.settle();
    CHECK(f.app->audition().status().playing);
    f.change("sine(pitch)", "triangle(pitch)");
    REQUIRE(f.node("music.write").enabled);
    REQUIRE(f.app->head().version == version);
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    auto after = f.read(fx);
    REQUIRE(f.app->head().version == version + 1);
    CHECK(after["fx_hash"] != before["fx_hash"]);
    CHECK(after["source"].asString() == f.code().text());
    CHECK(f.read(other)["fx_hash"] == twin["fx_hash"]);
    CHECK(f.music->draftKey().empty());
    CHECK(f.app->head().items.empty());
    f.click("music.write");  // unchanged
    f.settle();
    CHECK(f.app->head().version == version + 1);
    f.exec("history.undo");
    f.settle();
    CHECK(f.read(fx)["fx_hash"] == before["fx_hash"]);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.code().text() == after["source"].asString());
    f.exec("history.redo");
    f.settle();
    CHECK(f.node("music.write").enabled);
    f.change("triangle(pitch)", "saw(pitch)");
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().version == version + 2);
    CHECK(f.read(fx)["source"].asString() == f.code().text());
}

TEST_CASE("music editor: the instrument being opened stays the one when a merge renumbers it") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    // Two players that sound alike, each called the same on its branch.
    f.exec("branch.create", Value::object({{"name", "idea"}}));
    const auto theirs = f.addVoice()["fx"];
    f.exec("branch.switch", Value::object({{"name", "main"}}));
    const auto fx = f.addVoice()["fx"];
    REQUIRE(fx == theirs);
    f.exec("branch.merge", Value::object({{"from", "main"}, {"into", "idea"}}));
    f.holdJobs = true;
    REQUIRE(f.music->fromInstrument(*model::Id::parse(fx.asString())));
    const auto now =
        f.exec("branch.merge", Value::object({{"from", "idea"}}))["renumbered"][fx.asString()];
    REQUIRE(now.isString());
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.text("music.write") == "Update voice");
    f.change("sine(pitch)", "saw(pitch)");
    f.click("music.write");
    f.settle();
    CHECK(f.read(now)["source"].asString() == f.code().text());
    CHECK(f.read(theirs)["source"].asString().find("saw(") == std::string::npos);
}

TEST_CASE("music editor: a revised instrument keeps unsaved score text and a test phrase") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f(true);
    if (!f.music) return;
    auto made = f.addVoice();
    auto fx = made["fx"];
    f.openVoice(fx);
    auto original = f.code().text();
    f.click("music.add-phrase");
    f.settle();
    REQUIRE(f.code().text().find("play(voice,") != std::string::npos);
    gui::test::snapshot(f.r(), "music-track-voice-small.png");
    f.change("sine(pitch)", "square(pitch)");
    auto full = f.code().text();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text() == full);
    CHECK_FALSE(f.music->draftKey().empty());
    auto saved = f.read(fx)["source"].asString();
    CHECK(saved != original);
    CHECK(saved.find("square(pitch)") != std::string::npos);
    CHECK(saved.find("play(") == std::string::npos);
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    CHECK(f.text("music.write") == "Create item");
    CHECK(f.code().text() == full);
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.read(fx)["source"].asString() == saved);
}

TEST_CASE("music editor: another client revising a track instrument never takes over the draft") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    f.change("sine(pitch)", "saw(pitch)");
    auto mine = f.code().text();
    SUBCASE("before Update") { f.setRing(fx, .5); }
    SUBCASE("after Update before the panel polls") {
        f.click("music.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
        f.setRing(fx, .5);
    }
    auto theirs = f.read(fx);
    auto version = f.app->head().version;
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text() == mine);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.text("music.status").find("changed") != std::string::npos);
    f.type(mine + "\n-- still mine");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.app->head().version == version);
    f.click("music.draft");
    f.choose("Reload track instrument");
    f.settle();
    REQUIRE(f.r().find("music.confirm"));
    f.click("music.discard");
    f.settle();
    CHECK(f.node("music.write").enabled);
    CHECK(f.code().text() == theirs["source"].asString());
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music editor: an installed recording stays available for a second revision and a take") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto made = f.addVoice(true);
    auto fx = made["fx"];
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    auto sample = f.read(fx)["input"]["hash"];
    f.openVoice(fx);
    CHECK(f.text("music.material") == "Track sample…");
    f.change("0.23", "0.33");
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.material") == "Track sample…");
    CHECK(f.read(fx)["input"]["hash"] == sample);
    f.change("0.33", "0.41");
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["source"].asString().find("0.41") != std::string::npos);
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    CHECK(f.text("music.material") == "Track sample…");
    f.type(f.code().text() + "\nplay(voice,0,60,1)");
    f.settle();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.material") == "Saved recording…");
    CHECK(f.exec("music.get", Value::object({{"item", "it_2"}}))["recipe"]["input"]["hash"] ==
          sample);
}

TEST_CASE(
    "music editor: installed voice updates take a pending knob and leave later typing alone") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto made = f.addVoice();
    auto fx = made["fx"];
    f.openVoice(fx);
    auto old = f.code().text();
    f.exec("fx.set", Value::object({{"fx", fx}, {"label", "Glass left"}, {"wet", 67}}));
    f.settle();
    f.fill("music.ctrl.1.value", ".53");
    f.click("music.write");
    REQUIRE_FALSE(f.music->jobId().empty());
    f.type("-- keep this line\n" + old);
    f.settle();
    INFO(f.diagnostic("music.status"));
    auto adjusted = f.read(fx);
    CHECK(adjusted["source"].asString().find("0.53") != std::string::npos);
    CHECK(f.code().text().starts_with("-- keep this line"));
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.node("music.write").enabled);
    auto current = f.app->head().fx.find(*model::Id::parse(fx.asString()));
    REQUIRE(current);
    CHECK(current->label == "Glass left");
    CHECK(current->wet == 67);
    f.click("music.write");
    f.settle();
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.read(fx)["source"] == adjusted["source"]);
}

TEST_CASE("music editor: installed voice guards a changed recording in the local history") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto fx = f.addVoice(true)["fx"];
    auto material = f.read(fx)["input"]["hash"];
    auto b = f.exec(
        "music.write",
        Value::object({{"name", "Bell"}, {"new_track", true}, {"source", "emit(sine(713),0,.5)"}}));
    auto bell = f.exec("music.get", Value::object({{"item", b["item"]}}))["recipe"]["output_hash"];
    REQUIRE(bell != material);
    f.openVoice(fx);
    f.click("music.material");
    f.choose("Bell   ·   it_2");
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.read(fx)["input"]["hash"] == bell);
    CHECK(f.text("music.material") == "Track sample…");
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    REQUIRE(f.text("music.material") == "Track sample…");
    REQUIRE(f.node("music.write").enabled);
    CHECK(f.read(fx)["input"]["hash"] == bell);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["input"]["hash"] == material);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl | ui::kShift);
    f.settle();
    CHECK(f.text("music.material") == "Track sample…");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["input"]["hash"] == bell);
}

TEST_CASE("music editor: installed track and a portable instrument have separate destinations") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    auto before = f.read(fx);
    const auto file = f.dir / "coral.instrument";
    f.exec("music.instrument",
           Value::object({{"source", "instrument('Coral',saw(pitch)*decay(.32))"},
                          {"target", "file"},
                          {"path", file.string()}}));
    f.music->chooseInstrument = [&](std::string, auto answer) { answer(file.string()); };
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.settle();
    CHECK(f.code().text().find("Coral") != std::string::npos);
    CHECK(f.node("music.target").enabled);
    f.click("music.add-phrase");
    f.settle();
    CHECK(f.text("music.write") == "Create item");
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.read(fx)["fx_hash"] == before["fx_hash"]);
}

TEST_CASE("music editor: installed voice opens only on the intended draft and branch") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto fx = f.addVoice()["fx"];
    auto id = *model::Id::parse(fx.asString());
    f.create();
    SUBCASE("typing after the request") {
        REQUIRE(f.music->fromInstrument(id));
        f.type("note(0,60,.5)");
        f.settle();
        CHECK(f.code().text() == "note(0,60,.5)");
        CHECK(f.text("music.write") == "Create item");
    }
    SUBCASE("pending field on a dirty draft") {
        f.fill("music.ctrl.1.value", ".7");
        REQUIRE(f.music->fromInstrument(id));
        f.settle();
        REQUIRE(f.r().find("music.confirm"));
        f.click("music.discard");
        f.settle();
        CHECK(f.text("music.write") == "Update voice");
        CHECK(f.text("music.ctrl.1.value") == "0.25");
    }
    SUBCASE("branch switch after opening") {
        f.openVoice(fx);
        f.change("sine(pitch)", "saw(pitch)");
        auto mine = f.code().text();
        f.exec("branch.create", Value::object({{"name", "twin"}}));
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
        f.click("music.draft");
        f.choose("Keep code on a new track");
        f.settle();
        CHECK(f.node("music.target").enabled);
        CHECK(f.code().text() == mine);
        CHECK(f.read(fx)["source"].asString() != mine);
    }
}

TEST_CASE("music editor: installed player needs a choice after an ambiguous rename") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    auto original = f.read(fx);
    const auto first = "local bass=instrument('Bass',saw(pitch)*decay(.2))\n";
    const auto before = f.code().text();
    SUBCASE("the original name is present until it changes") {
        f.type(first + before);
        f.settle();
        CHECK(f.text("music.voice").starts_with("Glass "));
        f.change("Glass", "Crystal");
    }
    SUBCASE("one instrument was missing briefly while typing") {
        f.type(first);
        f.settle();
        CHECK(f.text("music.voice").starts_with("Bass "));
        auto next = first + before;
        next.replace(next.find("Glass"), 5, "Crystal");
        f.type(next);
        f.settle();
    }
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.voice") == "Choose instrument…");
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.read(fx)["fx_hash"] == original["fx_hash"]);
    f.click("music.voice");
    f.choose("Crystal");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["instruments"].at(0) == "Crystal");
    CHECK(f.text("music.voice").starts_with("Crystal "));
}

TEST_CASE("music editor: installed sample can become a take after its first player changes") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice(true)["fx"];
    auto hash = f.read(fx)["input"]["hash"];
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    f.openVoice(fx);
    f.change("0.23", "0.37");
    SUBCASE("the player changes the level before copying") {
        f.exec("fx.param.set",
               Value::object({{"fx", fx}, {"values", Value::object({{"output_gain", .31}})}}));
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
    }
    SUBCASE("the player undoes a revision") {
        f.click("music.write");
        f.settle();
        f.exec("history.undo", Value::object());
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
    }
    SUBCASE("the player keeps the code on another branch") {
        f.exec("branch.create", Value::object({{"name", "second"}}));
        f.settle();
    }
    SUBCASE("only the copy changes") {}
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.text("music.material") == "Track sample…");
    REQUIRE(f.text("music.voice").starts_with("Ceramic "));
    f.type(f.code().text() + "\nplay(voice,0,60,1)");
    f.settle();
    f.exec("fx.remove", Value::object({{"fx", fx}}));
    f.settle();
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.material") == "Saved recording…");
    auto recipe = f.exec("music.get", Value::object({{"item", "it_2"}}))["recipe"];
    CHECK(recipe["input"]["hash"] == hash);
    CHECK(recipe["source"].asString().find("0.37") != std::string::npos);
}

TEST_CASE("music editor: installed sampler keeps its recording when a plain voice is chosen") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice(true)["fx"];
    auto original = f.read(fx);
    f.openVoice(fx);
    const auto before = f.code().text();
    const std::string synth = "instrument('Plain',sine(pitch)*decay(.2))";
    bool both = false;
    SUBCASE("Only the new voice uses no recording") { both = true; }
    SUBCASE("Undoing a source change needs the old sample") {}
    f.type(both ? before + "\n" + synth : synth);
    f.settle();
    if (both) {
        f.click("music.voice");
        f.choose("Plain");
    }
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    auto plain = f.read(fx);
    REQUIRE(plain["instruments"].at(0) == "Plain");
    CHECK_FALSE(plain.find("input"));
    if (both) {
        REQUIRE(f.node("music.voice").enabled);
        f.click("music.voice");
        f.choose("Ceramic");
    } else {
        f.r().focus(&f.code());
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == before);
    }
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.material") == "Track sample…");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["input"]["hash"] == original["input"]["hash"]);
}

TEST_CASE("music editor: installed voice recovers when the current settings match again") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    f.change("sine(pitch)", "triangle(pitch)");
    auto edited = f.code().text();
    SUBCASE("freezing and unfreezing can make the default patch explicit") {
        auto track = model::trackOfFx(f.app->head(), *model::Id::parse(fx.asString()));
        REQUIRE(track);
        f.exec("music.write", Value::object({{"track", track->str()}, {"source", "note(0,60,1)"}}));
        f.exec("track.freeze", Value::object({{"track", track->str()}}));
        f.settle();
        f.exec("track.unfreeze", Value::object({{"track", track->str()}}));
    }
    SUBCASE("materialising a default is harmless") { f.setRing(fx, .25); }
    SUBCASE("a refused update recovers when the player undoes a simultaneous knob change") {
        f.click("music.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.setRing(fx, .53);
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
        f.exec("history.undo", Value::object());
    }
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text() == edited);
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["source"].asString().find("triangle(pitch)") != std::string::npos);
}
}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Racks: a voice installed in one, and notes written for its Notes module.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

// docs/specs/gui-editors.md#music-code: Make playable's "Add to rack…" lists the
// racks; the chosen one gets the voice as a new Plugin module.
TEST_CASE("music editor: Make playable adds the voice to a chosen rack") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    f.create();
    f.type("local bell=instrument('Glass',sine(pitch)*decay(.3)*velocity)\nplay(bell,2,66,.5)");
    f.settle();
    const auto source = f.code().text();
    auto rackEntry = [&]() -> std::optional<ui::MenuItem> {
        f.click("music.live");
        f.frame();
        std::optional<ui::MenuItem> found;
        for (const auto& item : ui::menuItems(f.node("music.menu")))
            if (item.label == "Add to rack…") found = item;
        f.r().closePopup();
        f.frame();
        return found;
    };
    auto none = rackEntry();
    REQUIRE(none);
    CHECK_FALSE(none->enabled);  // no rack yet
    f.exec("rack.add", Value::object({{"name", "Bells"}}));
    auto strings = f.exec("rack.add", Value::object({{"name", "Strings"}}))["rack"];
    REQUIRE(rackEntry()->enabled);
    std::vector<model::Id> shown;
    f.music->showModule = [&](model::Id module) -> Status {
        shown.push_back(module);
        return {};
    };
    const auto version = f.app->head().version;
    const auto modules = f.app->head().modules.size();
    f.click("music.live");
    f.choose("Add to rack…");
    {
        const auto racks = ui::menuItems(f.node("music.menu"));
        REQUIRE(racks.size() == 2);
        CHECK(racks[0].label == "Bells");
        CHECK(racks[1].label == "Strings");
    }
    f.choose("Strings");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.status").starts_with("Added Glass to Strings as a Plugin module."));
    CHECK(f.app->head().version == version + 1);  // one undo step
    CHECK(f.app->head().modules.size() == modules + 1);
    REQUIRE(shown.size() == 1);
    const auto* module = f.app->head().modules.find(shown.front());
    REQUIRE(module);
    CHECK(module->rack.str() == strings.asString());
    CHECK(module->type == model::kPluginModule);
    REQUIRE(module->fx);
    CHECK(engine::isMusicInstrument(f.app->head().fx.find(*module->fx)->plugin));
    // The draft stays a draft: installing a copy never pins it to the module.
    CHECK(f.code().text() == source);
    CHECK(f.text("music.write") != "Update voice");
    f.exec("history.undo");
    f.settle();
    CHECK_FALSE(f.app->head().modules.contains(shown.front()));
}

// A Plugin module's generated voice opens as an FX instrument does: its
// code, the rack as its target, inspection, words and Update voice.
TEST_CASE("music editor: a rack's generated voice opens with its inspection and words") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto rack = f.exec("rack.add", Value::object({{"name", "Bells"}}))["rack"];
    auto made = f.exec("music.instrument", Value::object({{"source", R"(local lip=knob("Lip",.3,0,1)
instrument("Pane",lip*sine(pitch)*decay(.3),{words={mm={Lip=.25}}}))"},
                                                          {"instrument", "Pane"},
                                                          {"target", "rack"},
                                                          {"rack", rack}}));
    CHECK(made["rack"] == rack);
    auto fx = made["fx"];
    const auto module = *model::Id::parse(made["module"].asString());
    REQUIRE(f.app->head().modules.find(module)->fx == model::Id::parse(fx.asString()));
    REQUIRE_FALSE(model::trackOfFx(f.app->head(), *model::Id::parse(fx.asString())));
    auto before = f.read(fx);
    f.openVoice(fx);
    CHECK(f.code().text() == before["source"].asString());
    CHECK(f.text("music.target") == "Bells");
    CHECK_FALSE(f.node("music.target").enabled);
    CHECK(f.text("music.live") == "Make a copy…");
    // Words and inspection read the module's own voice.
    REQUIRE(f.node("music.words").visible);
    CHECK(f.text("music.word").find("Plain key") != std::string::npos);
    f.click("music.word.next");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.word").find("mm") != std::string::npos);
    f.click("music.inside");
    f.settle();
    REQUIRE(f.node("music.trace").visible);
    f.click("music.inside");
    f.settle();
    CHECK(f.code().visible);
    // Update voice revises the module's plug-in in place.
    const auto version = f.app->head().version;
    f.change("sine(pitch)", "triangle(pitch)");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.status").starts_with("Voice updated in the rack."));
    CHECK(f.app->head().version == version + 1);
    auto after = f.read(fx);
    CHECK(after["fx_hash"] != before["fx_hash"]);
    CHECK(after["source"].asString() == f.code().text());
    CHECK(f.app->head().modules.find(module)->fx == model::Id::parse(fx.asString()));
    CHECK(f.app->head().items.empty());
    // A removed module's voice can no longer be opened.
    f.exec("module.remove", Value::object({{"module", module.str()}}));
    f.settle();
    CHECK_FALSE(f.music->fromInstrument(*model::Id::parse(fx.asString())));
}

// A new draft's notes can go to a rack's Notes module from the target menu:
// on the channel the module plays or on a new routed track, as music.write
// {rack} does (music-racks.md#write-notes-for-a-rack, gui-editors.md#music-code).
struct RackNotesStudio : Studio {
    std::string synth, rack, notes;
    RackNotesStudio() {
        if (!music) return;
        synth = exec("track.add", Value::object({{"name", "Synth"}}))["track"].asString();
        rack = exec("rack.add", Value::object({{"track", synth}, {"name", "Bells"}}))["rack"]
                   .asString();
        notes = exec("module.add", Value::object({{"rack", rack}, {"type", "notes"}}))["module"]
                    .asString();
    }
    std::vector<std::string> targets() {
        click("music.target");
        frame();
        std::vector<std::string> labels;
        for (const auto& item : ui::menuItems(node("music.menu")))
            if (!item.separator) labels.push_back(item.label);
        r().closePopup();
        frame();
        return labels;
    }
    void target(const char* label) {
        click("music.target");
        choose(label);
    }
};

TEST_CASE("music editor: a new draft writes notes on the channel a rack's Notes module plays") {
    RackNotesStudio f;
    if (!f.music) return;
    f.create();
    f.type("note(0,60,1)\nnote(1,64,1)");
    f.settle();
    const auto labels = f.targets();
    CHECK(std::ranges::count(labels, "Bells rack, on Synth") == 1);
    CHECK(std::ranges::count(labels, "Bells rack, on a new track") == 1);
    f.target("Bells rack, on Synth");
    CHECK(f.text("music.target") == "Bells rack…");
    CHECK(f.node("music.target").hint.name == "Notes for the Bells rack, on Synth");
    CHECK(f.text("music.write") == "Write notes");
    REQUIRE(f.node("music.write").enabled);
    const auto modules = f.app->head().modules.size();
    const auto routes = f.app->head().routes.size();
    const auto tracks = f.app->head().tracks.size();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.status") ==
          "Notes written on Synth for the Bells rack. Write again to add another take.");
    REQUIRE(f.app->head().items.size() == 1);
    CHECK(f.item()["track"].asString() == f.synth);
    // The rack, its modules and routes stay as they were.
    CHECK(f.app->head().modules.size() == modules);
    CHECK(f.app->head().routes.size() == routes);
    CHECK(f.app->head().tracks.size() == tracks);
    // The draft now revises the item it wrote, as any other.
    CHECK(f.text("music.target") == "Synth");
    CHECK_FALSE(f.node("music.target").enabled);
    CHECK(f.text("music.write") == "New take");
    f.type("note(0,62,1)");
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.status").starts_with("New take active."));
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.app->head().modules.size() == modules);
    CHECK(f.app->head().routes.size() == routes);
}

TEST_CASE("music editor: a Notes module that plays no channel gets a new routed track") {
    RackNotesStudio f;
    if (!f.music) return;
    f.exec("module.set", Value::object({{"module", f.notes}, {"source", "none"}}));
    f.create();
    f.type("note(0,60,1)");
    f.settle();
    const auto labels = f.targets();
    CHECK(std::ranges::count(labels, "Bells rack, on Synth") == 0);
    f.target("Bells rack, on a new track");
    CHECK(f.node("music.target").hint.name ==
          "Notes for the Bells rack, on a new track routed to it");
    const auto version = f.app->head().version;
    const auto routes = f.app->head().routes.size();
    const auto tracks = f.app->head().tracks.size();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.status").find("a new track routed to the Bells rack.") !=
          std::string::npos);
    CHECK(f.app->head().tracks.size() == tracks + 1);
    CHECK(f.app->head().routes.size() == routes + 1);
    CHECK(f.app->head().items.size() == 1);
    // Track, route and item are one undo step; the module keeps source none.
    CHECK(f.app->head().version == version + 1);
    CHECK(f.app->head().modules.find(*model::Id::parse(f.notes))->sourceOff);
    f.exec("history.undo");
    f.settle();
    CHECK(f.app->head().tracks.size() == tracks);
    CHECK(f.app->head().routes.size() == routes);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: a rack destination refuses audio, a removed module and a rewiring") {
    RackNotesStudio f;
    if (!f.music) return;
    f.create();
    f.type("emit(sine(440),0,1)");
    f.settle();
    f.target("Bells rack, on Synth");
    // A rack plays notes: an audio score cannot be written there.
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.node("music.write").hint.name.find("A rack plays notes") != std::string::npos);
    f.type("note(0,60,1)");
    f.settle();
    CHECK(f.node("music.write").enabled);

    SUBCASE("a rewiring while writing publishes nothing") {
        f.holdJobs = true;
        f.click("music.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.exec("module.set", Value::object({{"module", f.notes}, {"source", "none"}}));
        f.settle();
        INFO(f.diagnostic("music.status"));
        CHECK(f.text("music.status").starts_with("The rack's Notes module was rewired"));
        CHECK(f.app->head().items.empty());
        // The draft keeps its rack and writes again on a new routed track.
        CHECK(f.text("music.target") == "Bells rack…");
        f.click("music.write");
        f.settle();
        CHECK(f.app->head().items.size() == 1);
        CHECK(f.text("music.status").find("routed to the Bells rack") != std::string::npos);
    }
    SUBCASE("a removed module never retargets the draft") {
        f.exec("module.remove", Value::object({{"module", f.notes}}));
        f.frame();
        CHECK(f.text("music.target") == "Rack removed…");
        CHECK(f.node("music.target").enabled);
        CHECK_FALSE(f.node("music.write").enabled);
        CHECK(f.app->head().items.empty());
        f.target("New track");
        CHECK(f.text("music.target") == "New track…");
        CHECK(f.text("music.write") == "Create item");
        CHECK(f.node("music.write").enabled);
    }
}
}  // namespace

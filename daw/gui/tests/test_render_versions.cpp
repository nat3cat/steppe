// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render dialog over another branch or an earlier version: it shows the project as it is
// there, and what it sends is of that version.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fx_fixture.h"
#include "supple/json/get.h"
#include "supple/json/write.h"
#include "supple/ui/forms.h"
#include "supple/ui/text_field.h"

using namespace supple;

namespace {

using From = gui::RenderDialog::Source;
using Texts = std::vector<std::string>;

// Main and the branch "idea" part after Drums and Bass, with one bar of notes and the region
// Verse. What either adds then has the ids of what the other adds: Keys and Strings, the masters
// Cue and Club, the regions Intro and Chorus. The branch is in 3/4 and three bars long.
struct Branched : gui::test::FxFixture {
    Branched() {
        if (!ok) return;
        for (const char* name : {"Drums", "Bass"}) track(name);
        notes("tr_1", "C4:q r:*");
        region("Verse", 0, 2);
        exec("branch.create", R"({"name":"idea"})");
        track("Strings");
        master("Club");
        region("Chorus", 1, 2);
        exec("timesig.set", R"({"bar":1,"meter":"3/4"})");
        notes("tr_3", "C4:q r:* | C4:q r:* | C4:q r:*");
        exec("branch.switch", R"({"name":"main"})");
        track("Keys");
        master("Cue");
        region("Intro", 1, 2);
    }

    void track(const std::string& name) { exec("track.add", R"({"name":")" + name + "\"}"); }
    void master(const std::string& name) {
        exec("track.add", R"({"type":"master","name":")" + name + "\"}");
    }
    void region(const std::string& name, double from, double to) {
        call("region.add", args({{"name", name}, {"start", from}, {"end", to}}));
    }
    void notes(const std::string& on, const std::string& bars) {
        call("item.add", args({{"track", on}, {"bar", 1}, {"notation", "1: " + bars}}));
    }
    void open(From source) {
        render->open();
        render->setSource(source);
        frame();
    }
    template <class T>
    T& at(const std::string& id) {
        auto* found = dynamic_cast<T*>(root->find(id));
        REQUIRE_MESSAGE(found, id);
        return *found;
    }
    void version(const std::string& choice) {
        at<ui::Dropdown>("render.version").choose(choice);
        render->refreshPreview();
        frame();
    }
    std::string text(const std::string& id) { return at<ui::Node>(id).valueText(); }
    // A checklist's rows, each with whether it is ticked: "+Drums".
    Texts list(const std::string& id) {
        Texts out;
        for (int i = 0;; ++i) {
            const auto* row =
                dynamic_cast<ui::Checkbox*>(root->find(id + ".item." + std::to_string(i)));
            if (!row) return out;
            out.push_back((row->checked() ? "+" : "-") + row->text());
        }
    }
    void tick(const std::string& list, const std::string& name) {
        for (int i = 0;; ++i) {
            auto& row = at<ui::Checkbox>(list + ".item." + std::to_string(i));
            if (row.text() != name) continue;
            row.toggle();
            render->refreshPreview();
            return frame();
        }
    }
    // What the dialog sends for `member`, and what of it it would save.
    std::string sent(const char* member) { return textOf(render->renderArguments(), member); }
    std::string kept(const char* member) { return textOf(render->projectSettings(), member); }
    static std::string textOf(const json::Value& in, const char* member) {
        const json::Value* value = in.find(member);
        return value ? json::writeCompact(*value) : "none";
    }
    // As the app's loop: the ids first, then the windows.
    void pass() {
        commands->heldIds().check();
        render->setDebounceMs(0);
        render->tick();
        frame();
    }
    bool previews(const std::string& name) {
        return render->preview().find(name) != std::string::npos;
    }
    std::uint64_t head() { return app->head().version; }
};

}  // namespace

TEST_CASE("the render dialog lists the stems of the branch that is chosen") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Keys"});
    f.version("branch:idea");
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Strings"});
    f.version("current");
    f.tick("render.stems.tracks", "Drums");
    f.version("branch:idea");
    // Bass is ticked there as here. Strings has the id of Keys and is another track.
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "-Strings"});
    CHECK(f.previews("Bass"));
    CHECK_FALSE(f.previews("Strings"));
    CHECK(f.render->refusal().empty());
    f.tick("render.stems.tracks", "Strings");
    CHECK(f.previews("Strings"));
    f.version("current");
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Keys"});
    f.version("branch:idea");
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Strings"});
}

TEST_CASE("the render dialog lists the masters of the branch that is chosen") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Master);
    CHECK(f.list("render.masters") == Texts{"+Master", "-Cue"});
    f.tick("render.masters", "Cue");
    f.version("branch:idea");
    CHECK(f.list("render.masters") == Texts{"+Master", "-Club"});
    CHECK(f.sent("masters") == R"(["tr_0"])");
    f.tick("render.masters", "Club");
    CHECK(f.sent("masters") == R"(["tr_0","tr_4"])");
    CHECK(f.render->refusal().empty());
    f.version("current");
    // Cue alone has nothing there to stand for it, and a mix is of one master at least.
    f.tick("render.masters", "Master");
    CHECK(f.list("render.masters") == Texts{"-Master", "+Cue"});
    f.version("version:" + std::to_string(f.app->versions().head("idea")->version));
    CHECK(f.list("render.masters") == Texts{"+Master", "-Club"});
}

TEST_CASE("the render dialog lists the regions and the matrix of the branch that is chosen") {
    Branched f;
    if (!f.ok) return;
    f.exec("project.set", R"({"render":{"matrix":{"rg_1":["tr_1","tr_3"],"rg_2":["tr_1"]}}})");
    f.open(From::Regions);
    CHECK(f.list("render.regions.list") == Texts{"+Verse", "+Intro"});
    f.version("branch:idea");
    CHECK(f.list("render.regions.list") == Texts{"+Verse", "+Chorus"});
    CHECK(f.sent("matrix") == R"({"rg_1":["tr_1"]})");
    CHECK(f.text("render.matrix.note") == "1 track chosen in the matrix");
    f.tick("render.regions.list", "Verse");
    CHECK(f.sent("regions") == R"(["rg_2"])");

    f.render->openMatrix();
    f.frame();
    CHECK(f.at<ui::Checkbox>("render.matrix.rg_1.tr_1").checked());
    CHECK_FALSE(f.at<ui::Checkbox>("render.matrix.rg_1.tr_3").checked());
    CHECK(f.at<ui::Node>("render.matrix.rg_2.tr_3").hint.name == "Chorus  /  Strings");
    f.at<ui::Checkbox>("render.matrix.rg_2.tr_3").toggle();
    f.root->closePopup();
    f.frame();
    CHECK(f.sent("matrix") == R"({"rg_1":["tr_1"],"rg_2":["tr_3"]})");
    CHECK(f.text("render.matrix.note") == "2 tracks chosen in the matrix");
    CHECK(f.kept("matrix") == R"({"rg_1":["tr_1","tr_3"],"rg_2":["tr_1"]})");
    f.version("current");
    CHECK(f.list("render.regions.list") == Texts{"+Verse", "+Intro"});
    CHECK(f.sent("matrix") == R"({"rg_1":["tr_1","tr_3"],"rg_2":["tr_1"]})");
}

TEST_CASE("the render dialog writes the range in the bars of the branch that is chosen") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Master);
    CHECK(f.text("render.length") == "Length 4 beats · 0:02.000");
    f.render->setField("render.end", "2.2.000");
    f.render->refreshPreview();
    f.frame();
    CHECK(f.text("render.length") == "Length 5 beats · 0:02.500");
    REQUIRE(f.at<ui::Node>("render.overview").visible);
    f.version("branch:idea");
    CHECK(f.text("render.end") == "2.3.000");  // bars of three
    CHECK(f.at<ui::Node>("render.overview").visible);
    f.render->setField("render.end", "3.1.000");
    f.render->refreshPreview();
    CHECK(f.sent("end_beat") == "6.0");
    f.version("current");
    CHECK(f.text("render.end") == "2.3.000");
    f.at<ui::Dropdown>("render.range").choose("project");
    f.version("branch:idea");
    CHECK(f.text("render.length") == "Length 9 beats · 0:04.500");
    // What is no position there is read again.
    f.render->setField("render.end", "1.4.000");
    f.render->refreshPreview();
    const std::string refused = f.render->refusal();
    CAPTURE(refused);
    f.version("current");
    CHECK(f.text("render.end") == "1.4.000");
    CHECK(f.render->refusal().empty());
    CHECK(f.sent("end_beat") == "3.0");
}

TEST_CASE("a render of another version leaves the project as it is") {
    Branched f;
    if (!f.ok) return;
    const std::uint64_t before = f.head(), idea = f.app->versions().headVersion("idea");
    f.open(From::Stems);
    f.version("branch:idea");
    f.tick("render.stems.tracks", "Bass");
    CHECK(f.kept("stems") == "none");
    f.render->setSource(From::Master);
    f.render->setSource(From::Stems);
    f.render->addToQueue();
    CHECK(f.render->refusal().empty());
    REQUIRE(f.app->renders().queue().size() == 1);
    CHECK(f.app->renders().queue()[0].version == idea);
    CHECK(json::writeCompact(f.app->renders().queue()[0].files).find("Strings") !=
          std::string::npos);
    f.render->run();
    f.finishRender();
    CHECK(f.render->resultFiles().size() == 2);
    // The source is the project's to keep, and what is ticked in the branch isn't.
    CHECK(f.head() == before + 1);
    CHECK(json::writeCompact(f.app->head().project->render) == R"({"source":"stems"})");
}

TEST_CASE("the render dialog's settings go before those of the version that is chosen") {
    Branched f;
    if (!f.ok) return;
    f.exec("branch.switch", R"({"name":"idea"})");
    f.exec("project.set", R"({"render":{"masters":["tr_4"],"limit_true_peak_db":-9,
        "metadata":{"title":"Idea"},"matrix":{"project":["tr_3"]},"bounds":"custom",
        "start_beat":1,"end_beat":2,"sample_rate":44100}})");
    f.exec("branch.switch", R"({"name":"main"})");
    f.open(From::Master);
    f.version("branch:idea");
    json::Value args = f.render->renderArguments();
    args.asObject().erase("analyze");
    const json::Value used = f.exec("render.settings", json::writeCompact(args))["effective"];
    CHECK(f.textOf(used, "masters") == R"(["tr_0"])");
    CHECK(f.textOf(used, "limit_true_peak_db") == "null");
    CHECK(f.textOf(used, "metadata") == "{}");
    CHECK(f.textOf(used, "matrix") == "{}");
    CHECK(f.textOf(used, "bounds") == R"("project")");
    CHECK(f.textOf(used, "sample_rate") == "48000");
    // A custom range up to the end is up to the end of that version.
    f.at<ui::Dropdown>("render.range").choose("custom");
    CHECK(f.sent("start_beat") == "0.0");
    CHECK(f.sent("end_beat") == "9.0");
}

TEST_CASE("what the render dialog takes out of the project's settings the preview does without") {
    Branched f;
    if (!f.ok) return;
    f.exec("project.set", R"({"render":{"masters":["tr_0","tr_4"],"limit_true_peak_db":-9}})");
    f.open(From::Master);
    CHECK(f.sent("masters") == R"(["tr_0","tr_4"])");
    CHECK(f.text("render.run") == "Render 2 files");
    f.tick("render.masters", "Cue");
    CHECK(f.text("render.run") == "Render 1 file");
    f.at<ui::Checkbox>("render.limit.on").toggle();
    CHECK(f.sent("limit_true_peak_db") == "null");
}

TEST_CASE("the render dialog goes on with a branch that moves, and with one that is deleted") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    f.version("branch:idea");
    f.tick("render.stems.tracks", "Drums");
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Strings"});
    // Keys comes to the branch, by another id than it has here.
    f.exec("branch.merge", R"({"from":"main","into":"idea"})");
    f.pass();
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Strings", "-Keys"});
    CHECK_FALSE(f.previews("Keys"));
    f.tick("render.stems.tracks", "Keys");
    CHECK(f.previews("Keys"));

    const std::uint64_t last = f.app->versions().headVersion("idea");
    f.exec("branch.delete", R"({"name":"idea"})");
    f.pass();
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Strings", "+Keys"});
    CHECK(f.text("render.version").starts_with("Branch idea, deleted: v" + std::to_string(last)));
    CHECK(f.sent("version") == std::to_string(last));
    f.render->run();
    f.finishRender();
    CHECK(f.render->resultFiles().size() == 3);
}

TEST_CASE("the render dialog stays on a branch that becomes the current one") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    CHECK(f.text("render.version") == "Current (main)");
    f.version("branch:idea");
    f.tick("render.stems.tracks", "Drums");
    f.exec("branch.switch", R"({"name":"idea"})");
    f.pass();
    CHECK(f.text("render.version") == "Branch idea");
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Strings"});
    f.version("current");
    CHECK(f.text("render.version") == "Current (idea)");
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Strings"});
    f.version("branch:main");
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Keys"});
}

TEST_CASE("the render dialog follows the project, and what is edited in it stays") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    f.tick("render.stems.tracks", "Drums");
    ui::TextField& name = f.at<ui::TextField>("render.pattern");
    f.root->focus(&name);
    f.render->setField("render.pattern", "take-{track}");
    name.select(2, 4);
    f.track("Horns");
    f.pass();
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Keys", "-Horns"});
    // The keyboard is where it was.
    const auto* field = dynamic_cast<ui::TextField*>(f.root->focused());
    REQUIRE(field);
    CHECK(field->id() == "render.pattern");
    CHECK(field->text() == "take-{track}");
    CHECK(field->selection() == std::pair<std::size_t, std::size_t>{2, 4});
    // Settings that somebody else changes meanwhile, one of them edited here too.
    f.exec("project.set", R"({"render":{"tail_s":3,"pattern":"theirs","stems":{"tap":"pre_fx"}}})");
    f.pass();
    CHECK(f.sent("tail_s") == "3.0");
    CHECK(f.render->pattern() == "take-{track}");
    CHECK(f.list("render.stems.tracks") == Texts{"-Drums", "+Bass", "+Keys", "-Horns"});
    // An item more is no other page, unless the project gets longer by it.
    ui::Node* page = f.root->find("render.columns");
    f.notes("tr_2", "C3:h r:h");
    f.pass();
    CHECK(f.root->find("render.columns") == page);
    f.notes("tr_2", "C3:w | C3:w");
    f.pass();
    CHECK(f.text("render.length") == "Length 8 beats · 0:04.000");
    // Nothing moved: nothing is asked.
    CHECK_FALSE(f.render->nextDeadline());
    f.pass();
    CHECK_FALSE(f.render->nextDeadline());
}

TEST_CASE("what the render dialog said of an action stays while the project moves") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Master);
    f.pass();
    CHECK(f.render->statusText() == "1 file");
    SUBCASE("a render's end") {
        f.render->run();
        f.finishRender();
        REQUIRE(f.render->statusText() == "1 file rendered");
        f.track("Horns");
        f.pass();
        CHECK(f.render->statusText() == "1 file rendered");
        // An edit here is about the next one.
        f.render->setField("render.tail", "3");
        f.pass();
        CHECK(f.render->statusText() == "1 file");
    }
    SUBCASE("a refusal") {
        f.at<ui::Dropdown>("render.preset").onChange("gone");
        REQUIRE(f.render->refusal() == "That preset is not found.");
        f.track("Horns");
        f.pass();
        CHECK(f.render->refusal() == "That preset is not found.");
        CHECK(f.render->preview().find(".wav") != std::string::npos);
    }
}

TEST_CASE("after a render the preview says that its file exists") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Master);
    f.render->setField("render.pattern", "again");
    const auto render = [&] {
        f.render->run();
        f.finishRender();
        f.pass();
        CHECK(f.previews("again.wav"));
        CHECK(f.previews("exists"));
        CHECK(f.render->statusText() == "1 file rendered");
    };
    render();
    // The settings are in the project now, so the next one makes no step that asks again.
    REQUIRE(std::filesystem::remove(f.render->resultFiles().at(0)));
    f.render->refreshPreview();
    REQUIRE_FALSE(f.previews("exists"));
    const auto before = f.head();
    render();
    CHECK(f.head() == before);
}

TEST_CASE("the render dialog offers every earlier version, by its number and step") {
    Branched f;
    if (!f.ok) return;
    for (int i = 0; i < 30; ++i) f.track("T" + std::to_string(i));
    f.open(From::Stems);
    f.at<ui::Dropdown>("render.version").choose("earlier");
    f.frame();
    const auto items = ui::menuItems(f.at<ui::Node>("render.version.menu"));
    REQUIRE(items.size() > 30);
    CHECK(items[0].label.starts_with("v" + std::to_string(f.head() - 1) + "  "));
    const ui::MenuItem before = items[29];  // the version before T0
    f.root->closePopup();
    before.run();
    f.render->refreshPreview();
    f.frame();
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Keys"});
    CHECK(f.text("render.version") == before.label);
}

TEST_CASE("the render dialog's list of earlier versions opens at its field") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    const ui::Rect field = f.at<ui::Dropdown>("render.version").bounds();
    f.at<ui::Dropdown>("render.version").choose("earlier");
    f.frame();
    const ui::Rect menu = f.at<ui::Node>("render.version.menu").bounds();
    CHECK(menu.x < field.x + field.w);
    CHECK(menu.x + menu.w > field.x);
    CHECK(menu.y >= field.y + field.h);
}

TEST_CASE("the render dialog in another project starts again") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    f.version("branch:idea");
    f.tick("render.stems.tracks", "Drums");
    f.exec("project.new", "{}");
    f.track("Alone");
    f.pass();
    CHECK(f.text("render.version") == "Current");
    f.render->setSource(From::Stems);
    f.frame();
    CHECK(f.list("render.stems.tracks") == Texts{"+Alone"});
}

TEST_CASE("the render dialog shows the user's default, and can do without it") {
    Branched f;
    if (!f.ok) return;
    f.exec("render.preset.save", R"({"default":true,"settings":{"sample_rate":44100,
        "limit_true_peak_db":-3,"metadata":{"title":"Demo"}}})");
    f.open(From::Master);
    const auto rate = [&] {
        return dynamic_cast<ui::EditableDropdown&>(f.at<ui::Node>("render.sample_rate")).text();
    };
    CHECK(rate() == "44100");
    CHECK(f.sent("sample_rate") == "44100");
    f.render->setField("render.sample_rate", "");
    f.render->setField("render.meta.title", "");
    f.at<ui::Checkbox>("render.limit.on").toggle();
    f.render->addToQueue();
    f.render->close();
    // Saved with the project: it is so when the dialog opens again.
    f.open(From::Master);
    CHECK(rate().empty());
    CHECK(f.sent("sample_rate") == "48000");
    CHECK(f.sent("metadata") == "{}");
    CHECK(f.sent("limit_true_peak_db") == "null");
    CHECK_FALSE(f.at<ui::Checkbox>("render.limit.on").checked());
    // The project's own rate is no number in a preset.
    REQUIRE(f.render->saveAsDefault());
    CHECK(f.textOf(f.exec("render.settings", "{}")["default"], "limit_true_peak_db") == "null");
}

TEST_CASE("the render dialog shows the version that the last capture played on") {
    Branched f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"A"})");
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_1","notation":"1: C3:q r:*"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("launch.capture", R"({"on":true})");
    f.exec("launch.clip", R"({"clip":"cl_1"})");
    f.exec("transport.play", "{}");
    backend.run(96000 / 256);
    f.app->tick();
    f.exec("transport.stop", "{}");
    backend.run(1);
    f.app->tick();
    f.exec("branch.switch", R"({"name":"idea"})");
    f.open(From::Stems);
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Strings"});
    f.render->setPlays(gui::RenderDialog::Plays::Capture);
    f.render->refreshPreview();
    f.frame();
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Keys"});
    CHECK(f.render->refusal().empty());
    CHECK(f.previews("Keys"));
    CHECK(f.text("render.perf.range").starts_with("Bars 1.1.000 – 2.1.000"));  // of four
    f.render->setPlays(gui::RenderDialog::Plays::Arrangement);
    CHECK(f.list("render.stems.tracks") == Texts{"+Drums", "+Bass", "+Strings"});
}

TEST_CASE("a setting turned off after Save as default stays off in the project") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Master);
    f.at<ui::Checkbox>("render.limit.on").toggle();
    f.render->setField("render.sample_rate", "44100");
    f.render->setField("render.meta.title", "Demo");
    const auto off = [&] {
        f.at<ui::Checkbox>("render.limit.on").toggle();
        f.render->setField("render.sample_rate", "");
        f.render->setField("render.meta.title", "");
    };
    SUBCASE("at once") {
        REQUIRE(f.render->saveAsDefault());
        off();
    }
    SUBCASE("somebody else saved it, before that") {
        f.exec("render.preset.save", json::writeCompact(json::Value::object(
                                         {{"default", true}, {"settings", f.render->settings()}})));
        f.at<ui::Checkbox>("render.limit.on").toggle();
        f.render->setField("render.meta.title", "");
        f.render->setField("render.sample_rate", "48000");
    }
    SUBCASE("and somebody changed the project's settings since") {
        REQUIRE(f.render->saveAsDefault());
        off();
        f.exec("project.set", R"({"render":{"tail_s":3}})");
        f.pass();
    }
    f.render->addToQueue();
    CHECK(f.render->refusal().empty());
    json::Value kept = f.exec("render.settings", "{}");
    CHECK(f.textOf(kept["project"], "limit_true_peak_db") == "null");
    CHECK(f.textOf(kept["effective"], "limit_true_peak_db") == "null");
    CHECK(f.textOf(kept["effective"], "metadata") == "{}");
    CHECK(f.textOf(kept["effective"], "sample_rate") == "48000");
    CHECK_FALSE(f.at<ui::Checkbox>("render.limit.on").checked());
}

TEST_CASE("a default that somebody else saves changes nothing under the open dialog") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Master);
    CHECK_FALSE(f.at<ui::Checkbox>("render.limit.on").checked());
    f.exec("render.preset.save", R"({"default":true,"settings":{"limit_true_peak_db":-1,
        "metadata":{"title":"Demo"},"channels":1,"tail_s":4}})");
    f.render->addToQueue();
    CHECK(f.render->refusal().empty());
    REQUIRE(f.app->renders().queue().size() == 1);
    const json::Value args = f.app->renders().queue()[0].args;
    CHECK(f.textOf(args, "limit_true_peak_db") == "null");
    CHECK(f.textOf(args, "metadata") == "{}");
    CHECK(f.textOf(args, "channels") == "2");
    CHECK(f.textOf(args, "tail_s") != "4");
}

TEST_CASE("a version whose branch is deleted keeps the branch's name, and one can start from it") {
    for (const bool merged : {false, true}) {
        CAPTURE(merged);
        Branched f;
        if (!f.ok) return;
        f.open(From::Master);
        f.version("branch:idea");
        f.render->setField("render.pattern", "song-{branch}");
        const std::uint64_t last = f.app->versions().headVersion("idea");
        if (merged) f.exec("branch.merge", R"({"from":"idea"})");
        f.exec("branch.delete", R"({"name":"idea"})");
        f.pass();
        CHECK(f.previews("song-idea.wav"));
        f.render->addToQueue();
        REQUIRE(f.app->renders().queue().size() == 1);
        CHECK(f.app->renders().queue()[0].branch == "idea");
        f.exec("render.queue.remove", R"({"all":true})");
        f.render->run();
        f.finishRender();
        REQUIRE(f.render->resultFiles().size() == 1);
        CHECK(std::filesystem::path(f.render->resultFiles()[0]).filename() == "song-idea.wav");
        // The file is there to go back to, whatever the next render is of.
        f.version("current");
        f.track("Horns");
        f.pass();
        f.frame();
        f.at<ui::Button>("render.result.actions").onClick();
        f.frame();
        const auto items = ui::menuItems(f.at<ui::Node>("render.result.menu"));
        REQUIRE(items.size() == 3);
        REQUIRE(items[2].label == "Branch from this version");
        CHECK(items[2].enabled);
        const auto branchFrom = items[2].run;  // the rows go with the menu
        f.root->closePopup();
        branchFrom();
        CHECK(f.render->refusal().empty());
        CHECK(f.app->versions().branch() == "from-v" + std::to_string(last));
        CHECK(f.head() == last);
        CHECK(f.app->head().tracks.find({model::Kind::Track, 3})->name == "Strings");
    }
}

TEST_CASE("the launcher's range is of the version that is shown, whatever was chosen before") {
    Branched f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"A"})");
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_1","notation":"1: C3:q r:*"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("launch.capture", R"({"on":true})");
    f.exec("launch.clip", R"({"clip":"cl_1"})");
    f.exec("transport.play", "{}");
    backend.run(96000 / 256);
    f.app->tick();
    f.exec("transport.stop", "{}");
    backend.run(1);
    f.app->tick();
    f.exec("branch.switch", R"({"name":"idea"})");
    f.exec("transport.seek", R"({"beat":6})");  // its third bar, of three; in the second of four
    backend.run(1);
    f.app->tick();
    using Plays = gui::RenderDialog::Plays;
    const auto range = [&](bool captureFirst) {
        f.open(From::Master);
        if (captureFirst) {
            f.render->setPlays(Plays::Capture);
            REQUIRE(f.render->plays() == Plays::Capture);
        }
        f.render->setPlays(Plays::Launcher);
        const std::string sent = f.sent("performance");
        f.render->setPlays(Plays::Arrangement);
        f.render->close();
        return sent;
    };
    const std::string direct = range(false);
    CHECK(direct.find(R"("start_beat":6.0)") != std::string::npos);
    CHECK(range(true) == direct);
}

TEST_CASE("the render matrix keeps its cell while the project gets other tracks and regions") {
    Branched f;
    if (!f.ok) return;
    for (int i = 0; i < 14; ++i) {
        f.track("T" + std::to_string(i));
        f.region("R" + std::to_string(i), 2 * i + 4, 2 * i + 5);
    }
    f.open(From::Regions);
    f.render->openMatrix();
    f.frame();
    const auto status = [&] { return f.text("render.matrix.status"); };  // "Verse  /  Drums"
    for (int i = 0; i < 14; ++i) f.root->key(SDLK_DOWN, 0);
    for (int i = 0; i < 11; ++i) f.root->key(SDLK_RIGHT, 0);
    f.frame();
    const std::string was = status();
    const auto cell = [&] {
        const auto& s = f.app->head();
        const auto slash = was.find("  /  ");
        std::string out = "render.matrix.";
        for (const auto& e : s.regions)
            if (e.value->name == was.substr(0, slash)) out += e.id.str() + ".";
        for (const auto& e : s.tracks)
            if (e.value->name == was.substr(slash + 5)) out += e.id.str();
        return out;
    };
    const ui::Rect place = f.at<ui::Checkbox>(cell()).bounds();
    SUBCASE("a track comes last") { f.track("Horns"); }
    SUBCASE("a track before it goes") { f.exec("track.remove", R"({"track":"tr_1"})"); }
    SUBCASE("a region before it goes") { f.exec("region.remove", R"({"id":"rg_1"})"); }
    f.pass();
    f.frame();
    CHECK(status() == was);
    CHECK(f.root->focused() == f.root->find("render.matrix.grid"));
    const auto& now = f.at<ui::Checkbox>(cell());
    CHECK(now.bounds().x == doctest::Approx(place.x));
    CHECK(now.bounds().y == doctest::Approx(place.y));
    f.root->key(SDLK_SPACE, 0);
    CHECK(now.checked());
    const json::Value matrix = f.render->renderArguments()["matrix"];
    CHECK(matrix.size() == 1);

    // Its region goes: the keyboard stays where that was.
    const std::string region = cell().substr(14, cell().rfind('.') - 14);
    f.exec("region.remove", R"({"id":")" + region + "\"}");
    f.pass();
    CHECK(status().substr(status().find("  /  ")) == was.substr(was.find("  /  ")));
    CHECK_FALSE(status().starts_with("Project"));
}

TEST_CASE("the render dialog holds no version once it is closed") {
    Branched f;
    if (!f.ok) return;
    f.open(From::Stems);
    f.version("branch:idea");
    f.tick("render.stems.tracks", "Drums");
    const std::uint64_t last = f.app->versions().headVersion("idea");
    const std::weak_ptr<const model::Session> idea = f.app->versions().pin(last);
    f.exec("branch.delete", R"({"name":"idea"})");
    f.pass();
    REQUIRE(f.app->versions().version(last));
    SUBCASE("after a render of it") {
        f.render->run();
        f.finishRender();
    }
    SUBCASE("after another was chosen") { f.version("current"); }
    SUBCASE("as it is") {}
    f.root->closePopup();
    REQUIRE_FALSE(f.render->isOpen());
    f.track("Horns");  // the history lets go of what nobody holds
    CHECK_FALSE(f.app->versions().version(last));
    CHECK(idea.expired());
    f.open(From::Stems);
    CHECK(f.text("render.version") == "Current");
}

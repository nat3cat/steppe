// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render dialog, its queue, matrix and presets, driven by keys and clicks
// through the bus.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <thread>
#include <tuple>

#include "fx_fixture.h"
#include "generated_media.h"
#include "render/render_replies.h"
#include "supple/audio/audio_file.h"
#include "supple/gui/png.h"
#include "supple/json/write.h"
#include "supple/time/timeline.h"
#include "supple/ui/forms.h"
#include "supple/ui/text_field.h"

using namespace supple;

namespace {

using Fixture = gui::test::FxFixture;
using gui::test::kTestOrigin;

// What the render dialog says for an engine refusal.
constexpr const char* kNoWords = "(no words)";
std::string wordsFor(const Error& refusal, gui::RenderAction action = gui::RenderAction::Render) {
    return gui::refusalWords(refusal, {.action = action}).value_or(kNoWords);
}

}  // namespace

TEST_CASE("render settings and footer controls fit from a narrow window to two columns") {
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name":"First"})");
    f.exec("item.add", R"({"track":"tr_1","bar":1,"notation":"voice v; 1: C4:q r:*"})");
    f.render->open();
    using Source = gui::RenderDialog::Source;
    for (auto source : {Source::Master, Source::Stems, Source::Regions}) {
        f.render->setSource(source);
        for (int w : {480, 640, 1190, 1440}) {
            CAPTURE(w);
            f.window->setSize(w, w < 640 ? 400 : 720);
            f.frame();
            auto* page = f.root->find("render");
            REQUIRE(page);
            const auto edges = page->bounds();
            auto check = [&](auto&& self, const ui::Node& parent) -> void {
                if (!parent.visible) return;
                for (const auto& child : parent.children()) {
                    if (!child->visible) continue;
                    if (child->interactive && parent.layout.dir == ui::Layout::Dir::Row) {
                        const auto b = child->bounds();
                        CAPTURE(child->id());
                        CHECK(b.x >= edges.x);
                        CHECK(b.right() <= edges.right() + 0.5f);
                        CHECK(b.w >= 16);
                    }
                    self(self, *child);
                }
            };
            check(check, *page);
            CHECK(f.root->find("render.run")->bounds().bottom() <= edges.bottom());
            CHECK(f.root->find("render.scroll")->bounds().h >= 100);
        }
    }
}

TEST_CASE("the render dialog says renders leave out the clips playing now") {
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    auto noted = [&] { return f.uiRoot().find("render.clips.note")->visibleInTree(); };
    f.render->open();
    f.frame();
    CHECK_FALSE(noted());  // every track on the arrangement
    f.render->close();
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    backend.run(4);
    f.app->tick();
    f.render->open();
    f.frame();
    CHECK(noted());
    f.snapshot("render-clips-note.png");
    // While it stays open, the line follows the launches.
    CHECK(f.app->launchState().size() == 1);
    f.exec("launch.arrangement", "{}");
    backend.run(96000 / 256 + 4);
    f.app->tick();
    f.render->tick();  // the app's frame pass
    f.frame();
    CHECK(f.app->launchState().at(0).plays == engine::TrackLaunch::Plays::Arrangement);
    CHECK_FALSE(noted());
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    backend.run(96000 / 256 + 4);
    f.app->tick();
    f.render->tick();  // the app's frame pass
    f.frame();
    CHECK(noted());
    f.render->close();
}

TEST_CASE("the render dialog's Plays row: a performance renders its own range, once") {
    // render.md: Last capture or Launcher sends `performance`, never
    // bounds or regions, and turns a saved seamless loop off (the engine
    // refuses one with a performance); Regions play the arrangement. The
    // file name gets an editable " performance", never written.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    // Saved with a seamless loop and a tail, and a saved range.
    f.exec(
        "project.set",
        R"({"render": {"seamless_loop": true, "tail_s": 2, "bounds": "custom", "start_beat": 4, "end_beat": 12}})");
    f.render->open();
    f.frame();
    // No capture: Last capture is off, and its hint says why.
    auto* capture = f.uiRoot().find("render.plays.capture");
    REQUIRE(capture);
    CHECK_FALSE(capture->enabled);
    CHECK(capture->hint.name == "No capture");
    CHECK(f.render->plays() == gui::RenderDialog::Plays::Arrangement);
    CHECK_FALSE(f.render->renderArguments().find("performance"));
    const std::string pattern = f.render->pattern();
    f.render->setPlays(gui::RenderDialog::Plays::Launcher);
    f.frame();
    json::Value a = f.render->renderArguments();
    REQUIRE(a.find("performance"));
    CHECK(a["performance"]["from"].asString() == "launcher");
    CHECK(a["performance"]["start_beat"].asDouble() == 0);
    CHECK(a["performance"]["end_beat"].asDouble() == 16);  // four bars: nothing plays
    for (const char* key : {"bounds", "start_beat", "end_beat", "regions"})
        CHECK_MESSAGE(!a.find(key), key);
    REQUIRE(a.find("seamless_loop"));
    CHECK_FALSE(a["seamless_loop"].asBool());
    {
        // The engine takes it: the saved loop is not refused, the saved range
        // not used.
        json::Value dry = a;
        dry.asObject().erase("analyze");
        dry["operation"] = "mix";
        auto r = requireValue(f.dispatcher->execute({"render.dry-run", dry, kTestOrigin}));
        CHECK(r["range"]["start_beat"].asDouble() == 0);
    }
    // The file name: the pattern plus " performance", one-off.
    CHECK(a["pattern"].asString() == pattern + " performance");
    auto* name = dynamic_cast<ui::TextField*>(f.uiRoot().find("render.pattern"));
    REQUIRE(name);
    CHECK(name->text() == pattern + " performance");
    f.render->setField("render.pattern", "take {project}");
    CHECK(f.render->renderArguments()["pattern"].asString() == "take {project}");
    CHECK_FALSE(f.render->projectSettings().find("pattern"));
    // Regions and the seamless loop are off under a performance.
    CHECK_FALSE(f.uiRoot().find("render.src.regions")->enabled);
    auto* seamless = dynamic_cast<ui::Checkbox*>(f.uiRoot().find("render.seamless"));
    REQUIRE(seamless);
    CHECK_FALSE(seamless->enabled);
    CHECK_FALSE(seamless->checked());                // the saved loop does not apply
    CHECK_FALSE(f.uiRoot().find("render.asheard"));  // no empty row for the launcher
    CHECK_FALSE(f.uiRoot().find("render.range"));    // the arrangement's range row is gone
    REQUIRE(f.uiRoot().find("render.perf.start"));
    // The launcher's range, typed in bars as the transport writes them.
    f.render->setField("render.perf.start", "3");
    f.render->setField("render.perf.end", "5");
    CHECK(f.render->renderArguments()["performance"]["start_beat"].asDouble() == 8);
    CHECK(f.render->renderArguments()["performance"]["end_beat"].asDouble() == 16);
    // Regions: the Plays toggles are off, and nothing is sent; Arrangement is
    // what is lit, Launcher again once Master mix is back.
    f.render->setSource(gui::RenderDialog::Source::Regions);
    f.frame();
    CHECK_FALSE(f.uiRoot().find("render.plays.launcher")->enabled);
    CHECK(f.uiRoot().find("render.plays.launcher")->hint.name == "Regions render the arrangement");
    CHECK_FALSE(f.render->renderArguments().find("performance"));
    CHECK(f.uiRoot().find("render.plays.arrangement")->valueText() == "on");
    CHECK(f.uiRoot().find("render.plays.launcher")->valueText() == "off");
    f.render->setSource(gui::RenderDialog::Source::Master);
    f.frame();
    CHECK(f.uiRoot().find("render.plays.launcher")->valueText() == "on");
    f.render->close();
}

TEST_CASE("the render dialog: a performance's file name follows Source until one is typed") {
    // The name is the source's pattern plus " performance"; stems need {track},
    // or every stem lands on one file (render.path).
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("track.add", R"({"name": "Keys"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    f.exec("clip.add",
           R"({"track": "tr_2", "scene": "sc_1", "notation": "voice keys; 1: C4:q r:*"})");
    f.render->open();
    f.render->setPlays(gui::RenderDialog::Plays::Launcher);
    const std::string mix = f.render->pattern();
    CHECK(f.render->renderArguments()["pattern"].asString() == mix + " performance");
    const auto dry = [&](const char* operation) {
        json::Value a = f.render->renderArguments();
        a.asObject().erase("analyze");
        a["operation"] = operation;
        return f.dispatcher->execute({"render.dry-run", a, kTestOrigin});
    };
    f.render->setSource(gui::RenderDialog::Source::Stems);
    f.frame();
    const std::string stems = f.render->pattern();
    REQUIRE(stems != mix);
    CHECK(f.render->renderArguments()["pattern"].asString() == stems + " performance");
    auto* name = dynamic_cast<ui::TextField*>(f.uiRoot().find("render.pattern"));
    REQUIRE(name);
    CHECK(name->text() == stems + " performance");
    {
        auto r = dry("stems");  // two stems, two files
        REQUIRE(r);
        CHECK((*r)["files"].size() == 2);
    }
    f.render->setSource(gui::RenderDialog::Source::Master);
    f.frame();
    CHECK(f.render->renderArguments()["pattern"].asString() == mix + " performance");
    // Typed, it is never overwritten: kept across sources.
    f.render->setField("render.pattern", "take {project}");
    f.render->setSource(gui::RenderDialog::Source::Stems);
    f.frame();
    CHECK(f.render->renderArguments()["pattern"].asString() == "take {project}");
    f.render->close();
}

TEST_CASE("the render dialog: the launcher's Start and End are checked as one range") {
    // No stale error blocks a range in order, and a pair out of order never
    // reaches the engine after Plays switches away and back.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    f.render->open();
    f.render->setDebounceMs(0);
    f.render->setPlays(gui::RenderDialog::Plays::Launcher);  // bars 1 to 5
    // Refused by the dialog's own check: the preview names the field.
    const auto refused = [&] {
        f.render->refreshPreview();
        return f.render->refusal() == "End is not after Start.";
    };
    SUBCASE("End typed after a Start past it") {
        f.render->setField("render.perf.start", "9");
        CHECK(refused());
        f.render->setField("render.perf.end", "13");
        CHECK_FALSE(refused());
        json::Value p = f.render->renderArguments()["performance"];
        CHECK(p["start_beat"].asDouble() == 32);
        CHECK(p["end_beat"].asDouble() == 48);
        // Out of order again from End: its error, then cleared from Start.
        f.render->setField("render.perf.end", "5");
        CHECK(refused());
        f.render->setField("render.perf.start", "1");
        CHECK_FALSE(refused());
    }
    SUBCASE("away and back: the range starts again from its default") {
        f.render->setField("render.perf.start", "9");
        f.render->setPlays(gui::RenderDialog::Plays::Arrangement);
        f.render->setPlays(gui::RenderDialog::Plays::Launcher);
        CHECK_FALSE(refused());
        json::Value p = f.render->renderArguments()["performance"];
        CHECK(p["start_beat"].asDouble() < p["end_beat"].asDouble());
        f.render->refreshPreview();
        CHECK(f.render->refusal().empty());
    }
    f.render->close();
}

TEST_CASE("the render dialog: every not-as-heard reason has the dialog's words") {
    // render.md's table of reasons, read from the spec so a new reason
    // fails until it has words: each reads in words, never as its code (the
    // fallback for one the dialog does not know); given and from_launcher
    // say nothing on the line.
    using End = engine::CaptureEnd;
    std::ifstream spec(std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR)
                           .parent_path()
                           .parent_path()
                           .parent_path()
                           .parent_path() /
                       "docs" / "specs" / "render.md");
    REQUIRE(spec);
    std::set<std::string> reasons;
    bool inTable = false;
    for (std::string line; std::getline(spec, line);) {
        if (line.starts_with("| Reason | When |")) {
            inTable = true;
            continue;
        }
        if (!inTable || line.starts_with("|---") || line.starts_with("| ---")) continue;
        if (!line.starts_with("| `")) break;  // the table's end
        const std::size_t open = line.find('`') + 1;
        reasons.insert(line.substr(open, line.find('`', open) - open));
    }
    CHECK(reasons.size() >= 12);
    for (const char* plain : {"given", "from_launcher"}) {
        CHECK(reasons.contains(plain));
        reasons.erase(plain);
    }
    for (const std::string& reason : reasons) {
        INFO(reason);
        std::string asCode = reason;
        std::replace(asCode.begin(), asCode.end(), '_', ' ');
        const std::string words = gui::notHeardWords(reason, End::None);
        CHECK_FALSE(words.empty());
        CHECK(words != asCode);
    }
    // True for a capture kept across Restart audio too: the restart is for a
    // new capture.
    CHECK(gui::notHeardWords("launch_unlogged", End::None) ==
          "a launch was lost from the log before or during it (a new capture after Restart audio "
          "in Edit > Audio device starts clean)");
    // Always listed after began_mid_run, so the line reads on from it.
    CHECK(gui::notHeardWords("began_in_note", End::None) ==
          "a note was already sounding where it began (the render leaves that note out)");
    CHECK(gui::notHeardWords("given", End::None).empty());
    CHECK(gui::notHeardWords("from_launcher", End::None).empty());
    CHECK(gui::notHeardWords("something_new", End::None) == "something new");
}

TEST_CASE("the render dialog: every refusal reads in the dialog's words") {
    // From the code and the path only; never the message, the hint, a path or a
    // command name. The codes are those every render.* command declares in the
    // registry (render.md); Add to the project, whose item.add is not a
    // render's, keeps its own sentence (below). One the dialog does not know
    // reads one plain sentence, and the full error goes to the log.
    Fixture f;
    if (!f.ok) return;
    const char* text = "engine text";
    const char* hint = "a hint for command callers";
    // The paths a code is answered at, where its words go by path (one code,
    // several causes); any other code is checked at no path.
    const std::map<std::string, std::vector<std::string>> paths{
        {"render.empty",
         {"", "/end_beat", "/bounds", "/tracks", "/performance/end_beat", "/performance/frames"}},
        {"render.args",
         {"", "/seamless_loop", "/trim", "/handles_s", "/limit_true_peak_db", "/start_beat",
          "/end_beat", "/performance"}},
        {"render.normalize", {"", "/limit_true_peak_db"}},
        {"render.performance.launches",
         {"/performance/launches/2/frame", "/performance/launches/2/clip"}},
        {"render.performance.no_clip", {"/performance/launches/2/clip"}},
        {"render.performance.clip_track", {"/performance/launches/2/clip"}},
        {"clip.unknown", {"/performance/launches/1/clip"}},
        {"track.frozen", {"/performance/launches/1/clip"}},
        {"track.unknown", {""}},
        {"launch.capture", {"/performance"}},
        {"render.loop", {"/performance/loop"}},
    };
    using Action = gui::RenderAction;
    // A sentence must be true for the action that was refused: the same reader
    // or writer code names the renders folder for a render and your presets for
    // a preset.
    const auto check = [&](Action action, const std::string& code, const std::string& path) {
        INFO(code << " at " << path << " (action " << int(action) << ")");
        const std::string words = wordsFor(Error(code, text, "/args" + path, hint), action);
        CHECK_FALSE(words.empty());
        CHECK(words.find(text) == std::string::npos);
        CHECK(words.find(hint) == std::string::npos);
        CHECK(words.find(code) == std::string::npos);
        for (const char* command : {"render.mix", "render.stems", "render.regions",
                                    "render.dry-run", "render.queue", "render.preset"})
            CHECK(words.find(command) == std::string::npos);  // no command name
        CHECK(words.find("/args") == std::string::npos);
        if (!path.empty()) CHECK(words.find(path) == std::string::npos);
        CHECK(words != kNoWords);
        if (action == Action::Preset) CHECK(words.find("renders folder") == std::string::npos);
        if (action == Action::Render) CHECK(words.find("preset file") == std::string::npos);
    };
    // Every render.* command, each under the action it serves (the
    // registry gives command and code; the table gives path): the preset
    // commands under Preset, the rest (the renders, a job's own codes
    // included, the settings, the queue) under Render (4caf3a4d).
    std::set<std::string> declared;                 // by any of them
    std::map<Action, std::set<std::string>> under;  // by the action's commands
    std::size_t walked = 0;
    for (const cmd::CommandInfo* command : f.registry.all()) {
        if (!command->name.starts_with("render.")) continue;
        ++walked;
        const Action action =
            command->name.starts_with("render.preset.") ? Action::Preset : Action::Render;
        for (const cmd::ErrorSpec& e : command->errors) {
            declared.insert(e.code);
            under[action].insert(e.code);
        }
    }
    CHECK(walked >= 13);
    for (const char* name : {"render.mix", "render.stems", "render.regions", "render.dry-run",
                             "render.preset.save", "render.preset.delete"}) {
        INFO(name);
        REQUIRE(f.registry.find(name));
        CHECK_FALSE(f.registry.find(name)->errors.empty());
    }
    // A family ("json.parse.*") is one sentence for every member: two
    // members stand for it.
    const auto members = [](const std::string& code) {
        if (!code.ends_with(".*")) return std::vector<std::string>{code};
        const std::string stem = code.substr(0, code.size() - 1);
        return std::vector<std::string>{stem + "trailing_comma", stem + "unexpected_end"};
    };
    // Codes only reading a preset file answers: always at the argument that
    // named it (/args/default or /args/name, render.md), checked there
    // below, never at no path. A render's own reads (its media) are at no
    // path; a preset command's at no path are its writes.
    const auto fileReadOnly = [](Action action, const std::string& family) {
        return family.starts_with("json.parse.") ||
               (action == Action::Preset && (family == "file.read" || family == "file.too_large"));
    };
    for (const auto& [action, codes] : under)
        for (const std::string& family : codes)
            for (const std::string& code : members(family)) {
                if (fileReadOnly(action, family)) continue;
                const auto at = paths.find(code);
                for (const std::string& path :
                     at == paths.end() ? std::vector<std::string>{""} : at->second)
                    check(action, code, path);
            }
    // The user's render default: its file's own codes at /args/default and any
    // code at /args/default/settings/… speak of the default as read, under
    // every action, never a write or another folder. Other codes answered at
    // /default are not its read and keep their words.
    const std::string defaultRead =
        "Your saved render default cannot be read. Save your settings as the default again.";
    const auto readOfFile = [](const std::string& code) {
        return code == "file.open" || code == "file.read" || code == "file.too_large" ||
               code.starts_with("json.parse.") || code.starts_with("schema.");
    };
    for (const auto& [action, codes] : under)
        for (const std::string& family : codes)
            for (const std::string& code : members(family)) {
                INFO(code << " at the default (action " << int(action) << ")");
                const std::string file = wordsFor(Error(code, text, "/args/default", hint), action);
                if (readOfFile(code))
                    CHECK(file == defaultRead);
                else
                    CHECK(file.find("render default") == std::string::npos);
                const std::string member = wordsFor(
                    Error(code, text, "/args/default/settings/outputs/0/format", hint), action);
                CHECK(member ==
                      "Your saved render default has a setting that cannot be used. Save your "
                      "settings as the default again.");
            }
    // The schema's codes for a default file that is not a preset (not an
    // object, no settings, another schema) are its read; delete {default}'s
    // preset_write and load or delete {default}'s preset_unknown are not.
    for (const auto& [code, path] :
         {std::pair{"schema.type", "/args/default"}, std::pair{"schema.required", "/args/default"},
          std::pair{"schema.invalid", "/args/default/schema"}}) {
        INFO(code << " at " << path);
        for (Action action : {Action::Preset, Action::Render})
            CHECK(wordsFor(Error(code, text, path, hint), action) == defaultRead);
    }
    CHECK(wordsFor(Error("render.preset_write", text, "/args/default", hint), Action::Preset) ==
          "Your presets folder cannot be written to.");
    CHECK(wordsFor(Error("render.preset_unknown", text, "/args/default", hint), Action::Preset) ==
          "That preset is not found.");
    // A named preset read (render.preset.load {name}, 7024d3b3, and a
    // damaged preset render.preset.list reports): its file's own codes at
    // /args/name (the schema's for a file that is not a preset too) and any
    // code at /args/name/settings/… are a read under Preset; preset_name and
    // preset_unknown answer at /args/name too and keep their words (told
    // apart by the code).
    const std::string presetRead =
        "That preset cannot be read. Delete it, or save a preset under its name to replace it.";
    for (const std::string& family : under[Action::Preset])
        for (const std::string& code : members(family)) {
            INFO(code << " at the preset's name");
            CHECK(wordsFor(Error(code, text, "/args/name/settings/tail_s", hint), Action::Preset) ==
                  "That preset has a setting that cannot be used. Delete it, or save a preset "
                  "under its name to replace it.");
            const std::string at = wordsFor(Error(code, text, "/args/name", hint), Action::Preset);
            if (readOfFile(code))
                CHECK(at == presetRead);
            else
                CHECK(at != presetRead);
        }
    for (const auto& [code, path] :
         {std::pair{"schema.type", "/args/name"}, std::pair{"schema.required", "/args/name"},
          std::pair{"schema.invalid", "/args/name/schema"}}) {
        INFO(code << " at " << path);
        CHECK(wordsFor(Error(code, text, path, hint), Action::Preset) == presetRead);
    }
    CHECK(wordsFor(Error("render.preset_unknown", text, "/args/name", hint), Action::Preset) ==
          "That preset is not found.");
    CHECK(wordsFor(Error("render.preset_name", text, "/args/name", hint), Action::Preset) ==
          "That preset name cannot be used.");
    // The path table names declared codes only, so it cannot go stale.
    for (const auto& [code, unused] : paths) {
        INFO(code);
        CHECK(declared.count(code) == 1);
    }
    // Add to the project: a rendered file that is gone, or that cannot be
    // copied into the project's media, says so (item.import's own codes are not
    // the render's, so only these are worded).
    for (const char* code : {"audio.open", "audio.read", "audio.decode", "audio.format",
                             "file.read", "file.write", "file.open", "media.copy", "media.write"}) {
        INFO(code);
        const std::string words =
            wordsFor(Error(code, text, "/files/0", hint), Action::AddToProject);
        CHECK(words.find("rendered file") != std::string::npos);
        CHECK(words.find("the render plays") == std::string::npos);
        CHECK(words.find("renders folder") == std::string::npos);
    }
    // A code that is not about the file has none, never the render's: the
    // dialog says the action's own sentence.
    for (const char* code : {"track.unknown", "render.format", "notation.parse"}) {
        INFO(code);
        CHECK(wordsFor(Error(code, text, "/args/track", hint), Action::AddToProject) == kNoWords);
    }
    // A clip of another track is not "out of order", and the words say what
    // plays.
    CHECK(wordsFor(Error("render.performance.clip_track", text, "/args/performance/launches/0/clip",
                         hint)) ==
          "A clip the launcher plays is not on its track in this version.");
    // One code, several causes: the words go by code and path together. "End is
    // not after Start." only for the launcher's End.
    const auto said = [&](const char* code, const char* path) {
        return wordsFor(Error(code, text, path, hint));
    };
    CHECK(said("render.empty", "/args/performance/end_beat") == "End is not after Start.");
    CHECK(said("render.empty", "/args/end_beat") == "There is nothing to render in this range.");
    CHECK(said("render.empty", "/args/bounds") == "No loop is set.");
    CHECK(said("render.empty", "/args/tracks") == "There is no track to render as a stem.");
    CHECK(said("render.path", "/args/pattern").find("{track}") == std::string::npos);
    CHECK(said("render.path", "/args/pattern").find("folder") != std::string::npos);
    CHECK(said("engine.process_error", "") == "A plug-in failed during the render.");
    CHECK(said("file.write", "").find("could not be written") != std::string::npos);
    // Regions: nothing to render is said of the regions.
    CHECK(gui::refusalWords(Error("render.empty", text, "/args", hint), {.regions = true}) ==
          "No checked region has anything to render.");
    // Unknown: one plain sentence; the whole error in the log.
    std::vector<std::string> logged;
    f.notices.onLog = [&](const std::string& line) { logged.push_back(line); };
    CHECK(f.render->words(Error("engine.something_new", text, "/args/x", hint)) ==
          "The render could not be made.");
    REQUIRE(logged.size() == 1);
    CHECK(logged[0].find("engine.something_new") != std::string::npos);
    CHECK(logged[0].find(text) != std::string::npos);
    CHECK(logged[0].find(hint) != std::string::npos);
}

TEST_CASE("the render dialog: Render and the queue say a refusal in the dialog's words") {
    // The Launcher on an earlier version where the clip it plays does not exist
    // yet; the preview, Render and Add to queue say so without the command, the
    // clip's id or the engine's text.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    const std::uint64_t before = f.app->head().version;
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    backend.run(4);
    f.app->tick();
    std::vector<std::string> logged;
    f.notices.onLog = [&](const std::string& line) { logged.push_back(line); };
    f.render->open();
    f.render->setDebounceMs(0);
    f.render->setPlays(gui::RenderDialog::Plays::Launcher);
    f.frame();
    auto* version = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.version"));
    REQUIRE(version);
    version->onChange("version:" + std::to_string(before));
    f.render->refreshPreview();
    const auto clean = [](const std::string& s) {
        INFO(s);
        CHECK(s.find("render.mix") == std::string::npos);
        CHECK(s.find("cl_1") == std::string::npos);
        CHECK(s.find("queue:") == std::string::npos);
    };
    // Once, on the red line: the preview area and the status line say nothing
    // of it.
    const std::string words = "A clip the launcher plays is not in this version.";
    CHECK(f.render->refusal() == words);
    CHECK(f.render->preview().empty());
    CHECK(f.render->statusText().empty());
    REQUIRE(f.uiRoot().find("render.diagnostic"));
    CHECK(f.uiRoot().find("render.diagnostic")->valueText() == words);
    f.render->run();
    CHECK(f.render->refusal() == words);
    CHECK(f.render->statusText().empty());
    clean(f.render->refusal());
    f.render->addToQueue();
    CHECK(f.render->refusal() == words);
    CHECK(f.render->statusText().empty());
    clean(f.render->refusal());
    CHECK(logged.empty());  // every refusal here has words
    f.render->close();
}

TEST_CASE(
    "the render dialog: a clip that starts shows its note and leaves the field being typed in") {
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.render->open();
    f.frame();
    auto* name = f.uiRoot().find("render.pattern");
    REQUIRE(name);
    f.uiRoot().focus(name);
    CHECK_FALSE(f.uiRoot().find("render.clips.note")->visibleInTree());
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    backend.run(4);
    f.app->tick();
    f.render->tick();
    f.frame();
    CHECK(f.uiRoot().find("render.clips.note")->visibleInTree());
    CHECK(f.uiRoot().focused() == name);
    f.render->close();
}

TEST_CASE("the render dialog's Launcher range starts at the playhead's bar, for the clip playing") {
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    // Six beats: the range rounds up to whole bars (two).
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:w | C3:h r:h"})");
    f.exec("clip.set", R"({"clip": "cl_1", "length": 6})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    backend.run(4);
    f.app->tick();
    f.render->open();
    f.render->setPlays(gui::RenderDialog::Plays::Launcher);
    f.frame();
    json::Value p = f.render->renderArguments()["performance"];
    const auto transport = requireValue(f.app->transport().state());
    const time::TimeMap& tm = *f.app->head().timeMap;
    const double start = tm.beatOfBar(tm.barBeat(transport.beat).bar);
    CHECK(p["start_beat"].asDouble() == doctest::Approx(start));
    CHECK(p["end_beat"].asDouble() == doctest::Approx(start + 8));
    f.render->close();
}

TEST_CASE("the render dialog's Last capture: as heard, on the version it played on") {
    // render.md: "captured" renders the capture as heard; the dialog
    // asks the dry run before the render and shows why not in its words.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    const auto take = [&](bool edit) {
        f.exec("launch.capture", R"({"on": true})");
        f.exec("launch.clip", R"({"clip": "cl_1"})");
        // Stopped, a launch only queues: play (the second take follows a stop).
        if (!f.exec("launch.state", "{}")["playing"].asBool()) f.exec("transport.play", "{}");
        backend.run(96000 / 256);
        f.app->tick();
        // An edit that compiles a plan (a mix parameter alone does not).
        if (edit) {
            f.exec("item.add", R"({"track": "tr_1", "bar": 3, "notation": "voice bass; 1: E3:w"})");
            // The engine loads it once its sources are prepared (a worker),
            // on a later pass.
            const auto start = std::chrono::steady_clock::now();
            while (f.app->engine()->latestSession()->items.empty()) {
                REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::minutes(1));
                backend.run(1);
                f.app->tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        backend.run(96000 / 256);
        f.app->tick();
        f.exec("transport.stop", "{}");
        backend.run(1);  // the stop heard, so the next take sees it stopped
        f.app->tick();
    };
    take(false);
    REQUIRE(f.app->captures().current());
    const std::uint64_t played = f.app->captures().current()->capture.version;
    f.render->open();
    f.render->setDebounceMs(0);
    CHECK(f.uiRoot().find("render.plays.capture")->enabled);
    f.render->setPlays(gui::RenderDialog::Plays::Capture);
    f.render->refreshPreview();
    f.frame();
    json::Value a = f.render->renderArguments();
    CHECK(a["performance"].asString() == "captured");
    CHECK_FALSE(a.find("version"));  // the capture's own, the command's default
    REQUIRE(f.uiRoot().find("render.version.played"));
    CHECK(f.uiRoot().find("render.version.played")->valueText() ==
          "As played (v" + std::to_string(played) + ")");
    CHECK(f.render->asHeardText() == "As heard");
    REQUIRE(f.uiRoot().find("render.perf.range"));
    CHECK(f.uiRoot().find("render.perf.range")->valueText().rfind("Bars 1.1.000 – ", 0) == 0);
    f.snapshot("render-last-capture.png");
    // The render through the dialog's arguments equals the command's own.
    json::Value mine = f.render->renderArguments();
    mine.asObject().erase("analyze");
    mine["operation"] = "mix";
    auto theirs = json::Value::object({{"performance", "captured"}, {"operation", "mix"}});
    json::Value dryMine = f.exec("render.dry-run", json::writeCompact(mine));
    json::Value dryTheirs = f.exec("render.dry-run", json::writeCompact(theirs));
    CHECK(json::writeCompact(dryMine["performance"]) ==
          json::writeCompact(dryTheirs["performance"]));
    // Back to the arrangement: the as-heard line goes with the rebuild, and a
    // preview after it writes to nothing left behind (asan: no dangling label).
    f.render->setPlays(gui::RenderDialog::Plays::Arrangement);
    f.render->refreshPreview();
    f.frame();
    CHECK_FALSE(f.uiRoot().find("render.asheard"));
    f.render->setPlays(gui::RenderDialog::Plays::Capture);
    f.render->refreshPreview();
    f.frame();
    CHECK(f.render->asHeardText() == "As heard");
    // An edit during a new take, made while the dialog stays open: the dialog
    // follows the capture Render would play.
    take(true);
    f.render->followCapture();
    f.render->tick();  // as the app's loop: a preview only once the dialog is dirty
    f.frame();
    CHECK(f.render->asHeardText() ==
          "Not as heard: the session or a clip it played changed during it");
    REQUIRE(f.uiRoot().find("render.version.played"));
    CHECK(f.uiRoot().find("render.version.played")->valueText() ==
          "As played (v" + std::to_string(f.app->captures().current()->capture.version) + ")");
    // The queue pins this capture, and its label says which.
    f.render->addToQueue();
    CHECK(f.render->statusText().find("last capture as played (v" +
                                      std::to_string(f.app->captures().current()->capture.version) +
                                      ")") != std::string::npos);
    // Gone: Last capture is off and Plays goes back to Arrangement.
    f.app->stopEngine();
    f.app->captures().dropKept();
    REQUIRE_FALSE(f.app->captures().current());
    f.render->followCapture();
    f.frame();
    CHECK(f.render->plays() == gui::RenderDialog::Plays::Arrangement);
    CHECK_FALSE(f.uiRoot().find("render.plays.capture")->enabled);
    CHECK(f.uiRoot().find("render.plays.arrangement")->valueText() == "on");
    CHECK_FALSE(f.render->renderArguments().find("performance"));
    f.render->close();
}

TEST_CASE(
    "the render dialog: an action's refusal keeps the files; a failed job is on the red line") {
    // Only a refusal of the render the files describe clears them; an action's
    // refusal (here a preset an agent deleted) leaves them, and a later success
    // clears the red line. A failed job says so on the red line, not the status
    // line. A renders folder that cannot be made is not told to add {track}.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.render->open();
    f.render->setDebounceMs(0);
    f.frame();
    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    f.render->setField("render.end", "3");
    f.render->refreshPreview();
    f.render->tick();
    f.frame();
    const std::string files = f.render->preview();
    REQUIRE_FALSE(files.empty());
    preset->onChange("gone");
    f.render->tick();
    f.frame();
    CHECK(f.render->refusal() == "That preset is not found.");
    CHECK(f.render->preview() == files);
    CHECK(f.render->statusText().empty());
    // An action that succeeds clears an action's refusal, with no tick and no
    // refresh: Delete preset reports on the status line only.
    REQUIRE(f.render->savePreset("r177"));
    preset->onChange("gone");
    REQUIRE(f.render->refusal() == "That preset is not found.");
    REQUIRE(f.render->deletePreset("r177"));
    CHECK(f.render->statusText() == "deleted preset r177");
    CHECK(f.render->refusal().empty());

    // A renders folder under a folder that cannot be written: the job fails.
    const auto locked = f.dir / "locked";
    std::filesystem::create_directories(locked);
    f.app->setRendersDir(locked / "renders");
    std::filesystem::permissions(
        locked, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    struct Unlock {
        std::filesystem::path p;
        ~Unlock() {
            std::error_code ec;
            std::filesystem::permissions(p, std::filesystem::perms::owner_all, ec);
        }
    } unlock{locked};
    if (std::error_code ec; std::filesystem::create_directory(locked / "probe", ec)) {
        MESSAGE("this user can write a read-only folder; the failed job is not checked");
        return;
    }
    f.render->refreshPreview();
    f.render->run();
    f.finishRender();
    INFO(f.render->refusal());
    CHECK(f.render->refusal() ==
          "The file name or the renders folder cannot be used: check the folder, or choose "
          "another name.");
    CHECK(f.render->statusText().empty());
    f.render->close();
}

TEST_CASE("the render dialog: a refused preview outlives actions and their refusals") {
    // Save as default rebuilds nothing, so nothing asks the preview again; the
    // refusal of the render the files describe stays on the red line, as Render
    // is still refused. The preview's refusal changes only when a preview
    // answers. An action's refusal shows over it; the action's later success
    // clears that and the preview's reason comes back.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.render->open();
    f.render->setDebounceMs(0);
    f.frame();
    f.render->setField("render.end", "3");
    f.render->refreshPreview();
    REQUIRE_FALSE(f.render->preview().empty());
    f.render->setSource(gui::RenderDialog::Source::Regions);  // no region: nothing to render
    f.render->refreshPreview();
    f.frame();
    const std::string refused = "No checked region has anything to render.";
    REQUIRE(f.render->refusal() == refused);
    REQUIRE(f.render->preview().empty());
    for (int i = 0; i < 12; ++i) {
        f.render->tick();
        f.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    REQUIRE(f.render->refusal() == refused);
    const auto saveDefault = [&] {  // succeeds, rebuilds nothing
        REQUIRE(f.click("render.default"));
        for (int i = 0; i < 3; ++i) {
            f.render->tick();
            f.frame();
        }
        CHECK(f.render->statusText() == "saved as your default");
        CHECK(f.render->refusal() == refused);
    };
    saveDefault();
    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    preset->onChange("gone");
    REQUIRE(f.render->refusal() == "That preset is not found.");
    saveDefault();
    CHECK(f.uiRoot().find("render.diagnostic")->valueText() == refused);
    f.render->close();
}

TEST_CASE("the render dialog: a file's refusal names the action's file and folder") {
    // Add to the project of a rendered file that is gone is not "a file the
    // render plays". A preset that cannot be written names the presets folder,
    // not the renders folder.
    Fixture f;
    if (!f.ok) return;
    auto t = requireValue(f.dispatcher->execute(
        {"track.add", json::parse(R"({"name": "Bass"})").value(), kTestOrigin}));
    auto item = json::Value::object({{"track", t["track"]},
                                     {"position", 0.0},
                                     {"audio_file", (f.dir / "renders" / "gone.wav").string()}});
    auto added = requireError(f.dispatcher->execute({"item.add", item, kTestOrigin}));
    INFO(added.code << " at " << added.path);
    CHECK(wordsFor(added, gui::RenderAction::AddToProject) ==
          "The rendered file cannot be read: it may have been moved, deleted or damaged.");

    f.render->open();
    f.frame();
    REQUIRE(f.render->savePreset("p181"));
    std::filesystem::path folder;
    for (const auto& e : std::filesystem::recursive_directory_iterator(f.dir))
        if (e.path().filename() == "p181.json") folder = e.path().parent_path();
    REQUIRE_FALSE(folder.empty());
    std::filesystem::permissions(
        folder, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    struct Unlock {
        std::filesystem::path p;
        ~Unlock() {
            std::error_code ec;
            std::filesystem::permissions(p, std::filesystem::perms::owner_all, ec);
        }
    } unlock{folder};
    auto saved = f.render->savePreset("p181b");
    if (saved) {
        MESSAGE("this user can write a read-only folder; the preset write is not checked");
        return;
    }
    // The Save preset panel words it as a preset (its handler's Action).
    INFO(saved.error().code);
    CHECK(wordsFor(saved.error(), gui::RenderAction::Preset) ==
          "The preset file could not be written. Check that your presets folder can be written "
          "to.");
    // A delete in the same folder answers render.preset_write (c04ce61f);
    // its words are true for a delete as for a save.
    auto deleted = f.render->deletePreset("p181");
    REQUIRE_FALSE(deleted);
    CHECK(deleted.error().code == "render.preset_write");
    // A preset that is not there is not a write failure: still not found.
    auto missing = f.render->deletePreset("never-saved");
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == "render.preset_unknown");
    CHECK(wordsFor(missing.error(), gui::RenderAction::Preset) == "That preset is not found.");
    CHECK(wordsFor(deleted.error(), gui::RenderAction::Preset) ==
          "Your presets folder cannot be written to.");
    f.render->close();
}

TEST_CASE("the render dialog: a refused preset choice leaves Delete on the preset in use") {
    // An agent deletes "other" while the dialog lists it; picking it is
    // refused, the dropdown shows the preset in use again, and Delete preset
    // deletes that one, named on the status line.
    Fixture f;
    if (!f.ok) return;
    const auto listed = [&](const std::string& name) {
        auto list = requireValue(
            f.dispatcher->execute({"render.preset.list", json::Value::object(), kTestOrigin}));
        for (const auto& p : list["presets"].asArray())
            if (p.find("name") && p.find("name")->asString() == name) return true;
        return false;
    };
    f.exec("render.preset.save", R"({"name":"other","settings":{"tail_s":1}})");
    f.render->open();
    f.frame();
    REQUIRE(f.render->savePreset("mine"));
    f.frame();
    f.exec("render.preset.delete", R"({"name":"other"})");
    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    preset->choose("other");
    f.frame();
    CHECK(f.render->refusal() == "That preset is not found.");
    CHECK(preset->value() == "mine");
    REQUIRE(f.click("render.preset.delete"));
    f.frame();
    CHECK_FALSE(listed("mine"));
    CHECK(f.render->statusText() == "deleted preset mine");
    f.render->close();
}

TEST_CASE("the render dialog: the Preset dropdown shows what Delete preset deletes") {
    // The header is built once per open, so the dropdown is refreshed after a
    // save, a load, a delete and a refusal; "—" means no preset in use, and
    // Delete then deletes nothing.
    Fixture f;
    if (!f.ok) return;
    const auto listed = [&](const std::string& name) {
        auto list = requireValue(
            f.dispatcher->execute({"render.preset.list", json::Value::object(), kTestOrigin}));
        for (const auto& p : list["presets"].asArray())
            if (p.find("name") && p.find("name")->asString() == name) return true;
        return false;
    };
    const auto offered = [](const ui::Dropdown& d, const std::string& name) {
        for (const auto& c : d.choices())
            if (c.value == name) return true;
        return false;
    };
    f.exec("render.preset.save", R"({"name":"A","settings":{"tail_s":1}})");
    f.exec("render.preset.save", R"({"name":"gone","settings":{"tail_s":2}})");
    f.render->open();
    f.frame();
    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    // Choose A, save B: B is listed and shown.
    preset->choose("A");
    f.frame();
    REQUIRE(f.render->savePreset("B"));
    f.frame();
    CHECK(offered(*preset, "B"));
    CHECK(preset->value() == "B");
    CHECK(preset->label() == "B (yours)");
    // A refused choice: the list drops it and the label is the preset in use.
    f.exec("render.preset.delete", R"({"name":"gone"})");
    preset->choose("gone");
    f.frame();
    CHECK(f.render->refusal() == "That preset is not found.");
    CHECK(preset->value() == "B");
    CHECK(preset->label() == "B (yours)");
    CHECK_FALSE(offered(*preset, "gone"));
    // Delete deletes what is shown, and the dropdown shows "—" after it.
    REQUIRE(f.click("render.preset.delete"));
    f.frame();
    CHECK(f.render->statusText() == "deleted preset B");
    CHECK_FALSE(listed("B"));
    CHECK(listed("A"));
    CHECK(preset->value().empty());
    CHECK_FALSE(offered(*preset, "B"));
    // M: load A, then "—": Delete deletes nothing.
    preset->choose("A");
    f.frame();
    REQUIRE(preset->value() == "A");
    preset->choose("");
    f.frame();
    REQUIRE(f.click("render.preset.delete"));
    f.frame();
    CHECK(listed("A"));
    f.render->close();
}

TEST_CASE("the render dialog: a render default that cannot be read says so, as a read") {
    // file.open is a reader's code too; reading the default answers it at
    // /args/default, which the dialog words as the default that cannot be read,
    // under Preset and under Render.
    Fixture f;
    if (!f.ok) return;
    f.render->open();
    f.frame();
    REQUIRE(f.render->savePreset("mine"));
    REQUIRE(f.render->saveAsDefault());
    f.frame();
    std::filesystem::path file;
    for (const auto& e : std::filesystem::recursive_directory_iterator(f.dir))
        if (e.path().filename() == "default.json") file = e.path();
    REQUIRE_FALSE(file.empty());
    std::filesystem::permissions(file, std::filesystem::perms::none);
    struct Unlock {
        std::filesystem::path p;
        ~Unlock() {
            std::error_code ec;
            std::filesystem::permissions(p, std::filesystem::perms::owner_all, ec);
        }
    } unlock{file};
    if (std::ifstream probe(file); probe) {
        MESSAGE("this user can read a mode-000 file; not checked");
        return;
    }
    const std::string words =
        "Your saved render default cannot be read. Save your settings as the default again.";
    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    preset->choose("mine");  // render.preset.list reads the default
    f.frame();
    CHECK(f.render->refusal() == words);
    f.render->close();
    f.render->open();  // render.settings reads the default
    f.frame();
    CHECK(f.render->refusal() == words);
    f.render->close();
}

TEST_CASE("the render dialog: Save as default lists the presets a broken default hid") {
    // Every render.* command but a save of given settings reads the default, so
    // with one that cannot be read render.preset.list is refused: the dropdown
    // offers "—" only and the red line says why. Save as default, what that
    // sentence advises, lists the presets again. The file is damaged by its
    // content, which every platform reads alike: not JSON, at /args/default,
    // and a member that cannot be used, at /args/default/settings/….
    Fixture f;
    if (!f.ok) return;
    f.exec("render.preset.save", R"({"name":"mine","settings":{"tail_s":1}})");
    f.render->open();
    f.frame();
    REQUIRE(f.render->saveAsDefault());
    f.render->close();
    std::filesystem::path file;
    for (const auto& e : std::filesystem::recursive_directory_iterator(f.dir))
        if (e.path().filename() == "default.json") file = e.path();
    REQUIRE_FALSE(file.empty());
    const auto offered = [](const ui::Dropdown& d) {
        std::vector<std::string> values;
        for (const auto& c : d.choices()) values.push_back(c.value);
        return values;
    };
    const std::vector<std::tuple<std::string, std::string, std::string>> damages{
        {"X1", "{",
         "Your saved render default cannot be read. Save your settings as the default again."},
        {"X2",
         R"({"schema":"supple.render-preset/1.0","name":"default","settings":{"tail_s":"x"}})",
         "Your saved render default has a setting that cannot be used. Save your settings as the "
         "default again."}};
    for (const auto& [saved, content, words] : damages) {
        INFO(content);
        {
            std::ofstream out(file, std::ios::trunc);
            out << content;
        }
        f.render->open();
        f.frame();
        auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
        REQUIRE(preset);
        CHECK(offered(*preset) == std::vector<std::string>{""});
        CHECK(f.render->refusal() == words);
        // A preset saved meanwhile is not listed: "—" stays, the red line
        // says why after the save's status, and Delete deletes nothing.
        REQUIRE(f.render->savePreset(saved));
        f.frame();
        CHECK(f.render->statusText() == "saved preset " + saved);
        CHECK(f.render->refusal() == words);
        CHECK(offered(*preset) == std::vector<std::string>{""});
        CHECK(preset->value().empty());
        REQUIRE(f.click("render.preset.delete"));
        f.frame();
        CHECK(std::filesystem::exists(file.parent_path() / (saved + ".json")));
        // The save rebuilt the sections (the folder line marks the preview
        // dirty): the preview answers now, refused by the default still, so
        // that below only Save as default can make it ask again.
        f.render->setDebounceMs(0);
        f.render->tick();
        REQUIRE(f.render->refusal() == words);
        // The user does what the red line says: the presets are back, the
        // one just saved among them, and the preview the default refused
        // asks again.
        REQUIRE(f.click("render.default"));
        f.frame();
        CHECK(f.render->statusText() == "saved as your default");
        const auto now = offered(*preset);
        CHECK(std::find(now.begin(), now.end(), "mine") != now.end());
        CHECK(std::find(now.begin(), now.end(), saved) != now.end());
        CHECK(preset->value().empty());
        CHECK(f.render->refusal() == words);  // the preview's, until it asks again
        // Nothing else edited: only Save as default makes it ask again.
        f.render->tick();
        f.frame();
        CHECK(f.render->refusal() != words);
        f.render->close();
    }
}

TEST_CASE("the render dialog: a damaged preset is offered as damaged, and can be deleted") {
    // render.preset.list reports a user preset whose file cannot be read as
    // damaged. The dropdown offers it so; choosing it says it cannot be read
    // and leaves it chosen with the settings before it, so Delete preset
    // removes it; Save preset under its name replaces it.
    Fixture f;
    if (!f.ok) return;
    for (const char* save :
         {R"({"name":"p","settings":{"tail_s":1}})", R"({"name":"q","settings":{"tail_s":2}})"})
        REQUIRE(
            f.dispatcher->execute({"render.preset.save", json::parse(save).value(), kTestOrigin}));
    std::filesystem::path folder;
    for (const auto& e : std::filesystem::recursive_directory_iterator(f.dir))
        if (e.path().filename() == "p.json") folder = e.path().parent_path();
    REQUIRE_FALSE(folder.empty());
    const auto damage = [&](const char* name) {
        std::ofstream out(folder / (std::string(name) + ".json"), std::ios::trunc);
        out << "{";  // not JSON
    };
    const auto labelOf = [](const ui::Dropdown& d, const std::string& name) {
        for (const auto& c : d.choices())
            if (c.value == name) return c.label;
        return std::string();
    };
    const std::string words =
        "That preset cannot be read. Delete it, or save a preset under its name to replace it.";
    f.render->open();
    f.frame();
    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    CHECK(labelOf(*preset, "p") == "p (yours)");
    preset->choose("q");
    f.frame();
    REQUIRE(preset->value() == "q");
    // Damaged after the dialog listed it: chosen, refused, still offered.
    damage("p");
    preset->choose("p");
    f.frame();
    CHECK(f.render->refusal() == words);
    CHECK(preset->value() == "p");
    CHECK(preset->label() == "p (damaged)");
    const json::Value* tail = f.render->settings().find("tail_s");
    REQUIRE(tail);
    CHECK(tail->asDouble() == doctest::Approx(2.0));  // q's, as before
    // Delete preset removes the file it cannot read.
    REQUIRE(f.click("render.preset.delete"));
    f.frame();
    CHECK(f.render->statusText() == "deleted preset p");
    CHECK_FALSE(std::filesystem::exists(folder / "p.json"));
    CHECK(preset->value().empty());
    CHECK(labelOf(*preset, "p").empty());
    f.render->close();
    // Damaged when the dialog opens: offered as damaged; saved over, it is
    // a preset again. One with a member that cannot be used says so, by the
    // member's path the list gives.
    damage("q");
    {
        std::ofstream out(folder / "r.json", std::ios::trunc);
        out << R"({"schema":"supple.render-preset/1.0","name":"r","settings":{"tail_s":"x"}})";
    }
    f.render->open();
    f.frame();
    preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    CHECK(labelOf(*preset, "q") == "q (damaged)");
    preset->choose("q");
    f.frame();
    CHECK(f.render->refusal() == words);
    REQUIRE(preset->value() == "q");
    REQUIRE(f.render->savePreset("q"));
    f.frame();
    CHECK(f.render->statusText() == "saved preset q");
    CHECK(preset->label() == "q (yours)");
    preset->choose("");
    preset->choose("q");
    f.frame();
    CHECK(f.render->statusText() == "loaded preset q; Render writes it to the project");
    CHECK(labelOf(*preset, "r") == "r (damaged)");
    preset->choose("r");
    f.frame();
    CHECK(f.render->refusal() ==
          "That preset has a setting that cannot be used. Delete it, or save a preset under its "
          "name to replace it.");
    CHECK(preset->value() == "r");
    f.render->close();
}

TEST_CASE("the render dialog: a preset that cannot be read says so, as a read") {
    // 7024d3b3: render.preset.load {name} answers a file it cannot open or
    // parse at /args/name; under Preset that is a preset that cannot be
    // read, never a write.
    Fixture f;
    if (!f.ok) return;
    f.exec("render.preset.save", R"({"name":"p","settings":{"tail_s":1}})");
    std::filesystem::path file;
    for (const auto& e : std::filesystem::recursive_directory_iterator(f.dir))
        if (e.path().filename() == "p.json") file = e.path();
    REQUIRE_FALSE(file.empty());
    const auto load = [&] {
        return f.dispatcher->execute(
            {"render.preset.load", json::parse(R"({"name":"p"})").value(), kTestOrigin});
    };
    const std::string words =
        "That preset cannot be read. Delete it, or save a preset under its name to replace it.";
    {
        std::ofstream out(file, std::ios::trunc);
        out << "{\"settings\": ";  // not JSON
    }
    auto damaged = requireError(load());
    INFO(damaged.code << " at " << damaged.path);
    CHECK(damaged.path == "/args/name");
    CHECK(wordsFor(damaged, gui::RenderAction::Preset) == words);
    std::filesystem::permissions(file, std::filesystem::perms::none);
    struct Unlock {
        std::filesystem::path p;
        ~Unlock() {
            std::error_code ec;
            std::filesystem::permissions(p, std::filesystem::perms::owner_all, ec);
        }
    } unlock{file};
    if (std::ifstream probe(file); probe) {
        MESSAGE("this user can read a mode-000 file; the unreadable case is not checked");
        return;
    }
    auto unreadable = requireError(load());
    INFO(unreadable.code << " at " << unreadable.path);
    CHECK(wordsFor(unreadable, gui::RenderAction::Preset) == words);
}

TEST_CASE("the render dialog: Add to the project of a damaged render reads as unreadable") {
    // A file that is not the WAV it names answers audio.format, which is the
    // reader's case, not the render's outputs.
    Fixture f;
    if (!f.ok) return;
    auto t = requireValue(f.dispatcher->execute(
        {"track.add", json::parse(R"({"name": "Bass"})").value(), kTestOrigin}));
    std::filesystem::create_directories(f.dir / "renders");
    const auto file = f.dir / "renders" / "damaged.wav";
    {
        std::ofstream out(file, std::ios::binary);
        static const char bytes[] = "RIFF\x10\x00\x00\x00WAVEjunk";
        out.write(bytes, sizeof bytes - 1);
    }
    auto item = json::Value::object(
        {{"track", t["track"]}, {"position", 0.0}, {"audio_file", file.string()}});
    auto added = requireError(f.dispatcher->execute({"item.add", item, kTestOrigin}));
    INFO(added.code << " at " << added.path);
    CHECK(wordsFor(added, gui::RenderAction::AddToProject) ==
          "The rendered file cannot be read: it may have been moved, deleted or damaged.");
}

TEST_CASE("the render dialog: a looped capture's range ends at the loop's end") {
    // render.md: a capture that ran past the loop's end covers the song up
    // to it, played as wraps; the range line says so before the dry run answers
    // and after, and so does the queue's label.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    f.exec("transport.loop", R"({"start_beat": 0, "end_beat": 4, "enabled": true})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("launch.capture", R"({"on": true})");
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    if (!f.exec("launch.state", "{}")["playing"].asBool()) f.exec("transport.play", "{}");
    backend.run(3 * 48000 / 256);  // six beats at 120: one wrap of the bar
    f.app->tick();
    f.exec("transport.stop", "{}");
    backend.run(1);
    f.app->tick();
    const auto capture = f.app->captures().current();
    REQUIRE(capture);
    REQUIRE(capture->capture.loop.active());
    REQUIRE(capture->endBeat > 4);  // its running length is past the loop's end
    f.render->open();
    f.render->setPlays(gui::RenderDialog::Plays::Capture);
    f.frame();
    // The span in bars, and the time the render runs: the wraps make it
    // longer than the span, and the line says it looped.
    const std::string head = "Bars 1.1.000 – 2.1.000, looped · 0:";
    const double ran = static_cast<double>(capture->capture.frames) / 48000;  // about 3 s
    const auto lineSeconds = [&] {
        REQUIRE(f.uiRoot().find("render.perf.range"));
        const std::string line = f.uiRoot().find("render.perf.range")->valueText();
        INFO(line);
        REQUIRE(line.rfind(head, 0) == 0);
        return std::stod(line.substr(head.size()));
    };
    CHECK(lineSeconds() == doctest::Approx(ran).epsilon(1e-4));
    f.render->setDebounceMs(0);
    f.render->refreshPreview();
    f.frame();
    CHECK(lineSeconds() == doctest::Approx(ran).epsilon(1e-4));
    // The line's time is the file's length in the preview (Tail is off; the
    // preview says it to the hundredth).
    const std::string preview = f.render->preview();
    INFO(preview);
    const auto open = preview.find('(');
    REQUIRE(open != std::string::npos);
    CHECK(std::abs(std::stod(preview.substr(open + 1)) - lineSeconds()) <= 0.005);
    f.render->addToQueue();
    CHECK(f.render->statusText().find("bars 1–1") != std::string::npos);
    f.render->close();
}

TEST_CASE("the render dialog: a capture begun past the loop's end is not clamped to it") {
    // The engine's rule (render_performance.cpp): only a
    // capture begun before the loop's end wraps it. One begun past it covers
    // its own bars, before the dry run answers and after, and the queue's
    // label names them all, not only the first.
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    f.exec("transport.loop", R"({"start_beat": 0, "end_beat": 4, "enabled": true})");
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("transport.seek", R"({"seconds": 4})");  // beat 8, bar 3: past the loop
    backend.run(1);
    f.exec("launch.capture", R"({"on": true})");
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    if (!f.exec("launch.state", "{}")["playing"].asBool()) f.exec("transport.play", "{}");
    backend.run(4 * 48000 / 256);  // two bars at 120
    f.app->tick();
    f.exec("transport.stop", "{}");
    backend.run(1);
    f.app->tick();
    const auto capture = f.app->captures().current();
    REQUIRE(capture);
    REQUIRE(capture->capture.loop.active());
    REQUIRE(capture->capture.startSample >= capture->capture.loop.end);
    f.render->open();
    f.render->setPlays(gui::RenderDialog::Plays::Capture);
    f.frame();
    const auto line = [&] {
        REQUIRE(f.uiRoot().find("render.perf.range"));
        return f.uiRoot().find("render.perf.range")->valueText();
    };
    CHECK(line().rfind("Bars 3.1.000 – 5.1.000 · 0:0", 0) == 0);
    f.render->setDebounceMs(0);
    f.render->refreshPreview();
    f.frame();
    CHECK(line().rfind("Bars 3.1.000 – 5.1.000 · 0:0", 0) == 0);
    f.render->addToQueue();
    CHECK(f.render->statusText().find("bars 3–4") != std::string::npos);
    f.render->close();
}

TEST_CASE("the render dialog: a capture at another sample rate is not offered") {
    Fixture f;
    if (!f.ok) return;
    f.exec("track.add", R"({"name": "Bass"})");
    f.exec("scene.add", R"({"name": "A"})");
    f.exec("clip.add",
           R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:q r:*"})");
    // The device grants 44100 where the project runs at 48000.
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual, .grantedRate = 44100});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    f.exec("launch.capture", R"({"on": true})");
    f.exec("launch.clip", R"({"clip": "cl_1"})");
    backend.run(88200 / 256);
    f.app->tick();
    f.exec("transport.stop", "{}");
    f.app->tick();
    REQUIRE(f.app->captures().current());
    REQUIRE(f.app->captures().current()->sampleRate == 44100);
    f.render->open();
    f.frame();
    auto* capture = f.uiRoot().find("render.plays.capture");
    REQUIRE(capture);
    CHECK_FALSE(capture->enabled);
    CHECK(capture->hint.name ==
          "Captured at 44100 Hz; the project runs at 48000 Hz. Commit it in the launcher, "
          "then render the arrangement.");
    f.render->close();
}

TEST_CASE("render numeric fields reject non-finite values and overflowing integers") {
    Fixture f;
    if (!f.ok) return;
    f.render->open();
    f.render->setField("render.end", "2");  // bar 2: beat 4
    for (const auto& [field, label, value] : {std::tuple{"render.start", "Start: ", "nan"},
                                              {"render.tail", "Tail: ", "inf"},
                                              {"render.sample_rate", "Sample rate: ", "1e100"},
                                              {"render.channels", "Channels: ", "nan"},
                                              {"render.bit_depth", "Bit depth: ", "17"}}) {
        f.render->setField(field, value);
        f.render->addToQueue();
        CHECK(f.app->renders().queue().empty());
        CHECK(f.render->refusal().starts_with(label));
        f.render->refreshPreview();
        CHECK(f.render->refusal().starts_with(label));
        f.render->run();
        CHECK(f.render->job().empty());
        f.render->setField(field, "");
    }
}

TEST_CASE("render Start and End are bars and beats as the ruler writes them, typed back alike") {
    Fixture f;
    if (!f.ok) return;
    // An item to bar 5 (16 beats at 120 BPM: 8 s).
    const model::Id track = f.addTrack("Keys");
    REQUIRE(f.run("item.add", f.args({{"track", track.str()},
                                      {"position", 0.0},
                                      {"length", 16.0},
                                      {"notation", "1: C4:w | C4:w | C4:w | C4:w"}})));
    f.render->open();
    f.frame();
    auto node = [&](const char* id) {
        ui::Node* n = f.root->find(id);
        REQUIRE(n);
        return n;
    };
    auto text = [&](const char* id) { return node(id)->valueText(); };
    // Custom picked: the fields show the range in the ruler's bars and
    // beats, the time beside each, the length in beats and time.
    auto* range = dynamic_cast<ui::Dropdown*>(node("render.range"));
    REQUIRE(range);
    REQUIRE(range->onChange);
    range->onChange("custom");
    f.frame();
    CHECK(text("render.start") == "1.1.000");
    CHECK(text("render.end") == "5.1.000");
    CHECK(text("render.start.time") == "0:00.000");
    CHECK(text("render.end.time") == "0:08.000");
    CHECK(text("render.length") == "Length 16 beats · 0:08.000");
    // Typed as the field shows it, or shorter: bar 3 is beat 8, bar 5 beat 3
    // is beat 18, and "3.2.500" is half a beat after bar 3 beat 2.
    f.render->setField("render.start", "3");
    f.render->setField("render.end", "5.3.000");
    CHECK(f.render->settings().find("start_beat")->asDouble() == doctest::Approx(8));
    CHECK(f.render->settings().find("end_beat")->asDouble() == doctest::Approx(18));
    f.render->setField("render.start", "3.2.500");
    CHECK(f.render->settings().find("start_beat")->asDouble() == doctest::Approx(9.5));
    // What the field showed reads back as the same beat.
    f.render->setField("render.end", "5.1.000");
    CHECK(f.render->settings().find("end_beat")->asDouble() == doctest::Approx(16));
    // Not a position: the field says how to write one, nothing changes, and
    // the render is refused until it is fixed.
    f.render->setField("render.start", "three");
    CHECK(f.render->settings().find("start_beat")->asDouble() == doctest::Approx(9.5));
    f.render->addToQueue();
    CHECK(f.app->renders().queue().empty());
    CHECK(f.render->refusal().starts_with("Start: "));
}

TEST_CASE("the render dialog: the preview matches render.dry-run and a job lists its file") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));

    f.render->open();
    f.frame();
    // The controls show what the engine would use (render.settings).
    const auto shown = [&](const char* id) {
        auto* node = f.uiRoot().find(id);
        REQUIRE(node);
        return node->valueText();
    };
    CHECK(shown("render.range") == "Entire project");
    CHECK(shown("render.format") == "WAV");
    CHECK(shown("render.bit_depth") == "32-bit float");
    CHECK(shown("render.channels") == "Stereo");
    CHECK(shown("render.tail.text") == "0");
    CHECK(shown("render.normalize") == "Off");
    auto* rate = dynamic_cast<ui::TextField*>(f.uiRoot().find("render.sample_rate.text"));
    REQUIRE(rate);
    CHECK(rate->placeholder() == "Project (48000)");
    f.render->setField("render.end", "3");  // bar 3 (beat 8): fast and load-insensitive
    f.frame();
    CHECK(shown("render.range") == "Custom");
    f.render->setField("render.pattern", "preview-{counter:02}");
    f.render->refreshPreview();

    // The preview matches render.dry-run for the same arguments.
    auto dry = requireValue(f.run(
        "render.dry-run",
        f.args({{"operation", "mix"}, {"pattern", "preview-{counter:02}"}, {"end_beat", 8.0}})));
    std::string expected;
    for (const json::Value& file : dry["files"].asArray()) {
        const std::string path = file.find("path")->asString();
        expected +=
            (expected.empty() ? "" : "\n") + std::filesystem::path(path).filename().string();
    }
    REQUIRE_FALSE(expected.empty());
    CHECK(f.render->preview().find(expected.substr(0, expected.find('\n'))) == 0);

    // Editing the pattern updates the preview.
    const std::string before = f.render->preview();
    f.render->setField("render.pattern", "other-{counter:02}");
    f.render->refreshPreview();
    CHECK(f.render->preview() != before);
    CHECK(f.render->preview().find("other-01.wav") != std::string::npos);

    // Stems preview over two tracks names each track's file.
    f.render->setSource(gui::RenderDialog::Source::Stems);
    f.render->setField("render.pattern", "stem-{track_number:02}");
    f.render->refreshPreview();
    CHECK(f.render->preview().find("stem-01.wav") != std::string::npos);

    // A render job completes and lists its file.
    f.render->setSource(gui::RenderDialog::Source::Master);
    f.render->setField("render.pattern", "job-{counter:02}");
    f.render->refreshPreview();
    f.render->run();
    f.finishRender();
    REQUIRE(f.render->resultFiles().size() == 1);
    CHECK(std::filesystem::exists(f.render->resultFiles()[0]));
    CHECK(f.render->statusText().find("1 file") != std::string::npos);
    // The result list carries the analysis summary when the render has one.
    CHECK(f.uiRoot().find("render.results")->valueText().find("LUFS") != std::string::npos);

    // The render wrote the dialog's settings to the project first.
    CHECK(f.app->head().project->render.find("pattern"));
    // add_to_project: the file lands as an item on a new track (one undo step).
    const std::size_t tracksBefore = f.trackCount();
    const std::size_t historyBefore = f.historyCount();
    CHECK_FALSE(f.render->addToProject());
    f.render->setAddToProject(true);  // the checkbox (below the fold of the scroll view)
    f.frame();
    CHECK(f.render->addToProject());
    CHECK(f.uiRoot().find("render.add")->valueText() == "on");
    f.render->setField("render.pattern", "added-{counter:02}");
    f.render->refreshPreview();
    f.render->run();
    f.finishRender();
    f.dispatcher->flushJobEvents();  // the follow-up runs on the model thread
    REQUIRE(f.render->resultFiles().size() == 1);
    CHECK(f.trackCount() == tracksBefore + 1);
    CHECK(f.sourcePathOf("added-01") == f.render->resultFiles()[0]);
    // Two steps: "Render settings" (the changed pattern and add_to_project)
    // before the job, and the import after it.
    CHECK(f.historyCount() == historyBefore + 2);
    CHECK(f.app->head().project->render.find("add_to_project")->asBool());
}

TEST_CASE("the render dialog's results say what went wrong beside a file") {
    auto file = json::Value::object({{"path", "/renders/mix.wav"}, {"seconds", 2.0}});
    file["warnings"] = json::Value::array();
    file["warnings"].push_back("not added to the project: the disk is full");
    auto files = json::Value::array();
    files.push_back(file);
    const auto shown = gui::renderedFiles(json::Value::object({{"files", files}}));
    CHECK(shown.lines == "mix.wav  (2.00 s)\n    not added to the project: the disk is full");
}

TEST_CASE("the render dialog: FLAC, a second file, and the render queue") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    f.render->open();
    f.render->setField("render.end", "2");  // bar 2: beat 4
    f.render->setField("render.pattern", "q-{counter:02}");
    f.render->setField("render.format", "flac");
    f.render->setField("render.bit_depth", "24");
    // Below the fold of the dialog's page: pressed as a scroll to it would allow.
    auto press = [&](const char* id) {
        auto* button = dynamic_cast<ui::Button*>(f.uiRoot().find(id));
        REQUIRE_MESSAGE(button, id);
        button->onClick();
        f.frame();
    };
    press("render.tab.add");  // and a WAV beside it
    f.render->setField("render.format", "wav");
    f.render->setField("render.bit_depth", "16");
    f.render->refreshPreview();
    CHECK(f.render->preview().find("q-01.flac") != std::string::npos);  // the extension follows
    // Queue it, change the pattern, queue again: two pinned renders.
    f.click("render.queue.add");
    CHECK(f.app->renders().queue().size() == 1);
    CHECK(f.uiRoot().find("render.queue")->valueText() == "Queue (1)");
    f.render->setField("render.pattern", "r-{counter:02}");
    press("render.tab.remove.1");
    f.click("render.queue.add");
    REQUIRE(f.app->renders().queue().size() == 2);
    // The queue panel lists both; Render all runs them as one job.
    f.click("render.queue");
    f.frame();
    REQUIRE(f.uiRoot().find("render.queue.list"));
    CHECK(f.uiRoot().find("render.queue.list")->valueText().find("q-01.flac") != std::string::npos);
    f.snapshot("render-queue.png");
    f.click("render.queue.run");
    f.finishRender();
    f.dispatcher->flushJobEvents();  // finished renders leave the queue on the model thread
    REQUIRE(f.render->resultFiles().size() == 2);
    CHECK(f.render->resultFiles()[0].ends_with("q-01.flac"));
    CHECK(f.render->resultFiles()[1].ends_with("r-01.flac"));
    CHECK(std::filesystem::exists(f.app->rendersDir() / "q-01.wav"));  // its second file
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "r-01.wav"));
    CHECK(f.app->renders().queue().empty());
    f.render->tick();
    CHECK(f.uiRoot().find("render.queue")->valueText() == "Queue");
}

TEST_CASE("the render dialog shows the renders folder and follows a new choice") {
    Fixture f;
    if (!f.ok) {
        MESSAGE("skipped: no GUI");
        return;
    }
    int asked = 0;
    f.render->onChooseFolder = [&] {
        ++asked;
        f.app->setRendersDir(f.dir / "elsewhere");
        f.render->showFolder();
    };
    f.render->open();
    f.frame();
    CHECK(f.render->folderText().ends_with("/renders"));
    REQUIRE(f.click("render.folder.choose"));
    CHECK(asked == 1);
    CHECK(f.render->folderText().ends_with("/elsewhere"));
    auto dry =
        requireValue(f.run("render.dry-run", f.args({{"operation", "mix"}, {"end_beat", 4.0}})));
    REQUIRE(dry["files"].size() == 1);
    CHECK(std::filesystem::path(dry["files"].asArray()[0].find("path")->asString()).parent_path() ==
          f.dir / "elsewhere");
}

TEST_CASE("a reopened render dialog shows the stored settings, not unsaved edits") {
    Fixture f;
    REQUIRE(f.ok);
    f.render->open();
    f.render->setAddToProject(true);
    f.render->close();  // nothing rendered: nothing written
    CHECK(f.app->head().project->render.find("add_to_project") == nullptr);
    f.render->open();
    CHECK_FALSE(f.render->addToProject());
    f.render->close();
    REQUIRE(f.run("project.set",
                  f.args({{"render", json::parse(R"({"add_to_project":true})").value()}})));
    f.render->open();
    CHECK(f.render->addToProject());
    CHECK(f.uiRoot().find("render.add")->valueText() == "on");
}

TEST_CASE("render jobs keep refusals visible through progress and completion") {
    // Script the bus so progress, a second request, and completion cannot race.
    int starts = 0;
    auto status = json::parse(R"({"status":"running","progress":{"fraction":0.42}})").value();
    Fixture f;
    REQUIRE(f.ok);
    for (const char* name : {"render.mix", "render.queue.run", "job.get"}) {
        cmd::Command<json::Value, json::Value> command;
        command.name = name;
        command.version = 2;
        command.kind = cmd::Kind::Query;
        command.exposure = cmd::Exposure::Internal;
        command.run = [&, poll = command.name == "job.get"](const json::Value&,
                                                            cmd::Context&) -> Result<json::Value> {
            if (poll) return status;
            return json::Value::object({{"job", "probe-" + std::to_string(++starts)}});
        };
        f.registry.add(std::move(command));
    }
    f.render->open();
    bool cancel = false;
    SUBCASE("cancel a mix after writing a partial file") {
        cancel = true;
        f.render->run();
    }
    SUBCASE("finish a queued render") { f.render->runQueue(); }
    REQUIRE(f.render->job() == "probe-1");
    f.render->run();
    CHECK(f.render->refusal() == "A render is already running: wait for it to finish.");
    f.render->runQueue();
    CHECK(f.render->job() == "probe-1");
    CHECK(starts == 1);
    CHECK(f.uiRoot().find("render.diagnostic")->valueText() ==
          "A render is already running: wait for it to finish.");
    CHECK(f.uiRoot().find("render.status")->valueText().find("already") == std::string::npos);

    auto* preset = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.preset"));
    REQUIRE(preset);
    preset->onChange("gone");
    REQUIRE(f.render->refusal() == "That preset is not found.");
    f.render->tick();
    CHECK(f.render->statusText().find("42%") != std::string::npos);
    CHECK(f.render->refusal() == "That preset is not found.");

    status = json::parse(R"({"status":"done","result":{"files":[{"path":"mix.wav","seconds":1}]}})")
                 .value();
    if (cancel) status["status"] = "cancelled";
    f.render->tick();
    CHECK(f.render->job().empty());
    CHECK(f.render->refusal() == "That preset is not found.");
    CHECK(f.render->statusText().starts_with("cancelled") == cancel);
    CHECK(f.render->resultFiles() == std::vector<std::string>{"mix.wav"});
}

TEST_CASE("render preview has one deadline only while an open dialog is dirty") {
    Fixture f;
    if (!f.ok) return;
    CHECK_FALSE(f.render->nextDeadline());
    f.render->open();
    CHECK_FALSE(f.render->nextDeadline());
    f.render->setField("render.pattern", "next-{counter:02}");
    REQUIRE(f.render->nextDeadline());
    const auto deadline = *f.render->nextDeadline();
    f.render->setDebounceMs(0);
    CHECK(*f.render->nextDeadline() == deadline - std::chrono::milliseconds(40));
    f.render->tick();
    CHECK_FALSE(f.render->nextDeadline());
    f.render->setField("render.pattern", "later-{counter:02}");
    REQUIRE(f.render->nextDeadline());
    f.render->close();
    CHECK_FALSE(f.render->nextDeadline());
}

TEST_CASE("render dialog settings: written once when changed; presets; File → Mix as a job") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    f.render->open();
    f.render->setField("render.end", "1.3");  // beat 2
    f.render->setField("render.pattern", "once-{counter:02}");
    const std::size_t before = f.historyCount();
    f.render->run();
    f.finishRender();
    f.dispatcher->flushJobEvents();
    CHECK(f.historyCount() == before + 1);  // "Render settings"
    f.render->run();                        // nothing changed: nothing written
    f.finishRender();
    f.dispatcher->flushJobEvents();
    CHECK(f.historyCount() == before + 1);
    // A preset loads into the dialog only; Render writes it.
    REQUIRE(f.render->loadPreset("WAV 24-bit"));
    json::Value shown = f.render->settings();
    CHECK(shown["outputs"].asArray()[0]["bit_depth"].asInt() == 24);
    CHECK(f.app->head().project->render.find("outputs") == nullptr);
    // Save as default: render.settings then shows it for what the project leaves out.
    REQUIRE(f.render->saveAsDefault());
    auto settings = requireValue(f.run("render.settings", json::Value::object()));
    CHECK(settings["default"]["outputs"].asArray()[0]["bit_depth"].asInt() == 24);
    f.render->close();
    // File → Mix runs as a job and reports the file it wrote.
    std::string reported;
    f.notices.onSay = [&](const std::string& message) { reported = message; };
    f.render->mixJob();
    REQUIRE_FALSE(f.render->job().empty());
    CHECK(f.render->nextDeadline());  // polled while closed
    f.finishRender();
    f.dispatcher->flushJobEvents();
    CHECK(reported.find("Mixed") == 0);
    CHECK(reported.find("once-01.wav") != std::string::npos);
}

TEST_CASE("the render dialog asks plug-ins for their quality for files, and says that it does") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    f.render->open();
    const auto quality = [&] {
        f.frame();
        auto* box = dynamic_cast<ui::Checkbox*>(f.uiRoot().find("render.quality"));
        REQUIRE(box);
        return box;
    };
    const auto summary = [&] { return f.uiRoot().find("render.processing.summary")->valueText(); };
    CHECK_FALSE(quality()->checked());
    CHECK(summary() == "off");
    const auto toggle = [&](bool on) {
        const auto set = quality()->onToggle;  // the page it is on is made again
        set(on);
    };
    toggle(true);
    CHECK(quality()->checked());
    CHECK(summary() == "plug-ins at file quality");
    CHECK(f.render->settings().find("plugin_quality")->asString() == "export");
    dynamic_cast<ui::ScrollView&>(*f.uiRoot().find("render.scroll")).scrollToEnd();
    f.snapshot("render-plugin-quality.png");
    f.render->setField("render.end", "1.3");
    f.render->run();
    f.finishRender();
    CHECK(f.app->head().project->render.find("plugin_quality")->asString() == "export");
    toggle(false);
    CHECK(summary() == "off");
    CHECK(f.render->settings().find("plugin_quality")->asString() == "as_played");
}

TEST_CASE("the render dialog: another kind of loudness keeps a typed target that suits it") {
    Fixture f;
    if (!f.ok) return;
    f.addTrack("Bass");
    f.render->open();
    f.frame();
    auto choose = [&](const char* kind) {
        auto* box = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.normalize"));
        REQUIRE(box);
        box->choose(kind);
        f.frame();
        return f.render->settings().find("normalize")->find("target")->asDouble();
    };
    CHECK(choose("true_peak") == doctest::Approx(-1));  // the usual one for a peak
    f.render->setField("render.target", "-16");         // typed: the page is not built again
    CHECK(choose("lufs_i") == doctest::Approx(-16));
    CHECK(choose("peak") == doctest::Approx(-1));  // no target for a peak
}

TEST_CASE("file URLs: POSIX, drive and UNC paths, with reserved characters encoded") {
    CHECK(gui::fileUrl("/home/me/Mixes #2/a b?%") == "file:///home/me/Mixes%20%232/a%20b%3F%25");
    CHECK(gui::fileUrl("C:/Users/Me/Renders") == "file:///C:/Users/Me/Renders");
    CHECK(gui::fileUrl("//server/share/Mixes") == "file://server/share/Mixes");
    CHECK(gui::fileUrl("/r\xC3\xA9sum\xC3\xA9") == "file:///r%C3%A9sum%C3%A9");
}

TEST_CASE(
    "render matrix: either axis can exceed the window and the keyboard reaches every output") {
    Fixture f;
    if (!f.ok) return;
    for (int i = 1; i <= 24; ++i) {
        const auto name = "Part " + std::to_string(i);
        f.addTrack(name.c_str());
        REQUIRE(
            f.run("region.add", f.args({{"start", i * 2.}, {"end", i * 2. + 1.}, {"name", name}})));
    }
    f.render->open();
    f.render->setSource(gui::RenderDialog::Source::Regions);
    f.render->openMatrix();
    f.frame();
    auto& root = f.uiRoot();
    auto* grid = root.find("render.matrix.grid");
    REQUIRE(grid);
    CHECK(root.focused() == grid);
    REQUIRE(root.find("render.matrix.project.tr_1"));
    CHECK_FALSE(root.find("render.matrix.rg_24.tr_24"));
    root.key(SDLK_SPACE, 0);
    root.key(SDLK_END, 0);
    root.key(SDLK_LEFT, 0);
    for (int i = 0; i < 3; ++i) root.key(SDLK_PAGEDOWN, 0);
    root.key(SDLK_RETURN, 0);
    f.frame();
    auto* last = root.find("render.matrix.rg_24.tr_24");
    REQUIRE(last);
    CHECK(last->bounds().right() <= grid->bounds().right());
    CHECK(last->bounds().bottom() <= grid->bounds().bottom());
    CHECK(last->valueText() == "on");
    CHECK_FALSE(root.find("render.matrix.project.tr_1"));
    f.snapshot("render-matrix-large.png");
    auto args = f.render->renderArguments();
    REQUIRE(args.find("matrix"));
    CHECK(args["matrix"]["project"].asArray().at(0) == "tr_1");
    CHECK(args["matrix"]["rg_24"].asArray().at(0) == "tr_24");
    root.key(SDLK_HOME, 0);
    for (int i = 0; i < 3; ++i) root.key(SDLK_PAGEUP, 0);
    f.frame();
    REQUIRE(root.find("render.matrix.project.tr_1"));
    CHECK(root.find("render.matrix.project.tr_1")->valueText() == "on");
    REQUIRE(f.click("render.matrix.project.tr_1"));
    CHECK_FALSE(f.render->renderArguments()["matrix"].find("project"));
    root.key(SDLK_ESCAPE, 0);
    f.frame();
    CHECK_FALSE(root.find("render.matrix.grid"));
    CHECK(f.render->isOpen());
}

TEST_CASE("render sheets: remove a single queued render and leave its neighbour intact") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    f.render->open();
    REQUIRE(f.click("render.preset.save"));
    f.type("My mix");
    f.snapshot("render-save-preset.png");
    REQUIRE(f.click("render.preset.cancel"));
    REQUIRE(f.click("render.queue"));
    CHECK_FALSE(f.uiRoot().find("render.queue.run")->enabled);
    f.snapshot("render-queue-empty.png");
    REQUIRE(f.click("render.queue.close"));
    f.render->setField("render.end", "2");
    f.render->setField("render.pattern", "first");
    REQUIRE(f.click("render.queue.add"));
    f.render->setField("render.pattern", "second");
    REQUIRE(f.click("render.queue.add"));
    REQUIRE(f.app->renders().queue().size() == 2);
    auto first = f.app->renders().queue()[0].id;
    auto second = f.app->renders().queue()[1].id;
    REQUIRE(f.click("render.queue"));
    REQUIRE(f.click("render.queue." + first + ".remove"));
    REQUIRE(f.app->renders().queue().size() == 1);
    CHECK(f.app->renders().queue()[0].id == second);
    CHECK(f.uiRoot().find("render.queue.list")->valueText().find("second.wav") !=
          std::string::npos);
    REQUIRE(f.click("render.queue.clear"));
    CHECK(f.app->renders().queue().empty());
    CHECK_FALSE(f.uiRoot().find("render.queue.panel"));
}

TEST_CASE("render sheets: file conflicts focus Cancel and Enter leaves the file alone") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    f.render->open();
    f.render->setField("render.end", "2");
    f.render->setField("render.pattern", "already-here");
    f.render->run();
    f.finishRender();
    auto* choice = dynamic_cast<ui::Dropdown*>(f.uiRoot().find("render.if_exists"));
    REQUIRE(choice);
    choice->choose("ask");
    f.render->run();
    f.frame();
    auto& root = f.uiRoot();
    REQUIRE(root.find("render.exists.cancel"));
    CHECK(root.focused() == root.find("render.exists.cancel"));
    f.snapshot("render-exists.png");
    root.key(SDLK_RETURN, 0);
    CHECK_FALSE(root.find("render.exists.cancel"));
    CHECK(f.render->job().empty());
}

TEST_CASE("render dialog: regions checklist, the matrix grid and the chain rate reach the render") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    REQUIRE(f.run("region.add", f.args({{"start", 0.0}, {"end", 2.0}, {"name", "One"}})));
    REQUIRE(f.run("region.add", f.args({{"start", 2.0}, {"end", 4.0}, {"name", "Two"}})));
    f.render->open();
    f.render->setSource(gui::RenderDialog::Source::Regions);
    f.frame();
    // The checked regions are rendered (a one-off selector).
    CHECK_FALSE(f.render->renderArguments().find("regions"));  // all of them
    REQUIRE(f.click("render.regions.list.none"));
    REQUIRE(f.click("render.regions.list.item.0"));
    json::Value args = f.render->renderArguments();
    REQUIRE(args.find("regions"));
    CHECK(args["regions"].size() == 1);
    CHECK(f.app->head().project->render.find("regions") == nullptr);
    // A cell of the matrix grid becomes a matrix member of the settings.
    f.render->openMatrix();
    f.frame();
    REQUIRE(f.click("render.matrix.rg_1.tr_1"));
    f.snapshot("render-matrix.png");
    args = f.render->renderArguments();
    REQUIRE(args.find("matrix"));
    CHECK(args["matrix"]["rg_1"].asArray()[0] == "tr_1");
    f.click("render.matrix.close");
    f.render->setSource(gui::RenderDialog::Source::Master);
    // A new sample rate gives a file at that rate (outputs follow the chain).
    f.render->setField("render.end", "1.3");  // beat 2
    f.render->setField("render.sample_rate", "44100");
    f.render->setField("render.pattern", "rate-{counter:02}");
    f.render->run();
    f.finishRender();
    REQUIRE(f.render->resultFiles().size() == 1);
    auto audio = requireValue(audio::readAudio(f.render->resultFiles()[0]));
    CHECK(audio.sampleRate == 44100);
}

TEST_CASE("render dialog: with several masters the mix lists them, a file each") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    f.render->open();
    f.frame();
    CHECK(f.root->find("render.masters") == nullptr);  // one master: nothing to choose
    f.render->close();
    REQUIRE(f.run("track.add", f.args({{"name", "Cue"}, {"type", "master"}})));
    f.render->open();
    f.render->setSource(gui::RenderDialog::Source::Master);
    f.frame();
    REQUIRE(f.root->find("render.masters") != nullptr);
    CHECK_FALSE(f.render->renderArguments().find("masters"));  // the main master
    REQUIRE(f.click("render.masters.all"));
    const json::Value args = f.render->renderArguments();
    REQUIRE(args.find("masters"));
    CHECK(args.find("masters")->size() == 2);
    f.render->setField("render.end", "1.2");  // beat 1
    f.render->refreshPreview();
    CHECK(f.render->preview().find("Cue") != std::string::npos);  // its own file
}

TEST_CASE("render dialog: Time selection renders the ruler's loop range, looping on or off") {
    Fixture f;
    if (!f.ok) return;
    gui::test::linkGeneratedMedia(f.app->mediaDir());
    REQUIRE(gui::generateSession(*f.dispatcher, f.app->mediaDir(), 1));
    const auto range = [&]() -> ui::Dropdown& {
        auto* d = dynamic_cast<ui::Dropdown*>(f.root->find("render.range"));
        REQUIRE(d);
        return *d;
    };
    f.render->open();
    f.frame();
    CHECK(range().choices().size() == 3);       // no separate Loop choice
    CHECK_FALSE(range().choices()[1].enabled);  // no time selection yet
    f.render->close();
    REQUIRE(f.run("transport.loop",
                  f.args({{"start_seconds", 1.0}, {"end_seconds", 3.0}, {"enabled", false}})));
    f.render->open();
    f.frame();
    CHECK(range().choices()[1].enabled);
    range().choose("loop");
    f.frame();
    CHECK(range().label() == "Time selection");
    CHECK(f.render->renderArguments()["bounds"].asString() == "loop");
    json::Value args = f.render->renderArguments();
    args["operation"] = "mix";
    auto dry = requireValue(f.run("render.dry-run", std::move(args)));
    CHECK(dry["files"].asArray()[0].find("seconds")->asDouble() == doctest::Approx(2.0));
}

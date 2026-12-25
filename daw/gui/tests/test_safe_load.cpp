// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Safe-load: what File > Open asks before a suspect plug-in loads.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "arrange/launch_capture.h"
#include "shell/file_actions.h"
#include "shell/safe_load.h"
#include "supple/diagnostics/reports.h"
#include "supple/engine/app.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"

using namespace supple;
using gui::test::App;
using gui::test::NoticeShell;

namespace {
// File > Open with safe-load, the engine's answers replaced: a listing naming one suspect
// plug-in (the real `project.plugins` supplies the file's hash), a recorder for the choices.
struct SafeLoadRig {
    App a;
    std::filesystem::path file;
    gui::SafeLoad load;
    std::unique_ptr<gui::FileActions> files;
    std::vector<std::pair<std::string, std::string>> overrides;
    std::vector<std::string> settled, statuses;
    std::vector<gui::RememberedLoad> rules;
    std::string build = "same", buildId = "0123abcd";
    bool stock = false, bridgeable = true, listed = true;
    bool second = false;  // a second suspect plug-in in the same listing
    int checks = 0;
    json::Value lastArgs;                      // what the last check asked about
    std::function<void()> afterCheck;          // runs once the check has read the file
    std::string failFor;                       // a plug-in id whose override the engine refuses
    std::map<std::string, std::string> modes;  // the mode each plug-in was last set to
    std::string canaryId =
        "com.acme.canary";  // the suspect plug-in's id (a real one in the tests of the real engine)
    std::vector<std::function<void()>> posted;  // the app's later passes (FileActions' post)
    // project.plugins answers as the engine does: an override's mode (it
    // holds until the app quits), and no suspect once its reports are
    // settled. A test of the next run clears `modes` and `settled`.

    explicit SafeLoadRig(int width = 1000, int height = 640,
                         const std::filesystem::path& scratch = {})
        : a(width, height, gui::Platform::Driver::Offscreen, scratch),
          load(*a.root, *a.commands, a.dir / "diagnostics") {
        REQUIRE(a.ok);
        file = a.dir / "song" / "song.json";
        REQUIRE(
            a.dispatcher->execute({"project.set", json::parse(R"({"name":"Saved"})").value(), {}}));
        REQUIRE(a.app->save(file));
        REQUIRE(a.dispatcher->execute(
            {"project.set", json::parse(R"({"name":"Open now"})").value(), {}}));
        load.plugins = [this](const json::Value& args) -> Result<json::Value> {
            ++checks;
            lastArgs = args;
            auto real = a.dispatcher->execute({"project.plugins", args, {}});
            if (!real) return real;
            if (afterCheck) afterCheck();
            json::Value out = *real;
            auto plugins = json::Value::array();
            if (listed) {
                auto p =
                    json::Value::object({{"format", "clap"}, {"id", canaryId}, {"name", "Canary"}});
                // As the engine answers: the mode an override set, and no
                // suspect once its reports are settled (a "normally" answer).
                p["mode"] = mode(canaryId);
                p["stock"] = stock;
                p["bridgeable"] = bridgeable;
                auto resolved = json::Value::object(
                    {{"name", "Canary Verb"}, {"vendor", "Acme"}, {"version", "1.2.0"}});
                p["resolved"] = std::move(resolved);
                auto suspect =
                    json::Value::object({{"build", build}, {"attribution", "fault_in_image"}});
                auto incidents = json::Value::array();
                incidents.push_back(json::Value("aa11"));
                suspect["incidents"] = std::move(incidents);
                if (!isSettled("aa11")) p["suspect"] = std::move(suspect);
                plugins.push_back(std::move(p));
                if (second) {
                    auto q = json::Value::object({{"format", "clap"},
                                                  {"id", "com.acme.second"},
                                                  {"name", "Second"},
                                                  {"mode", mode("com.acme.second")},
                                                  {"stock", false},
                                                  {"bridgeable", true}});
                    auto resolved2 =
                        json::Value::object({{"name", "Second Verb"}, {"version", "2.0"}});
                    q["resolved"] = std::move(resolved2);
                    auto suspect2 =
                        json::Value::object({{"build", "same"}, {"attribution", "fault_in_image"}});
                    auto incidents2 = json::Value::array();
                    incidents2.push_back(json::Value("bb22"));
                    suspect2["incidents"] = std::move(incidents2);
                    if (!isSettled("bb22")) q["suspect"] = std::move(suspect2);
                    plugins.push_back(std::move(q));
                }
            }
            out["plugins"] = std::move(plugins);
            return out;
        };
        load.reported = [this] {
            diagnostics::Suspect s;
            s.format = "clap";
            s.pluginId = canaryId;
            s.buildId = buildId;
            s.incidents = {"aa11"};
            std::vector<diagnostics::Suspect> all{s};
            if (second) {
                diagnostics::Suspect t = s;
                t.pluginId = "com.acme.second";
                t.buildId = "second-build";
                t.incidents = {"bb22"};
                all.push_back(t);
            }
            return all;
        };
        load.override_ = [this](const std::string& id, const std::string& mode) -> Result<bool> {
            if (!failFor.empty() && id == failFor && mode != "normal")
                return Error("plugin.override", "the engine refused it");
            overrides.emplace_back(id, mode);
            // As the engine answers: whether the plug-in's mode changed.
            auto [at, fresh] = modes.emplace(id, "normal");
            const bool changed = at->second != mode;
            at->second = mode;
            return changed;
        };
        load.settle = [this](const std::string& incident) -> Status {
            settled.push_back(incident);
            return {};
        };
        load.remembered = [this] { return rules; };
        load.setRemembered = [this](std::vector<gui::RememberedLoad> next) -> Status {
            rules = std::move(next);
            return {};
        };
        load.onStatus = [this](const std::string& text) { statuses.push_back(text); };
        load.now = [] { return std::int64_t{1763400000000}; };
        a.post = [this](auto work) { posted.push_back(std::move(work)); };
        files = std::make_unique<gui::FileActions>(*a.root, *a.actions, a.dialogs, a.post);
        files->setSafeLoad(&load);
    }
    std::string mode(const std::string& id) const {
        auto at = modes.find(id);
        return at == modes.end() ? std::string("normal") : at->second;
    }
    bool isSettled(const std::string& incident) const {
        return std::find(settled.begin(), settled.end(), incident) != settled.end();
    }
    // The app's next passes: what FileActions posted runs, as the loop runs it.
    void pump() {
        while (!posted.empty()) {
            auto task = std::move(posted.front());
            posted.erase(posted.begin());
            task();
        }
        a.root->frame(false);
    }
    // Choose a row of the question and go on with it (a click chooses; Continue acts).
    void pick(const char* row) {
        REQUIRE(a.root->click(row));
        REQUIRE(a.root->click("safeload.continue"));
    }
    // Starts File > Open of the saved file and gets past the unsaved changes' question.
    void ask() {
        files->openPath(file);
        a.root->frame(false);
        if (!a.root->find("safeload") && a.root->find("file.confirm.discard")) {
            REQUIRE(a.root->click("file.confirm.discard"));
            a.root->frame(false);
        }
    }
    void open() {
        files->openPath(file);
        a.root->frame(false);
        // The unsaved changes ask first.
        if (a.root->find("file.confirm.discard")) {
            REQUIRE(a.root->click("file.confirm.discard"));
            a.root->frame(false);
        }
    }
    std::string name() const { return a.app->head().project->name; }
};
}  // namespace

TEST_CASE("safe-load: a suspect plug-in is asked about before File > Open loads, three ways") {
    SafeLoadRig r;
    r.files->openPath(r.file);
    r.a.root->frame(false);
    // The project had unsaved changes only if the open asked; the dialog comes first either way.
    if (!r.a.root->find("safeload") && r.a.root->find("file.confirm.discard")) {
        REQUIRE(r.a.root->click("file.confirm.discard"));
        r.a.root->frame(false);
    }
    REQUIRE(r.a.root->find("safeload"));
    CHECK(r.a.root->find("safeload.title")->valueText().find("Canary Verb") != std::string::npos);
    REQUIRE(r.a.root->find("safeload.bridge"));
    REQUIRE(r.a.root->find("safeload.disable"));
    REQUIRE(r.a.root->find("safeload.normal"));
    REQUIRE(r.a.root->find("safeload.remember"));
    const auto* remember = dynamic_cast<ui::Checkbox*>(r.a.root->find("safeload.remember"));
    REQUIRE(remember);
    CHECK(remember->text().find("Canary Verb 1.2.0") != std::string::npos);
    CHECK(r.a.root->focused() == r.a.root->find("safeload.bridge"));  // the default is first
    CHECK(r.name() == "Open now");  // nothing loaded while it asks
    r.a.snapshot("safe-load-dialog.png");
    // The popup is as tall as what it holds, a two-line title included.
    CHECK(r.a.root->find("safeload")->bounds().bottom() >=
          r.a.root->find("safeload.cancel")->bounds().bottom());

    // A radio list: the recommended one chosen at open, one boxed Continue, the box on its line.
    CHECK(r.a.root->find("safeload.bridge")->valueText().rfind("(x) ", 0) == 0);
    CHECK(r.a.root->find("safeload.disable")->valueText().rfind("( ) ", 0) == 0);
    CHECK(r.a.root->find("safeload.normal")->valueText().rfind("( ) ", 0) == 0);
    CHECK(r.a.root->find("safeload.disable")->valueText().find("Disable it this time") !=
          std::string::npos);
    CHECK(r.a.root->find("safeload.continue"));
    CHECK(std::abs(r.a.root->find("safeload.remember")->bounds().y -
                   r.a.root->find("safeload.continue")->bounds().y) < 6.0f);
    CHECK(r.a.root->find("safeload.caveat")->bounds().y >
          r.a.root->find("safeload.normal")->bounds().y);  // under the options
    const auto sheet = r.a.root->find("safeload")->bounds();
    CHECK(sheet.w == doctest::Approx(578.0));
    CHECK(r.a.root->find("safeload.continue")->bounds().right() < sheet.right());
    CHECK(r.a.root->find("safeload.remember")->bounds().right() <=
          r.a.root->find("safeload.cancel")->bounds().x);
    // Up at the top stays.
    r.a.root->key(SDLK_UP, 0);
    CHECK(r.a.root->focused() == r.a.root->find("safeload.bridge"));
    CHECK(r.a.root->find("safeload.bridge")->valueText().rfind("(x) ", 0) == 0);

    SUBCASE("a click only chooses; Continue acts") {
        REQUIRE(r.a.root->click("safeload.normal"));
        CHECK(r.a.root->find("safeload.normal")->valueText().rfind("(x) ", 0) == 0);
        CHECK(r.a.root->find("safeload.bridge")->valueText().rfind("( ) ", 0) == 0);
        CHECK(r.overrides.empty());
        CHECK(r.settled.empty());
        CHECK(r.a.root->find("safeload"));  // still asking
        REQUIRE(r.a.root->click("safeload.continue"));
        r.a.root->frame(false);
        CHECK(r.overrides.empty());
        CHECK(r.settled.size() == 1);  // Normal, as chosen
    }
    SUBCASE("Enter takes the default: a separate process, once") {
        r.a.root->key(SDLK_RETURN, 0);
        r.a.root->frame(false);
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0] == std::pair<std::string, std::string>{"com.acme.canary", "bridge"});
        CHECK(r.settled.empty());
        CHECK(r.rules.empty());      // not remembered
        CHECK(r.name() == "Saved");  // and the file opened
    }
    SUBCASE("Down then Enter disables") {
        r.a.root->key(SDLK_DOWN, 0);
        CHECK(r.a.root->focused() == r.a.root->find("safeload.disable"));
        CHECK(r.a.root->find("safeload.disable")->valueText().rfind("(x) ", 0) == 0);
        r.a.root->key(SDLK_RETURN, 0);
        r.a.root->frame(false);
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0].second == "disable");
        CHECK(r.name() == "Saved");
    }
    SUBCASE("Normal settles the reports and overrides nothing") {
        r.pick("safeload.normal");
        r.a.root->frame(false);
        CHECK(r.overrides.empty());
        REQUIRE(r.settled.size() == 1);
        CHECK(r.settled[0] == "aa11");
        CHECK(r.name() == "Saved");
    }
    SUBCASE("Cancel cancels the open") {
        REQUIRE(r.a.root->click("safeload.cancel"));
        r.a.root->frame(false);
        CHECK_FALSE(r.a.root->find("safeload"));
        CHECK(r.overrides.empty());
        CHECK(r.settled.empty());
        CHECK(r.name() == "Open now");
        CHECK_FALSE(r.load.asking());
    }
    SUBCASE("Escape is Cancel") {
        r.a.key("Escape");
        CHECK_FALSE(r.a.root->find("safeload"));
        CHECK(r.name() == "Open now");
        CHECK(r.overrides.empty());
    }
}

TEST_CASE("safe-load: nothing reaches the engine until the open happens") {
    SafeLoadRig r;
    r.second = true;
    const gui::RememberedLoad canary{"clap", "com.acme.canary", "0123abcd", "bridge", "Canary Verb",
                                     "Acme", "1.2.0",           1};
    SUBCASE("a remembered choice waits for the answers: Cancel leaves the engine as it was") {
        r.rules = {canary};
        r.ask();
        REQUIRE(r.a.root->find("safeload"));
        CHECK(r.a.root->find("safeload.title")->valueText().find("Second Verb") == 0);
        CHECK(r.overrides.empty());  // nothing applied while the question is open
        REQUIRE(r.a.root->click("safeload.cancel"));
        r.a.root->frame(false);
        CHECK(r.overrides.empty());
        CHECK(r.settled.empty());
        CHECK(r.statuses.empty());  // no "as you chose before" for an open that did not happen
        CHECK(r.name() == "Open now");
        CHECK(r.rules.size() == 1);
    }
    SUBCASE("answered, the remembered choice and the answer act together, then the project opens") {
        r.rules = {canary};
        r.ask();
        r.pick("safeload.disable");
        r.a.root->frame(false);
        REQUIRE(r.overrides.size() == 2);
        CHECK(r.overrides[0] == std::pair<std::string, std::string>{"com.acme.canary", "bridge"});
        CHECK(r.overrides[1] == std::pair<std::string, std::string>{"com.acme.second", "disable"});
        CHECK(r.name() == "Saved");
        bool said = false;
        for (const auto& s : r.statuses)
            said |= s.find("Canary Verb") != std::string::npos &&
                    s.find("as you chose before") != std::string::npos;
        CHECK(said);
    }
    SUBCASE("an override that fails sets the others back and settles and saves nothing") {
        r.failFor = "com.acme.second";
        r.ask();
        REQUIRE(r.a.root->find("safeload"));  // the first suspect: Canary
        r.pick("safeload.disable");
        r.a.root->frame(false);
        REQUIRE(r.a.root->find("safeload"));  // the second
        REQUIRE(r.a.root->click("safeload.remember"));
        r.pick("safeload.bridge");
        r.a.root->frame(false);
        // Canary was disabled, then set back to normal when the second could not be made.
        REQUIRE(r.overrides.size() == 2);
        CHECK(r.overrides[0] == std::pair<std::string, std::string>{"com.acme.canary", "disable"});
        CHECK(r.overrides[1] == std::pair<std::string, std::string>{"com.acme.canary", "normal"});
        CHECK(r.settled.empty());
        CHECK(r.rules.empty());
        CHECK(r.name() == "Open now");  // no open
        REQUIRE_FALSE(r.statuses.empty());
        CHECK(r.statuses.back().find("Second Verb") != std::string::npos);
    }
    SUBCASE("a failing override after a Normal answer leaves that plug-in's reports unsettled") {
        r.failFor = "com.acme.second";
        r.ask();
        r.pick("safeload.normal");
        r.a.root->frame(false);
        r.pick("safeload.disable");
        r.a.root->frame(false);
        CHECK(r.settled.empty());
        CHECK(r.name() == "Open now");
    }
    SUBCASE("an open that fails sets the overrides back and keeps no choice (F4: the hash)") {
        r.second = false;
        // The file changes after the check read it: the open must be refused, not load the
        // other bytes. (Dropping `expect_hash` from File > Open makes it load them.)
        r.afterCheck = [&] {
            std::ofstream out(r.file, std::ios::binary | std::ios::app);
            out << "\n";
        };
        r.ask();
        REQUIRE(r.a.root->find("safeload"));
        REQUIRE(r.a.root->click("safeload.remember"));
        r.pick("safeload.disable");
        r.a.root->frame(false);
        CHECK(r.name() == "Open now");  // the open was refused; the project is unchanged
        REQUIRE(r.overrides.size() == 2);
        CHECK(r.overrides[0].second == "disable");
        CHECK(r.overrides[1].second == "normal");  // set back: the load did not happen
        CHECK(r.rules.empty());                    // nothing is remembered for it
    }
    SUBCASE("the file the check read is the file opened: unchanged, the open succeeds") {
        r.second = false;
        r.ask();
        r.pick("safeload.disable");
        r.a.root->frame(false);
        CHECK(r.name() == "Saved");
        CHECK(r.overrides.size() == 1);
    }
}

TEST_CASE("safe-load: the app reads plugin.override's changed from the real dispatcher") {
    // Undo's restore rests on the field `changed` of the engine's answer; a rename on either
    // side would make every override read as a change (the safe default) without a sound. The
    // default override, wired to the real command, must say false for a mode already held.
    App a(1000, 640, gui::Platform::Driver::Offscreen);
    REQUIRE(a.ok);
    gui::SafeLoad load(*a.root, *a.commands, a.dir / "diagnostics");
    auto listed = requireValue(a.dispatcher->execute({"plugin.list", json::Value::object(), {}}));
    std::string id;
    for (const json::Value& p : listed["plugins"].asArray())
        if (const json::Value* found = p.find("id"); found && found->isString()) {
            id = found->asString();
            break;
        }
    if (id.empty()) return;  // a partial build has no stock plug-ins: nothing to override
    const auto say = [&](const char* mode) { return requireValue(load.override_(id, mode)); };
    CHECK_FALSE(say("normal"));  // it is loaded normally already
    CHECK(say("disable"));
    CHECK_FALSE(say("disable"));  // held already: the second says so
    CHECK(say("normal"));
    CHECK_FALSE(say("normal"));
}

TEST_CASE("safe-load: a refused second open leaves the override in the real engine") {
    // Through the real dispatcher: a remembered choice is applied by the first open, the second
    // open is refused, and `plugin.overrides` still lists the plug-in. A reader of
    // plugin.override that stopped finding `changed` would read the second open's override as a
    // change and set the plug-in back to normal.
    SafeLoadRig r;
    auto listed = requireValue(r.a.dispatcher->execute({"plugin.list", json::Value::object(), {}}));
    std::string id;
    for (const json::Value& p : listed["plugins"].asArray())
        if (const json::Value* found = p.find("id"); found && found->isString()) {
            id = found->asString();
            break;
        }
    if (id.empty()) return;  // a partial build has no stock plug-ins to override
    gui::SafeLoad real(*r.a.root, *r.a.commands, r.a.dir / "diagnostics");
    r.load.override_ = real.override_;  // the default: the real plugin.override
    r.canaryId = id;
    r.stock = true;
    r.bridgeable = false;
    r.rules = {
        gui::RememberedLoad{"clap", id, "0123abcd", "disable", "Canary Verb", "Acme", "1.2.0", 1}};
    const auto held = [&] {
        auto all =
            requireValue(r.a.dispatcher->execute({"plugin.overrides", json::Value::object(), {}}));
        std::vector<std::string> plugins;
        for (const json::Value& o : all["overrides"].asArray())
            if (const json::Value* who = o.find("plugin"); who && who->isString())
                plugins.push_back(who->asString());
        return plugins;
    };
    r.open();  // the first open applies the remembered disable and opens
    REQUIRE(r.name() == "Saved");
    REQUIRE(held().size() == 1);
    r.afterCheck = [&] {  // the file changes after the check: the second open is refused
        std::ofstream out(r.file, std::ios::binary | std::ios::app);
        out << "\n";
    };
    REQUIRE(r.a.dispatcher->execute(
        {"project.set", json::parse(R"({"name":"Open now"})").value(), {}}));
    r.open();
    CHECK(r.name() == "Open now");  // refused
    CHECK(held().size() == 1);      // and the plug-in is still disabled
}

TEST_CASE("safe-load: an undo sets back only what this open changed") {
    // A plug-in override holds until the app quits. An open whose answer
    // finds the plug-in already set that way (an agent's plugin.override
    // while the question was open) changes nothing, so a refusal of that
    // open must not put the plug-in back on the normal load: that restarts
    // it in process under the project that is still open and loses its
    // unsaved state.
    SafeLoadRig r;
    const auto noNormal = [&] {
        for (const auto& o : r.overrides) CHECK(o.second != "normal");
    };
    SUBCASE("a refused open leaves the agent's matching override") {
        r.afterCheck = [&] {  // the file changes after the check: the open is refused
            std::ofstream out(r.file, std::ios::binary | std::ios::app);
            out << "\n";
        };
        r.ask();
        REQUIRE(r.a.root->find("safeload"));
        REQUIRE(r.load.override_(r.canaryId, "bridge"));  // the agent, meanwhile
        r.pick("safeload.bridge");
        r.a.root->frame(false);
        CHECK(r.name() == "Open now");  // refused
        CHECK(r.posted.empty());        // by the file check, not waiting on a re-ask
        CHECK(r.mode(r.canaryId) == "bridge");
        noNormal();
    }
    SUBCASE("a refused open leaves a remembered plug-in an agent set meanwhile") {
        // The held path: Canary's remembered bridge is applied without a
        // question while Second is asked about; the agent sets Canary to
        // bridge before the answer, so this open changes nothing for it.
        r.second = true;
        r.rules = {
            {"clap", "com.acme.canary", "0123abcd", "bridge", "Canary Verb", "Acme", "1.2.0", 1}};
        r.afterCheck = [&] {
            std::ofstream out(r.file, std::ios::binary | std::ios::app);
            out << "\n";
        };
        r.ask();
        REQUIRE(r.a.root->find("safeload"));
        CHECK(r.a.root->find("safeload.title")->valueText().find("Second Verb") !=
              std::string::npos);
        REQUIRE(r.load.override_(r.canaryId, "bridge"));  // the agent, meanwhile
        r.pick("safeload.disable");                       // Second
        r.a.root->frame(false);
        CHECK(r.name() == "Open now");  // refused
        CHECK(r.posted.empty());
        CHECK(r.mode(r.canaryId) == "bridge");
        CHECK(r.mode("com.acme.second") == "normal");  // this open's own change, set back
        for (const auto& o : r.overrides)
            if (o.first == r.canaryId) CHECK(o.second != "normal");
    }
    SUBCASE("a later override that fails leaves it there too") {
        r.second = true;
        r.failFor = "com.acme.second";
        r.ask();
        REQUIRE(r.a.root->find("safeload"));
        REQUIRE(r.load.override_(r.canaryId, "bridge"));  // the agent, meanwhile
        r.pick("safeload.bridge");                        // Canary
        r.a.root->frame(false);
        REQUIRE(r.a.root->find("safeload"));
        r.pick("safeload.disable");  // Second: the engine refuses it, so no open
        r.a.root->frame(false);
        CHECK(r.name() == "Open now");
        CHECK(r.mode(r.canaryId) == "bridge");
        noNormal();
    }
}

TEST_CASE("safe-load: nothing suspect, nothing asked; a stock plug-in has two choices") {
    SafeLoadRig r;
    SUBCASE("no suspect") {
        r.listed = false;
        r.open();
        CHECK_FALSE(r.a.root->find("safeload"));
        CHECK(r.name() == "Saved");
        CHECK(r.checks == 1);
    }
    SUBCASE("stock") {
        r.stock = true;
        r.bridgeable = false;
        r.files->openPath(r.file);
        r.a.root->frame(false);
        if (!r.a.root->find("safeload") && r.a.root->find("file.confirm.discard")) {
            REQUIRE(r.a.root->click("file.confirm.discard"));
            r.a.root->frame(false);
        }
        REQUIRE(r.a.root->find("safeload"));
        CHECK_FALSE(r.a.root->find("safeload.bridge"));
        CHECK(r.a.root->find("safeload.sentence")->valueText().find("fault in") !=
              std::string::npos);
        CHECK(r.a.root->focused() == r.a.root->find("safeload.disable"));
        r.a.snapshot("safe-load-dialog-stock.png");
        r.pick("safeload.disable");
        r.a.root->frame(false);
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0].second == "disable");
    }
}

TEST_CASE(
    "safe-load: remembering is for an exact build, and a new crash undoes a remembered Normal") {
    SafeLoadRig r;
    auto ask = [&] {
        r.files->openPath(r.file);
        r.a.root->frame(false);
        if (!r.a.root->find("safeload") && r.a.root->find("file.confirm.discard")) {
            REQUIRE(r.a.root->click("file.confirm.discard"));
            r.a.root->frame(false);
        }
    };
    SUBCASE("a choice is kept and applied the next time without a question") {
        ask();
        REQUIRE(r.a.root->click("safeload.remember"));
        r.pick("safeload.disable");
        r.a.root->frame(false);
        REQUIRE(r.rules.size() == 1);
        CHECK(r.rules[0].mode == "disable");
        CHECK(r.rules[0].buildId == "0123abcd");
        CHECK(r.rules[0].name == "Canary Verb");
        CHECK(r.rules[0].version == "1.2.0");
        CHECK(r.rules[0].rememberedMs == 1763400000000);
        CHECK(r.name() == "Saved");
        r.overrides.clear();
        r.statuses.clear();
        r.modes.clear();  // the next run: no override in force, the reports as they were
        r.settled.clear();
        r.open();  // again: the project asks nothing
        CHECK_FALSE(r.a.root->find("safeload"));
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0].second == "disable");
        REQUIRE_FALSE(r.statuses.empty());
        CHECK(r.statuses.back().find("Canary Verb") != std::string::npos);
    }
    SUBCASE("a rebuilt plug-in is asked about again") {
        r.rules = {
            {"clap", "com.acme.canary", "OLDBUILD", "disable", "Canary Verb", "Acme", "1.1.0", 1}};
        ask();
        CHECK(r.a.root->find("safeload"));
        CHECK(r.overrides.empty());
    }
    SUBCASE("a remembered Normal is dropped when the build is a suspect again, and asks") {
        r.rules = {
            {"clap", "com.acme.canary", "0123abcd", "normal", "Canary Verb", "Acme", "1.2.0", 1}};
        ask();
        CHECK(r.a.root->find("safeload"));
        CHECK(r.rules.size() == 1);  // nothing changes until the question is answered
        SUBCASE("answered") {
            r.pick("safeload.disable");
            r.a.root->frame(false);
            CHECK(r.rules.empty());
        }
        SUBCASE("cancelled") {
            REQUIRE(r.a.root->click("safeload.cancel"));
            r.a.root->frame(false);
            CHECK(r.rules.size() == 1);
            CHECK(r.rules[0].mode == "normal");
        }
    }
    SUBCASE("a remembered separate process is not applied where none is possible") {
        r.bridgeable = false;
        r.rules = {
            {"clap", "com.acme.canary", "0123abcd", "bridge", "Canary Verb", "Acme", "1.2.0", 1}};
        ask();
        CHECK(r.a.root->find("safeload"));
        CHECK(r.overrides.empty());
    }
    SUBCASE("no build id: no checkbox, nothing kept") {
        r.buildId.clear();
        ask();
        REQUIRE(r.a.root->find("safeload"));
        CHECK_FALSE(r.a.root->find("safeload.remember"));
        r.pick("safeload.disable");
        r.a.root->frame(false);
        CHECK(r.rules.empty());
    }
    SUBCASE("a build the check could not confirm cannot be kept either") {
        r.build = "version";
        ask();
        REQUIRE(r.a.root->find("safeload"));
        CHECK_FALSE(r.a.root->find("safeload.remember"));
    }
}

TEST_CASE(
    "the safe-load question over the app, in both themes (for review: SUPPLE_TEST_SNAPSHOTS)") {
    struct Look {
        int width, height;
        bool light;
        const char* suffix;
    };
    for (const Look look : {Look{1600, 1000, false, "dark-1600x1000.png"},
                            Look{1280, 800, true, "light-1280x800.png"}}) {
        for (const bool stock : {false, true}) {
            SafeLoadRig r(look.width, look.height);
            if (look.light) r.a.root->setTheme(ui::Theme::light());
            r.stock = stock;
            r.bridgeable = !stock;
            NoticeShell s(r.a, true);
            r.files->openPath(r.file);
            r.a.root->frame(false);
            if (!r.a.root->find("safeload") && r.a.root->find("file.confirm.discard")) {
                REQUIRE(r.a.root->click("file.confirm.discard"));
                r.a.root->frame(false);
            }
            REQUIRE(r.a.root->find("safeload"));
            r.a.snapshot(
                (std::string(stock ? "safe-load-stock-" : "safe-load-") + look.suffix).c_str());
        }
    }
}

TEST_CASE(
    "safe-load: a project template is checked where it is saved, and cancelling loads nothing") {
    SafeLoadRig r;
    REQUIRE(r.a.dispatcher->execute(
        {"project.template.save", json::parse(R"({"name":"Band"})").value(), {}}));
    REQUIRE(
        r.a.dispatcher->execute({"project.set", json::parse(R"({"name":"Later"})").value(), {}}));
    r.files->templates.loadProject("Band");
    r.a.root->frame(false);
    REQUIRE(r.a.root->find("safeload"));
    REQUIRE(r.checks == 1);
    SUBCASE("cancel") {
        REQUIRE(r.a.root->click("safeload.cancel"));
        r.a.root->frame(false);
        CHECK(r.name() == "Later");
    }
    SUBCASE("a choice loads it") {
        r.pick("safeload.disable");
        r.a.root->frame(false);
        CHECK(r.name() == "Open now");  // the template holds the project as it was saved
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0].second == "disable");
    }
}

TEST_CASE(
    "safe-load: recovering the open project's autosave asks first, and loads the file the check "
    "read") {
    SafeLoadRig r;
    r.listed = false;  // opening the file as saved asks nothing
    r.a.app->setFixedClock(1'000'000);
    r.a.exec("project.set", R"({"name":"Saved"})");
    REQUIRE(r.a.app->save(r.file));
    r.a.exec("project.set", R"({"name":"After the save"})");
    r.a.app->setFixedClock(1'061'000);
    r.a.app->tick();
    r.a.app->finishAutosave();
    REQUIRE_FALSE(r.a.app->newerAutosave(r.file).empty());
    r.files->openPath(r.file);
    r.a.root->frame(false);
    REQUIRE(r.a.root->find("file.recover.autosave.open"));
    CHECK(r.a.app->head().project->name == "Saved");
    r.listed = true;  // the autosave names the suspect plug-in
    r.checks = 0;
    REQUIRE(r.a.root->click("file.recover.autosave.open"));
    r.a.root->frame(false);
    if (r.a.root->find("file.confirm.discard")) {
        REQUIRE(r.a.root->click("file.confirm.discard"));
        r.a.root->frame(false);
    }
    REQUIRE(r.a.root->find("safeload"));
    CHECK(r.checks == 1);
    REQUIRE(r.lastArgs.find("autosave"));
    CHECK(r.lastArgs.find("autosave")->asBool());
    CHECK(r.a.app->head().project->name == "Saved");  // nothing loaded while it asks

    SUBCASE("a choice recovers it") {
        r.pick("safeload.disable");
        r.a.root->frame(false);
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0].second == "disable");
        CHECK(r.a.app->head().project->name == "After the save");
        CHECK(r.a.root->find("file.recovered"));
    }
    SUBCASE("the autosave recovered is the one the question was asked about") {
        // An autosave newer than the offered one lands while the question is open (the project
        // changed and a minute passed): choosing recovers the file the check read, not that one.
        REQUIRE(r.lastArgs.find("autosave_file"));
        const std::string asked = r.lastArgs.find("autosave_file")->asString();
        CHECK(std::filesystem::path(asked).filename() == r.a.app->newerAutosave(r.file).filename());
        r.a.exec("project.set", R"({"name":"Even later"})");
        r.a.app->setFixedClock(1'125'000);
        r.a.app->tick();
        r.a.app->finishAutosave();
        r.pick("safeload.disable");
        r.pump();
        // The edit made while the question was open asks the discard decision
        // again, then the plug-in question again.
        CHECK(r.a.app->head().project->name == "Even later");
        REQUIRE(r.a.root->find("file.confirm.discard"));
        REQUIRE(r.a.root->click("file.confirm.discard"));
        r.a.root->frame(false);
        REQUIRE(r.a.root->find("safeload"));
        CHECK(r.lastArgs.find("autosave_file")->asString() == asked);
        r.pick("safeload.disable");
        r.a.root->frame(false);
        CHECK(r.a.app->head().project->name == "After the save");
    }
    SUBCASE("Cancel recovers nothing and leaves the file's project open") {
        REQUIRE(r.a.root->click("safeload.cancel"));
        r.a.root->frame(false);
        CHECK(r.a.app->head().project->name == "Saved");
        CHECK(r.overrides.empty());
        CHECK_FALSE(r.a.root->find("file.recovered"));
    }
}

TEST_CASE("safe-load: an edit made while the question is open asks the discard decision again") {
    // The question can stay open; an agent's edit then is not opened over
    // unasked. The new decision is asked on a later pass, after the load that
    // did not happen set its overrides back. A "separate process" or "not
    // loaded" answer is then asked again; a "normally" answer has settled the
    // reports and is not.
    SafeLoadRig r;
    const bool normal = [&] {
        bool n = false;
        SUBCASE("answered not loaded") {}
        SUBCASE("answered normally") { n = true; }
        return n;
    }();
    r.ask();
    REQUIRE(r.a.root->find("safeload"));
    REQUIRE(r.a.dispatcher->execute({"track.add", json::parse(R"({"name":"Late"})").value(), {}}));
    r.pick(normal ? "safeload.normal" : "safeload.disable");
    r.a.root->frame(false);
    CHECK(r.name() == "Open now");  // not opened
    // Set back before anything else happens: nothing loads with it.
    CHECK(r.mode(r.canaryId) == "normal");
    REQUIRE_FALSE(r.a.root->find("file.confirm"));  // asked on the next pass
    r.pump();
    REQUIRE(r.a.root->find("file.confirm"));
    CHECK(r.a.root->find("file.confirm.text")->valueText() == "The project has unsaved changes.");
    REQUIRE(r.a.root->click("file.confirm.discard"));
    r.a.root->frame(false);
    if (normal) {
        // Its reports are settled: nothing to ask, the project opens.
        CHECK_FALSE(r.a.root->find("safeload"));
        CHECK(r.name() == "Saved");
        CHECK(r.mode(r.canaryId) == "normal");
        return;
    }
    REQUIRE(r.a.root->find("safeload"));
    CHECK(r.checks == 2);
    r.pick("safeload.disable");
    CHECK(r.name() == "Saved");
    CHECK(r.mode(r.canaryId) == "disable");  // the person's choice holds
}

TEST_CASE(
    "safe-load: a re-ask with nothing to save asks the plug-in again, never loads overridden") {
    // A clean project and no kept take (an agent's capture that launched
    // nothing) while the question is open. The new decision needs no question,
    // so the load starts again at once; it must see the plug-in back on its
    // normal load and ask, not open with the first answer's override and then
    // have it set back under the project.
    SafeLoadRig r;
    gui::CaptureControl capture(*r.a.app, *r.a.dispatcher);
    r.files->unsaved.setCapture(&capture);
    REQUIRE(r.a.dispatcher->execute(
        {"engine.start", json::parse(R"({"backend":"dummy"})").value(), {}}));
    REQUIRE(r.a.app->save(r.a.dir / "now" / "now.json"));
    REQUIRE_FALSE(r.files->unsaved.dirty());
    r.ask();
    REQUIRE(r.a.root->find("safeload"));
    REQUIRE(r.a.dispatcher->execute({"launch.capture", json::parse(R"({"on":true})").value(), {}}));
    REQUIRE(capture.lit());
    r.pick("safeload.disable");
    r.a.root->frame(false);
    CHECK(r.name() == "Open now");
    r.pump();
    // Nothing to save: the plug-in is asked about again, from its normal load.
    CHECK_FALSE(capture.lit());
    REQUIRE(r.a.root->find("safeload"));
    CHECK(r.name() == "Open now");
    CHECK(r.mode(r.canaryId) == "normal");
    r.pick("safeload.disable");
    CHECK(r.name() == "Saved");
    CHECK(r.mode(r.canaryId) == "disable");
    REQUIRE_FALSE(r.overrides.empty());
    CHECK(r.overrides.back() == std::pair<std::string, std::string>{r.canaryId, "disable"});
    (void)r.a.dispatcher->execute({"engine.stop", json::Value::object(), {}});
}

TEST_CASE("safe-load: a capture an agent starts while the question is open is finalized first") {
    SafeLoadRig r;
    gui::CaptureControl capture(*r.a.app, *r.a.dispatcher);
    r.files->unsaved.setCapture(&capture);
    r.a.exec("track.add", R"({"type":"channel","name":"Drums"})");
    r.a.exec("scene.add", R"({"name":"Intro"})");
    r.a.exec("clip.add",
             R"({"track":"tr_1","scene":"sc_1","notation":"voice d; 1: C2:q D2:q C2:q D2:q"})");
    r.a.exec("engine.start", R"({"backend":"dummy"})");
    r.ask();  // past the unsaved changes' question
    REQUIRE(r.a.root->find("safeload"));
    // While the question is open, an agent captures.
    r.a.exec("launch.capture", R"({"on":true})");
    r.a.exec("launch.clip", R"({"clip":"cl_1"})");
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        r.a.app->tick();
        capture.service();
        const auto c = r.a.app->captures().current();
        if (c && !c->capture.launches.empty() && c->capture.frames > 48000) break;
        REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::minutes(2));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const std::uint64_t before = r.a.app->head().version;
    r.pick("safeload.bridge");
    r.pump();
    // Finalized (the take committed, one undo step), then asked again.
    CHECK(r.name() == "Open now");
    CHECK_FALSE(capture.lit());
    CHECK(r.a.app->head().version == before + 1);
    CHECK_FALSE(r.a.app->captures().uncommitted());
    REQUIRE(r.a.root->find("file.confirm"));
    REQUIRE(r.a.root->click("file.confirm.discard"));
    r.a.root->frame(false);
    REQUIRE(r.a.root->find("safeload"));
    r.pick("safeload.bridge");
    CHECK(r.name() == "Saved");
    CHECK(r.mode(r.canaryId) == "bridge");
    r.a.exec("engine.stop", "{}");
}

TEST_CASE("safe-load: a music draft revised while the question is open is asked about first") {
    SafeLoadRig r;
    std::string draft = "draft:1";
    r.files->unsaved.setMusicDraft([&] { return draft; });
    r.ask();
    REQUIRE(r.a.root->find("safeload"));
    draft = "draft:2";
    r.pick("safeload.bridge");
    r.pump();
    CHECK(r.name() == "Open now");
    REQUIRE(r.a.root->find("file.confirm.text"));
    CHECK(r.a.root->find("file.confirm.text")->valueText().find("music code") != std::string::npos);
    REQUIRE(r.a.root->click("file.confirm.discard"));
    r.a.root->frame(false);
    REQUIRE(r.a.root->find("safeload"));
    r.pick("safeload.bridge");
    CHECK(r.name() == "Saved");
}

TEST_CASE("safe-load: two suspects on a recovery path are asked one after the other") {
    SafeLoadRig r;
    r.listed = false;
    r.a.app->setFixedClock(1'000'000);
    r.a.exec("project.set", R"({"name":"Saved"})");
    REQUIRE(r.a.app->save(r.file));
    r.a.exec("project.set", R"({"name":"After the save"})");
    r.a.app->setFixedClock(1'061'000);
    r.a.app->tick();
    r.a.app->finishAutosave();
    r.files->openPath(r.file);
    r.a.root->frame(false);
    REQUIRE(r.a.root->find("file.recover.autosave.open"));
    r.listed = true;
    r.second = true;
    REQUIRE(r.a.root->click("file.recover.autosave.open"));
    r.a.root->frame(false);
    if (r.a.root->find("file.confirm.discard")) {
        REQUIRE(r.a.root->click("file.confirm.discard"));
        r.a.root->frame(false);
    }
    // The first plug-in's question; nothing applies or loads yet.
    REQUIRE(r.a.root->find("safeload"));
    CHECK(r.a.root->find("safeload.title")->valueText().find("Canary Verb") == 0);
    r.pick("safeload.bridge");
    r.a.root->frame(false);
    // The second's takes its place; still nothing loaded.
    REQUIRE(r.a.root->find("safeload"));
    CHECK(r.a.root->find("safeload.title")->valueText().find("Second Verb") == 0);
    CHECK(r.a.app->head().project->name == "Saved");
    CHECK(r.overrides.empty());
    r.pick("safeload.disable");
    r.a.root->frame(false);
    REQUIRE(r.overrides.size() == 2);
    CHECK(r.overrides[0] == std::pair<std::string, std::string>{"com.acme.canary", "bridge"});
    CHECK(r.overrides[1] == std::pair<std::string, std::string>{"com.acme.second", "disable"});
    CHECK(r.a.app->head().project->name == "After the save");
}

TEST_CASE("safe-load: recovering an earlier run's session asks first") {
    auto stamp = [](std::time_t when) {
        const std::tm local = gui::localTime(when);
        char text[32] = {};
        std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &local);
        return std::string(text);
    };
    const std::time_t now = std::time(nullptr);
    SafeLoadRig r(1000, 640, "unsaved/" + stamp(now) + "-1");
    const std::string left = stamp(now - 300) + "-4242";
    {
        engine::AppOptions o;
        o.workdir = r.a.dir / "earlier";
        o.scratchDir = r.a.dir / "unsaved" / left;
        auto earlier = requireValue(engine::EngineApp::create(o));
        earlier->setFixedClock(1'000'000);
        REQUIRE(earlier->newProject({}));
        cmd::Dispatcher d(r.a.registry, *earlier);
        REQUIRE(d.execute({"project.set", json::parse(R"({"name":"Sketch"})").value(), {}}));
        earlier->setFixedClock(1'060'000);
        earlier->tick();
        earlier->finishAutosave();
    }
    REQUIRE(r.a.app->recoverableSessionCount() == 1);
    REQUIRE(r.a.actions->run("ui.file.recover"));
    r.a.root->frame(false);
    REQUIRE(r.a.root->click("file.recover.open.0"));
    r.a.root->frame(false);
    if (r.a.root->find("file.confirm.discard")) {
        REQUIRE(r.a.root->click("file.confirm.discard"));
        r.a.root->frame(false);
    }
    REQUIRE(r.a.root->find("safeload"));
    REQUIRE(r.lastArgs.find("session"));
    CHECK(r.lastArgs.find("session")->asString().find(left) != std::string::npos);
    CHECK(r.name() == "Open now");

    SUBCASE("a choice recovers it") {
        r.pick("safeload.bridge");
        r.a.root->frame(false);
        REQUIRE(r.overrides.size() == 1);
        CHECK(r.overrides[0].second == "bridge");
        CHECK(r.name() == "Sketch");
        CHECK(r.a.root->find("file.recovered"));
    }
    SUBCASE("Cancel leaves the session to recover later") {
        REQUIRE(r.a.root->click("safeload.cancel"));
        r.a.root->frame(false);
        CHECK(r.name() == "Open now");
        CHECK(r.a.app->recoverableSessionCount() == 1);
    }
}

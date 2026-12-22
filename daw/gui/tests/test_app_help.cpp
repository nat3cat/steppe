// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Help's panel: connecting an agent, and what it says when it cannot.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "help/help_actions.h"
#include "supple/base/files.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"

using namespace supple;
using gui::test::App;
using gui::test::Paths;

TEST_CASE("Help opens the folder picker directly and shows compact results") {
    App a(1400, 900);
    REQUIRE(a.ok);
    std::mutex mutex;
    std::condition_variable ready;
    std::vector<std::function<void()>> posted;
    auto post = [&](std::function<void()> task) {
        std::lock_guard lock(mutex);
        posted.push_back(std::move(task));
        ready.notify_one();
    };
    auto pump = [&] {
        std::function<void()> task;
        {
            std::unique_lock lock(mutex);
            ready.wait(lock, [&] { return !posted.empty(); });
            task = std::move(posted.front());
            posted.erase(posted.begin());
        }
        task();
    };
    std::filesystem::path destination;
    bool picked = false;
    a.post = post;
    a.dialogs.onShow = [&](const auto& request, auto answer) {
        picked = true;
        CHECK(request.kind == gui::NativeDialogs::Request::Kind::Folder);
        CHECK_FALSE(a.root->find("help.panel"));
        answer(Paths{destination});
    };
    gui::HelpActions help(*a.root, *a.actions, a.dialogs, post, gui::help::ownExecutable());
    const auto layout = gui::ChromeLayout::defaults();
    REQUIRE(layout.menus.back().title == "Help");
    for (const auto& action : layout.menus.back().items)
        REQUIRE(a.actions->registry().find(action));
    for (const bool link : {false, true}) {
        destination = a.dir / (link ? "link" : "copy");
        std::filesystem::create_directories(destination);
        picked = false;
        REQUIRE(a.actions->run(link ? "ui.help.skill_link" : "ui.help.skill"));
        CHECK(picked);
        pump();  // native picker response
        pump();  // export worker completion
        a.root->frame(false);
        const auto* panel = a.root->find("help.panel");
        const auto* close = a.root->find("help.close");
        REQUIRE(panel);
        REQUIRE(close);
        CHECK(panel->bounds().bottom() - close->bounds().bottom() < 24);
        CHECK(a.root->find("help.status")
                  ->valueText()
                  .find(link ? "Link created at" : "Skill saved to") != std::string::npos);
        CHECK(std::filesystem::exists(destination / std::string(product::kSlug) / "SKILL.md"));
        a.snapshot(link ? "skill-link.png" : "skill.png");
        REQUIRE(a.root->click("help.close"));
        // Existing targets ask before the export worker is started.
        REQUIRE(a.actions->run(link ? "ui.help.skill_link" : "ui.help.skill"));
        pump();
        REQUIRE(a.root->find("help.skill.replace"));
        a.root->frame(false);
        a.snapshot(link ? "skill-link-replace.png" : "skill-replace.png");
        REQUIRE(a.root->click("help.close"));
        REQUIRE(gui::help::removeExportTree(destination));
    }
    REQUIRE(a.actions->run("ui.help.mcp"));
    a.root->frame(false);
    REQUIRE(a.root->find("help.mcp.json"));
    const auto json = a.root->find("help.mcp.json")->valueText();
    CHECK(json.find("\n    ") != std::string::npos);
    auto* mcpScroll = dynamic_cast<ui::ScrollView*>(a.root->find("help.mcp.scroll"));
    REQUIRE(mcpScroll);
    mcpScroll->scrollToEnd();
    a.root->frame(false);
    REQUIRE(a.root->click("help.mcp.json.copy"));
    auto copied = a.root->clipboard();
    std::erase(copied, '\r');  // the Windows clipboard holds CRLF line endings
    CHECK(copied == json);
    mcpScroll->scrollTo(0);
    a.root->frame(false);
    a.snapshot("help-mcp.png");
    REQUIRE(a.actions->run("ui.help.agent"));
    a.root->frame(false);
    CHECK_FALSE(a.root->find("help.agent.selected"));
    REQUIRE(a.root->click("help.agent.codex"));
    CHECK(a.root->find("help.agent.command")->valueText().starts_with("codex mcp add "));
    if (gui::help::nativePlatform() != gui::help::Platform::Windows)
        CHECK(a.root->find("help.status")->valueText().find("PowerShell") == std::string::npos);
    REQUIRE(a.root->click("help.agent.hermes"));
    CHECK(a.root->find("help.status")->valueText().find("Hermes enables") != std::string::npos);
    REQUIRE(a.root->click("help.agent.antigravity"));
    CHECK(a.root->find("help.agent.command")->valueText().starts_with("agy mcp add "));
    CHECK(a.root->find("help.agent.command")->valueText().find(" -- ") != std::string::npos);
    CHECK(a.root->find("help.agent.skill")->valueText().find(".gemini") != std::string::npos);
    CHECK(a.root->find("help.status")->valueText().find("Hermes enables") == std::string::npos);
    REQUIRE(a.root->click("help.agent.pi"));
    CHECK(dynamic_cast<ui::Toggle*>(a.root->find("help.agent.pi"))->on());
    CHECK_FALSE(dynamic_cast<ui::Toggle*>(a.root->find("help.agent.antigravity"))->on());
    CHECK(a.root->find("help.agent.command")->valueText().starts_with("pi mcp add "));
    CHECK(a.root->find("help.agent.command")->valueText().find(" -- ") != std::string::npos);
    {
        const auto piFolders = gui::help::skillFolders(gui::help::Harness::Pi);
        REQUIRE_FALSE(piFolders.empty());
        const auto shown = (piFolders.front() / std::string(product::kSlug)).u8string();
        CHECK(a.root->find("help.agent.skill")
                  ->valueText()
                  .find(std::string(shown.begin(), shown.end())) != std::string::npos);
    }
    // All five harnesses fit on one row inside the panel.
    a.root->frame(false);
    CHECK(a.root->find("help.agent.pi")->bounds().right() <=
          a.root->find("help.panel")->bounds().right());
    CHECK(a.root->find("help.agent.pi")->bounds().y ==
          a.root->find("help.agent.claude")->bounds().y);
    REQUIRE(a.root->click("help.agent.claude"));
    CHECK(a.root->find("help.status")->valueText().find("Hermes enables") == std::string::npos);
    a.root->frame(false);
    CHECK(a.root->find("help.panel")->bounds().bottom() -
              a.root->find("help.close")->bounds().bottom() <
          24);
    a.snapshot("help-agent.png");
    REQUIRE(a.root->click("help.close"));
    REQUIRE(a.root->click("menu.Help"));
    a.root->frame(false);
    a.snapshot("help-menu.png");
}

TEST_CASE("Help blocks connection commands and skill links from a macOS translocation path") {
    App a;
    REQUIRE(a.ok);
    bool picked = false;
    a.dialogs.onShow = [&](const auto&, auto) { picked = true; };
    gui::HelpActions help(
        *a.root, *a.actions, a.dialogs, a.post,
        std::filesystem::path("/private/AppTranslocation/id/d/Example.app/Contents/MacOS/app"));
    for (const auto* action : {"ui.help.mcp", "ui.help.agent", "ui.help.skill_link"}) {
        REQUIRE(a.actions->run(action));
        a.root->frame(false);
        CHECK_FALSE(picked);
        REQUIRE(a.root->find("help.status"));
        CHECK(a.root->find("help.status")->valueText().find("Applications") != std::string::npos);
        CHECK_FALSE(a.root->find("help.agent.connect"));
        CHECK_FALSE(a.root->find("help.agent.copy"));
        CHECK_FALSE(a.root->find("help.mcp.proxy.copy"));
    }
    a.snapshot("help-translocation.png");
    REQUIRE(a.actions->run("ui.help.skill"));
    CHECK(picked);  // A copy remains valid after the temporary mount goes away.
    CHECK_FALSE(a.root->find("help.panel"));
}

TEST_CASE("Help identifies only the missing MCP helper") {
    App a;
    REQUIRE(a.ok);
    const auto executable = a.dir / "installed" / std::string(product::kSlug);
    const auto helpers = gui::help::executables(executable, gui::help::nativePlatform());
    std::filesystem::create_directories(executable.parent_path());
    REQUIRE(writeFileAtomic(helpers.mcp, "fixture"));
    gui::HelpActions help(*a.root, *a.actions, a.dialogs, a.post, executable);
    REQUIRE(a.actions->run("ui.help.mcp"));
    a.root->frame(false);
    const auto message = a.root->find("help.mcp.missing")->valueText();
    const auto engineText = helpers.engine.u8string();
    CHECK(message.find(std::string(engineText.begin(), engineText.end())) != std::string::npos);
    CHECK(message.find("Missing helper: " + helpers.mcp.string()) == std::string::npos);
    CHECK(a.root->find("help.panel")->bounds().bottom() -
              a.root->find("help.close")->bounds().bottom() >=
          16);
    a.snapshot("help-missing-helper.png");
}

#if !defined(_WIN32)
TEST_CASE("Help connect links the skill once beside the MCP registration") {
    App a(1400, 900);
    REQUIRE(a.ok);
    // A fake claude first on PATH, and a private Claude Code config folder.
    const auto bin = a.dir / "bin", config = a.dir / "claude-config";
    std::filesystem::create_directories(bin);
    REQUIRE(writeFileAtomic(bin / "claude", "#!/bin/sh\necho \"Added stdio MCP server $5\"\n"));
    std::filesystem::permissions(bin / "claude", std::filesystem::perms::owner_all);
    struct Restore {
        std::string name;
        std::optional<std::string> value;
        ~Restore() {
            if (value)
                ::setenv(name.c_str(), value->c_str(), 1);
            else
                ::unsetenv(name.c_str());
        }
    };
    const auto saved = [](const char* name) {
        const char* value = std::getenv(name);
        return Restore{name, value ? std::optional<std::string>(value) : std::nullopt};
    };
    const Restore path = saved("PATH"), claude = saved("CLAUDE_CONFIG_DIR");
    ::setenv("PATH", (bin.string() + ":" + path.value.value_or("/usr/bin:/bin")).c_str(), 1);
    ::setenv("CLAUDE_CONFIG_DIR", config.string().c_str(), 1);
    std::mutex mutex;
    std::condition_variable ready;
    std::vector<std::function<void()>> posted;
    auto post = [&](std::function<void()> task) {
        std::lock_guard lock(mutex);
        posted.push_back(std::move(task));
        ready.notify_one();
    };
    auto pump = [&] {
        std::function<void()> task;
        {
            std::unique_lock lock(mutex);
            ready.wait(lock, [&] { return !posted.empty(); });
            task = std::move(posted.front());
            posted.erase(posted.begin());
        }
        task();
    };
    gui::HelpActions help(*a.root, *a.actions, a.dialogs, post, gui::help::ownExecutable());
    const auto target = config / "skills" / std::string(product::kSlug);
    REQUIRE(a.actions->run("ui.help.agent"));
    a.root->frame(false);
    CHECK(a.root->find("help.agent.skill")->valueText().find(target.string()) != std::string::npos);
    for (const auto* expected : {"Skill linked at ", "Skill already installed at "}) {
        REQUIRE(a.root->click("help.agent.connect"));
        pump();
        a.root->frame(false);
        const auto status = a.root->find("help.status")->valueText();
        CHECK(status.find(expected) != std::string::npos);
        CHECK(status.find("Added stdio MCP server") != std::string::npos);
        CHECK(gui::help::inspectTarget(target) == gui::help::Target::Link);
        CHECK(std::filesystem::is_regular_file(target / "SKILL.md"));
        // Wrapped lines are measured at the panel's width: the buttons stay inside it.
        CHECK(a.root->find("help.close")->bounds().bottom() <=
              a.root->find("help.panel")->bounds().bottom());
    }
    a.snapshot("help-agent-connected.png");
    REQUIRE(a.root->click("help.close"));
}
#endif

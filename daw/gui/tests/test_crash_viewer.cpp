// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The restart notice, and Help > Crash reports.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "app_rig.h"
#include "crash_banner.h"
#include "crash_report_text.h"
#include "help_actions.h"
#include "supple/base/files.h"
#include "supple/diagnostics/reports.h"
#include "supple/gui/process.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"

using namespace supple;
using gui::test::App;
using gui::test::NoticeShell;
using gui::test::Paths;

namespace {
const char* kNoticeOne = "00000000000000000000000000000001";
const char* kNoticeTwo = "00000000000000000000000000000002";
const char* kNoticeThree = "00000000000000000000000000000003";

std::string noticeText(App& a) {
    auto* text = a.root->find("crash.notice.text");
    return text ? text->valueText() : std::string();
}
void ageFile(const std::filesystem::path& path, int hours) {
    std::filesystem::last_write_time(
        path, std::filesystem::file_time_type::clock::now() - std::chrono::hours(hours));
}
}  // namespace

TEST_CASE("the restart notice sits under the transport and Dismiss acknowledges what it covered") {
    App a;
    REQUIRE(a.ok);
    const auto dir = a.app->diagnosticsDir();
    SUBCASE("with nothing left behind there is no banner") {
        NoticeShell s(a);
        const auto* banner = a.root->find("crash.notice");
        REQUIRE(banner);
        CHECK_FALSE(banner->visibleInTree());
        CHECK(noticeText(a).empty());
    }
    SUBCASE("a report says so, plainly, and Dismiss hides it for good") {
        REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Gui));
        NoticeShell s(a);
        const auto* banner = a.root->find("crash.notice");
        REQUIRE(banner);
        REQUIRE(banner->visibleInTree());
        CHECK(noticeText(a).find("closed unexpectedly last time") != std::string::npos);
        CHECK(noticeText(a).find("A report was saved on this computer.") != std::string::npos);
        // Under the transport, above the arrangement: not modal, nothing else moves out of reach.
        const auto* transport = a.root->find("transport");
        if (transport)
            CHECK(banner->bounds().y >= transport->bounds().y + transport->bounds().h - 1);
        CHECK(banner->bounds().h > 0);
        a.snapshot("crash-notice-report.png");
        REQUIRE(a.root->click("crash.notice.dismiss"));
        a.root->frame(false);
        CHECK_FALSE(a.root->find("crash.notice")->visibleInTree());
        auto listing = requireValue(diagnostics::listReports(dir));
        REQUIRE(listing.reports.size() == 1);
        CHECK(listing.reports[0].acknowledged);
        CHECK(std::filesystem::exists(dir / (std::string(kNoticeOne) + ".json")));  // kept
        // The next start has nothing to say.
        NoticeShell next(a);
        CHECK_FALSE(a.root->find("crash.notice")->visibleInTree());
    }
    SUBCASE("a crash inside a plug-in names it") {
        REQUIRE(diagnostics::writeSampleCrash(kNoticeOne, "Canary Verb", "Acme", dir, {},
                                              diagnostics::Role::Gui));
        NoticeShell s(a);
        CHECK(noticeText(a).find("Canary Verb by Acme was running when") == 0);
        CHECK(noticeText(a).find("A report was saved on this computer.") != std::string::npos);
        // The rest of what the report says is the viewer's: the banner keeps to one short line.
        CHECK(noticeText(a).find("cannot prove") == std::string::npos);
        a.snapshot("crash-notice-plugin.png");
        // "Show report" is the boxed button and Dismiss goes quiet.
        const auto* show = dynamic_cast<ui::Button*>(a.root->find("crash.notice.show"));
        const auto* dismiss = dynamic_cast<ui::Button*>(a.root->find("crash.notice.dismiss"));
        REQUIRE(show);
        REQUIRE(dismiss);
        CHECK(show->valueText() == "Show report");
        CHECK_FALSE(show->quiet);
        CHECK(dismiss->quiet);
    }
    SUBCASE("a run that left no report says that, and why that can be") {
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeOne, dir, diagnostics::Role::Gui));
        NoticeShell s(a);
        CHECK(noticeText(a).find("no crash report was written") != std::string::npos);
        // No report to show: Dismiss alone, and boxed.
        CHECK(a.root->find("crash.notice.show") == nullptr);
        CHECK_FALSE(dynamic_cast<ui::Button*>(a.root->find("crash.notice.dismiss"))->quiet);
        a.snapshot("crash-notice-no-report.png");
        REQUIRE(a.root->click("crash.notice.dismiss"));
        a.root->frame(false);
        CHECK_FALSE(a.root->find("crash.notice")->visibleInTree());
        // Dismissing deletes nothing: the record of that run stays.
        CHECK(std::filesystem::exists(dir / (std::string(kNoticeOne) + ".run")));
        // And that run is not announced again at the next start.
        NoticeShell next(a);
        CHECK_FALSE(a.root->find("crash.notice")->visibleInTree());
    }
    SUBCASE("earlier closes are counted, and one Dismiss covers them all") {
        REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeTwo, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleCrash(kNoticeThree, "Canary Verb", "Acme", dir, {},
                                              diagnostics::Role::Gui));
        ageFile(dir / (std::string(kNoticeOne) + ".json"), 9);
        ageFile(dir / (std::string(kNoticeTwo) + ".run"), 5);
        NoticeShell s(a);
        CHECK(noticeText(a).find("Canary Verb by Acme") == 0);
        // The count of earlier closes is the viewer's to tell: the banner keeps to two
        // sentences, and the button that opens the viewer carries the count.
        CHECK(noticeText(a).find("also closed unexpectedly") == std::string::npos);
        std::string opened;
        s.shell.showCrashReport = [&](const std::string& incident) { opened = incident; };
        const auto* show = a.root->find("crash.notice.show");
        REQUIRE(show);
        CHECK(show->valueText() == "Show reports (3)");
        a.snapshot("crash-notice-earlier.png");
        REQUIRE(a.root->click("crash.notice.show"));
        CHECK(opened == kNoticeThree);  // the newest report, not the newest run
        REQUIRE(a.root->click("crash.notice.dismiss"));
        a.root->frame(false);
        auto notice = requireValue(diagnostics::lastRunNotice(dir, diagnostics::Role::Gui));
        CHECK_FALSE(notice);
    }
    SUBCASE("a headless engine's incident is not the banner's, and Dismiss leaves it alone") {
        REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Engine));
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeTwo, dir, diagnostics::Role::Engine));
        {
            NoticeShell s(a);
            CHECK_FALSE(a.root->find("crash.notice")->visibleInTree());
        }
        // With a GUI incident beside them, only that one is announced and dismissed.
        REQUIRE(diagnostics::writeSampleReport(kNoticeThree, dir, diagnostics::Role::Gui));
        NoticeShell s(a);
        REQUIRE(a.root->find("crash.notice")->visibleInTree());
        CHECK(noticeText(a).find("also closed unexpectedly") == std::string::npos);
        REQUIRE(a.root->click("crash.notice.dismiss"));
        a.root->frame(false);
        auto listing = requireValue(diagnostics::listReports(dir));
        for (const auto& report : listing.reports)
            CHECK(report.acknowledged == (report.incident == kNoticeThree));
        REQUIRE(listing.unreported.size() == 1);
        CHECK_FALSE(listing.unreported[0].acknowledged);
    }
    SUBCASE("a run whose report was made but whose record was left is announced once") {
        // Its reader ended between writing the report and removing the record.
        REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeOne, dir, diagnostics::Role::Gui));
        NoticeShell s(a);
        CHECK(noticeText(a).find("A report was saved on this computer.") != std::string::npos);
        CHECK(a.root->find("crash.notice.show")->valueText() == "Show report");
        CHECK_FALSE(std::filesystem::exists(dir / (std::string(kNoticeOne) + ".run")));
    }
}

// ---------------------------------------------------------------- the crash report viewer

namespace {
std::string rowText(App& a, std::size_t i) {
    auto* row = a.root->find("crash.viewer.row." + std::to_string(i));
    return row ? row->valueText() : std::string();
}
}  // namespace

TEST_CASE("crash report text: causes in words, and a report read as far as it can be") {
    CHECK(
        gui::causeSentence("linux", "crash", 1, 11, true).find("segmentation fault (signal 11)") !=
        std::string::npos);
    CHECK(gui::causeSentence("macos", "crash", 1, 10, true).find("bus error") != std::string::npos);
    CHECK(gui::causeSentence("linux", "crash", 1, 10, true).find("bus error") == std::string::npos);
    CHECK(gui::causeSentence("windows", "crash", 2, 0xC0000005LL, true).find("access violation") !=
          std::string::npos);
    CHECK(gui::causeSentence("windows", "crash", 2, 0xC0000005LL, true).find("0xC0000005") !=
          std::string::npos);
    CHECK(gui::causeSentence("linux", "crash", 3, 0, true).find("std::terminate") !=
          std::string::npos);
    CHECK(gui::causeSentence("linux", "unexpected_exit", 0, 7, false)
              .find("exit with the status 7") == std::string::npos);  // "It exited with ..."
    CHECK(gui::causeSentence("linux", "unexpected_exit", 0, 7, false).find("status 7") !=
          std::string::npos);
    // A run that was killed has no status to tell.
    CHECK(gui::causeSentence("linux", "unexpected_exit", 0, 0, false).find("status") ==
          std::string::npos);
    // A report with nothing but a kind reads as a report that holds little, never as an error.
    const auto bare = requireValue(json::parse(R"({"kind":"crash"})"));
    const auto page = gui::describeReport(bare, "");
    CHECK(page.headline.find("closed unexpectedly") != std::string::npos);
    CHECK(page.plugin.empty());
    CHECK(page.text().find("Nothing is noted as missing.") != std::string::npos);
    // A bridge's death says the app kept running, and names the plug-in that was in it.
    const auto bridge = requireValue(json::parse(
        R"({"kind":"bridge_exit","platform":"linux","role":"gui","code":11,"cause":0,)"
        R"("bridge":1,"plugins":[{"id":0,"name":"Canary Verb","vendor":"Acme","bridge":1}],)"
        R"("bridges":[{"id":1,"state":"ended","ended":{"how":"signal","code":11},"instances":[0]}],)"
        R"("attribution":{"confidence":"bridge_exit","plugin":0}})"));
    const auto died = gui::describeReport(bridge, "1 Jan 2030, 09:00");
    CHECK(died.headline.find("Canary Verb by Acme was running in a separate process") == 0);
    CHECK(died.text().find("kept running") != std::string::npos);
    CHECK(died.text().find("Process 1 · ended by a signal (status 11) · Canary Verb") !=
          std::string::npos);
    // A bridge that wrote its own account says so, and does not claim more than that.
    const auto own = [](const char* level, const char* plugin) {
        return json::parse(
            std::string(R"({"kind":"bridge_exit","platform":"linux","role":"gui","code":11,)"
                        R"("cause":0,"bridge":1,"capture":"bridge",)"
                        R"("modules":[{"format":"elf","id":"aabb"}],)"
                        R"("threads":[{"ordinal":0,"role":"fault","state":"walked","stop":"end",)"
                        R"("frames":[{"module":0,"offset":"0x10","return":false}]},)"
                        R"({"ordinal":1,"role":"bridge_control","state":"unavailable",)"
                        R"("reason":"not_collected","frames":[]}],)"
                        R"("plugins":[{"id":0,"name":"Canary Verb","vendor":"Acme","bridge":1,)"
                        R"("build":{"format":"elf","id":"aabb"}}],)"
                        R"("bridges":[{"id":1,"state":"ended","ended":{"how":"signal","code":11},)"
                        R"("instances":[0]}],"attribution":{"confidence":")") +
            level + R"(","plugin":)" + plugin + "}}");
    };
    const auto image = requireValue(own("fault_in_image", "0"));
    const auto inImage = gui::describeReport(image, "1 Jan 2030, 09:00");
    CHECK(inImage.headline.find("Canary Verb by Acme was running in a separate process") == 0);
    CHECK(inImage.text().find("The process wrote down where it stopped itself: inside Canary Verb "
                              "by Acme's code.") != std::string::npos);
    CHECK(inImage.text().find("could have written that account too") != std::string::npos);
    CHECK(inImage.text().find("does not prove it") != std::string::npos);
    CHECK(inImage.text().find("wrote these itself") != std::string::npos);  // the threads' note
    CHECK(inImage.text().find("#0  Canary Verb +0x10  (where it stopped)") != std::string::npos);
    CHECK(inImage.text().find("Plug-in process: control thread · not read: it was not collected") !=
          std::string::npos);
    const auto token = requireValue(own("active_token", "0"));
    CHECK(gui::describeReport(token, "").text().find("a clue, not proof") != std::string::npos);
    const auto nobody = requireValue(own("bridge_exit", "null"));
    const auto none = gui::describeReport(nobody, "");
    CHECK(none.text().find("It names no plug-in.") != std::string::npos);
    CHECK(none.headline.find("A separate process that runs plug-ins stopped.") == 0);
    // A bridge that left no account of its own says none of this.
    CHECK(died.text().find("wrote down where it stopped itself") == std::string::npos);
    // A kind this version does not know is said to be unknown, and what it holds is still shown.
    const auto future = requireValue(json::parse(
        R"({"kind":"from_the_future","plugins":[{"id":0,"name":"Canary Verb","vendor":"Acme"}]})"));
    const auto other = gui::describeReport(future, "1 Jan 2030, 09:00");
    CHECK(other.headline.find("cannot fully read") != std::string::npos);
    CHECK(other.text().find("Canary Verb by Acme") != std::string::npos);
}

TEST_CASE("crash report text: threads, commands, limits and counters are all in the page") {
    const auto report = requireValue(json::parse(R"({
      "kind":"crash","platform":"linux","architecture":"x86_64","role":"gui","code":11,"cause":1,
      "native_fatal_status":true,"terminal_context":true,
      "build":{"version":"0.6.0","commit":"abc","dirty":false},
      "unavailable":["frames are best effort","a limit of this report"],
      "modules":[{"format":"elf","id":"0123456789abcdef0123"},{"format":"elf","id":"aaaa"}],
      "threads":[
        {"ordinal":0,"role":"fault","state":"walked","stop":"end",
         "frames":[{"module":0,"offset":"0x10","return":false},
                   {"module":1,"offset":"0x20","return":true},
                   {"module":null,"return":true}]},
        {"ordinal":1,"role":"model","state":"unavailable","reason":"ptrace_denied"},
        {"ordinal":2,"role":"a_role_from_the_future","state":"walked","stop":"depth","frames":[]},
        {"ordinal":3,"role":"bridge_control","state":"walked","stop":"end","frames":[]},
        {"ordinal":4,"role":"bridge_audio","worker":2,"state":"walked","stop":"end","frames":[]}],
      "plugins":[{"id":0,"kind":"vst3","origin":"foreign","mode":"in_process","state":"active",
                  "build":{"format":"elf","id":"0123456789abcdef0123"},"name":"Canary Verb"}],
      "commands":[{"seq":1,"name":"transport.play","origin":"ui","state":"ended"},
                  {"seq":2,"name":"fx.add","origin":"mcp","state":"begun"}],
      "attribution":{"confidence":"fault_in_image","plugin":0},
      "dropped":{"threads":3,"plugins":0,"commands":2},
      "a_field_from_the_future":[1,2,3]})"));
    const auto page = gui::describeReport(report, "17 Nov 2026, 14:32");
    const auto text = page.text();
    CHECK(page.headline ==
          "Canary Verb was running when " + std::string(product::kName) + " closed unexpectedly.");
    CHECK(page.subtitle.find("Saved 17 Nov 2026, 14:32") == 0);
    CHECK(page.subtitle.find("0.6.0") != std::string::npos);
    CHECK(text.find("segmentation fault (signal 11)") != std::string::npos);
    // A frame in a plug-in's own file is named by the plug-in; others by their file's identity.
    CHECK(text.find("#0  Canary Verb +0x10  (where it stopped)") != std::string::npos);
    CHECK(text.find("#1  elf aaaa +0x20") != std::string::npos);
    CHECK(text.find("#2  (code with no file)") != std::string::npos);
    CHECK(text.find("Faulting thread · reached the end of its stack") != std::string::npos);
    CHECK(text.find("Model thread · not read: the system did not allow reading it") !=
          std::string::npos);
    CHECK(text.find("a_role_from_the_future · stopped at the depth limit") != std::string::npos);
    CHECK(text.find("Plug-in process: control thread · reached the end of its stack") !=
          std::string::npos);
    CHECK(text.find("Plug-in process: audio thread") != std::string::npos);
    CHECK(text.find("running  fx.add  (agent (MCP))") != std::string::npos);
    CHECK(text.find("done     transport.play  (app)") != std::string::npos);
    // Every limit the report states and every counter that is not zero.
    CHECK(text.find("a limit of this report") != std::string::npos);
    CHECK(text.find("3 threads left out") != std::string::npos);
    CHECK(text.find("2 commands left out") != std::string::npos);
    CHECK(text.find("plug-ins left out") == std::string::npos);  // a zero counter says nothing
    CHECK(text.find("What is missing (4)") != std::string::npos);
}

TEST_CASE("Help > Crash reports lists what earlier runs left and shows one in plain words") {
    App a(1280, 800);
    REQUIRE(a.ok);
    const auto dir = a.app->diagnosticsDir();
    gui::HelpActions help(*a.root, *a.actions, a.dialogs, a.post, gui::help::ownExecutable(), dir);
    std::string copied;
    std::filesystem::path revealed;
    help.crashReports().copyText = [&](const std::string& text) { copied = text; };
    a.dialogs.onReveal = [&](const std::filesystem::path& p) { revealed = p; };
    const auto layout = gui::ChromeLayout::defaults();
    CHECK(std::find(layout.menus.back().items.begin(), layout.menus.back().items.end(),
                    "ui.help.crash_reports") != layout.menus.back().items.end());
    SUBCASE("with no reports it says so and offers nothing to delete") {
        REQUIRE(a.actions->run("ui.help.crash_reports"));
        a.root->frame(false);
        REQUIRE(a.root->find("crash.viewer"));
        CHECK(a.root->find("crash.viewer.empty")->valueText().find("no crash reports") !=
              std::string::npos);
        CHECK_FALSE(a.root->find("crash.viewer.delete_all")->visible);
        REQUIRE(a.root->click("crash.viewer.folder"));
        CHECK(revealed == dir);
        a.snapshot("crash-viewer-empty.png");
        REQUIRE(a.root->click("crash.viewer.close"));
        CHECK_FALSE(a.root->find("crash.viewer"));
    }
    SUBCASE("reports newest first, the newest shown, detail folded, summary copied") {
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeOne, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleReport(kNoticeTwo, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleCrash(kNoticeThree, "Canary Verb", "Acme", dir, {},
                                              diagnostics::Role::Gui));
        ageFile(dir / (std::string(kNoticeOne) + ".run"), 9);
        ageFile(dir / (std::string(kNoticeTwo) + ".json"), 5);
        REQUIRE(a.actions->run("ui.help.crash_reports"));
        a.root->frame(false);
        REQUIRE(a.root->find("crash.viewer.row.2"));
        CHECK_FALSE(a.root->find("crash.viewer.row.3"));
        CHECK(rowText(a, 0).find("Crash · Canary Verb") != std::string::npos);
        CHECK(rowText(a, 1).find("Unexpected exit") != std::string::npos);
        CHECK(rowText(a, 2).find("No report was written") != std::string::npos);
        // The newest is shown: a plain sentence first, its plug-in named.
        const auto headline = a.root->find("crash.viewer.headline")->valueText();
        CHECK(headline.find("Canary Verb by Acme was running when") == 0);
        CHECK(a.root->find("crash.viewer.sentences")->valueText().find("cannot prove") !=
              std::string::npos);
        // The technical detail is folded, and opens.
        for (const auto* id : {"plugins", "threads", "limits"}) {
            const auto* fold = a.root->find(std::string("crash.viewer.section.") + id);
            REQUIRE(fold);
            CHECK(fold->valueText() == "folded");
        }
        REQUIRE(a.root->click("crash.viewer.section.plugins.toggle"));
        a.root->frame(false);
        CHECK(a.root->find("crash.viewer.section.plugins")->valueText() == "open");
        CHECK(a.root->find("crash.viewer.section.plugins.lines.0")
                  ->valueText()
                  .find("Canary Verb by Acme") != std::string::npos);
        a.snapshot("crash-viewer-report.png");
        // The summary holds the plain words and every section, folded or not.
        REQUIRE(a.root->click("crash.viewer.copy"));
        CHECK(copied.find("Canary Verb by Acme was running when") == 0);
        CHECK(copied.find("Plug-ins (1)") != std::string::npos);
        CHECK(copied.find("Threads (1)") != std::string::npos);
        CHECK(copied.find("What is missing") != std::string::npos);
        // Another row shows its own page.
        REQUIRE(a.root->click("crash.viewer.row.2"));
        a.root->frame(false);
        CHECK(a.root->find("crash.viewer.headline")->valueText().find("no crash report") !=
              std::string::npos);
        CHECK_FALSE(a.root->find("crash.viewer.section.plugins"));
        a.snapshot("crash-viewer-unreported.png");
    }
    SUBCASE(
        "Save a copy writes the report as it is where the user picks; an unreported run has none") {
        REQUIRE(diagnostics::writeSampleCrash(kNoticeOne, "Canary Verb", "Acme", dir, {},
                                              diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeTwo, dir, diagnostics::Role::Gui));
        ageFile(dir / (std::string(kNoticeTwo) + ".run"), 4);
        const auto target = a.dir / "copy" / "report.json";
        std::filesystem::create_directories(target.parent_path());
        std::string suggested;
        a.dialogs.onShow = [&](const auto& request, auto answer) {
            suggested = request.start.string();
            answer(Paths{target});
        };
        REQUIRE(a.actions->run("ui.help.crash_reports"));
        a.root->frame(false);
        REQUIRE(a.root->find("crash.viewer.save")->visible);
        REQUIRE(a.root->click("crash.viewer.save"));
        a.root->frame(false);
        // The dialog was offered a name that says what it is, and the copy is the file itself.
        CHECK(suggested.find(std::string(product::kSlug) + "-crash-00000000.json") !=
              std::string::npos);
        const auto original = requireValue(diagnostics::readReport(kNoticeOne, dir));
        std::ifstream in(target, std::ios::binary);
        const std::string copy((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(copy == original);
        CHECK(
            a.root->find("crash.viewer.status")->valueText().find("Saved a copy as report.json") !=
            std::string::npos);
        // Nothing else in the folder changed: saving a copy is not acknowledging.
        auto listing = requireValue(diagnostics::listReports(dir));
        CHECK_FALSE(listing.reports[0].acknowledged);
        // The run that left no report has nothing to copy.
        REQUIRE(a.root->click("crash.viewer.row.1"));
        a.root->frame(false);
        CHECK_FALSE(a.root->find("crash.viewer.save")->visible);
    }
    SUBCASE(
        "Save a copy over a file the user chose to replace leaves it whole when the write fails") {
        REQUIRE(diagnostics::writeSampleCrash(kNoticeOne, "Canary Verb", "Acme", dir, {},
                                              diagnostics::Role::Gui));
        const auto target = a.dir / "copy" / "report.json";
        std::filesystem::create_directories(target.parent_path());
        const std::string previous = "what the user already had there\n";
        {
            std::ofstream out(target, std::ios::binary);
            out << previous;
        }
        a.dialogs.onShow = [&](const auto&, auto answer) { answer(Paths{target}); };
        // The write is refused when it syncs, as a full disk refuses it part-way.
        int refused = 0;
        setFileSyncHookForTesting([&](const std::filesystem::path& f) {
            if (f.parent_path() != target.parent_path()) return true;
            ++refused;
            return false;
        });
        REQUIRE(a.actions->run("ui.help.crash_reports"));
        a.root->frame(false);
        REQUIRE(a.root->click("crash.viewer.save"));
        a.root->frame(false);
        setFileSyncHookForTesting({});
        CHECK(refused >= 1);
        const auto readTarget = [&] {
            std::ifstream in(target, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        };
        CHECK(readTarget() == previous);
        CHECK(a.root->find("crash.viewer.status")->valueText().find("Could not save a copy") !=
              std::string::npos);
        // The failed attempt left nothing beside it.
        std::size_t files = 0;
        for (const auto& entry : std::filesystem::directory_iterator(target.parent_path())) {
            (void)entry;
            ++files;
        }
        CHECK(files == 1);
        // And once the disk takes it, the same choice replaces the file with the report.
        REQUIRE(a.root->click("crash.viewer.save"));
        a.root->frame(false);
        const auto original = requireValue(diagnostics::readReport(kNoticeOne, dir));
        CHECK(readTarget() == original);
    }
    SUBCASE("Mark as seen acknowledges; deleting asks twice") {
        REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleReport(kNoticeTwo, dir, diagnostics::Role::Gui));
        ageFile(dir / (std::string(kNoticeOne) + ".json"), 3);
        REQUIRE(a.actions->run("ui.help.crash_reports"));
        a.root->frame(false);
        REQUIRE(a.root->find("crash.viewer.seen")->visible);
        REQUIRE(a.root->click("crash.viewer.seen"));
        a.root->frame(false);
        {
            auto listing = requireValue(diagnostics::listReports(dir));
            for (const auto& r : listing.reports)
                CHECK(r.acknowledged == (r.incident == kNoticeTwo));
        }
        CHECK_FALSE(a.root->find("crash.viewer.seen")->visible);  // the shown one is seen now
        // One click only arms it.
        REQUIRE(a.root->click("crash.viewer.delete"));
        CHECK(a.root->find("crash.viewer.delete")->valueText() == "Click again to delete");
        CHECK(std::filesystem::exists(dir / (std::string(kNoticeTwo) + ".json")));
        REQUIRE(a.root->click("crash.viewer.delete"));
        a.root->frame(false);
        CHECK_FALSE(std::filesystem::exists(dir / (std::string(kNoticeTwo) + ".json")));
        CHECK(std::filesystem::exists(dir / (std::string(kNoticeOne) + ".json")));
        CHECK(a.root->find("crash.viewer.row.0"));
        CHECK_FALSE(a.root->find("crash.viewer.row.1"));
        // Delete all asks twice too, and says what it will do.
        REQUIRE(a.root->click("crash.viewer.delete_all"));
        CHECK(a.root->find("crash.viewer.delete_all")->valueText().find("Click again") !=
              std::string::npos);
        CHECK(std::filesystem::exists(dir / (std::string(kNoticeOne) + ".json")));
        REQUIRE(a.root->click("crash.viewer.delete_all"));
        a.root->frame(false);
        CHECK_FALSE(std::filesystem::exists(dir / (std::string(kNoticeOne) + ".json")));
        CHECK(a.root->find("crash.viewer.empty"));
    }
    SUBCASE("a kind this version does not know is listed as other, never hidden") {
        REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Gui));
        const auto path = dir / (std::string(kNoticeOne) + ".json");
        std::string text;
        {
            std::ifstream in(path, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const std::string from = "\"unexpected_exit\"";
        const auto at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), "\"from_the_future\"");
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << text;
        }
        REQUIRE(a.actions->run("ui.help.crash_reports"));
        a.root->frame(false);
        REQUIRE(a.root->find("crash.viewer.row.0"));
        CHECK(rowText(a, 0).find("Other report") != std::string::npos);
        CHECK(a.root->find("crash.viewer.headline")->valueText().find("cannot fully read") !=
              std::string::npos);
    }
}

TEST_CASE("the banner's Show report opens the viewer on the incident the banner covers") {
    App a(1280, 800);
    REQUIRE(a.ok);
    const auto dir = a.app->diagnosticsDir();
    REQUIRE(diagnostics::writeSampleReport(kNoticeOne, dir, diagnostics::Role::Gui));
    REQUIRE(diagnostics::writeSampleCrash(kNoticeTwo, "Canary Verb", "Acme", dir, {},
                                          diagnostics::Role::Gui));
    ageFile(dir / (std::string(kNoticeOne) + ".json"), 6);
    NoticeShell s(a);
    gui::HelpActions help(*a.root, *a.actions, a.dialogs, a.post, gui::help::ownExecutable(), dir);
    s.shell.showCrashReport = [&](const std::string& incident) {
        help.crashReports().open(incident);
    };
    REQUIRE(a.root->click("crash.notice.show"));
    a.root->frame(false);
    REQUIRE(a.root->find("crash.viewer"));
    CHECK(a.root->find("crash.viewer.headline")->valueText().find("Canary Verb by Acme") == 0);
    // Opening the viewer acknowledges nothing: the banner is still the user's to dismiss.
    auto notice = requireValue(diagnostics::lastRunNotice(dir, diagnostics::Role::Gui));
    CHECK(notice);
    // Asked for the older one by name, it shows that one.
    help.crashReports().open(kNoticeOne);
    a.root->frame(false);
    CHECK(a.root->find("crash.viewer.headline")->valueText().find("closed unexpectedly") !=
          std::string::npos);
    CHECK(a.root->find("crash.viewer.headline")->valueText().find("Canary") == std::string::npos);
}

TEST_CASE("the crash viewer over the app, in both themes (for review: SUPPLE_TEST_SNAPSHOTS)") {
    struct Look {
        int width, height;
        bool light;
        const char* name;
    };
    for (const Look look : {Look{1600, 1000, false, "crash-viewer-dark-1600x1000.png"},
                            Look{1280, 800, true, "crash-viewer-light-1280x800.png"}}) {
        App a(look.width, look.height);
        REQUIRE(a.ok);
        if (look.light) a.root->setTheme(ui::Theme::light());
        const auto dir = a.app->diagnosticsDir();
        REQUIRE(diagnostics::writeSampleUnreportedRun(kNoticeOne, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleReport(kNoticeTwo, dir, diagnostics::Role::Gui));
        REQUIRE(diagnostics::writeSampleCrash(kNoticeThree, "Canary Verb", "Acme", dir, {},
                                              diagnostics::Role::Gui));
        ageFile(dir / (std::string(kNoticeOne) + ".run"), 30);
        ageFile(dir / (std::string(kNoticeTwo) + ".json"), 6);
        REQUIRE(diagnostics::acknowledge(kNoticeOne, dir));
        NoticeShell s(a, true);
        gui::HelpActions help(*a.root, *a.actions, a.dialogs, a.post, gui::help::ownExecutable(),
                              dir);
        s.shell.showCrashReport = [&](const std::string& incident) {
            help.crashReports().open(incident);
        };
        // The window as the app builds it: the menu row first, then the transport, the banner
        // under it.
        const auto* chrome = a.root->find("chrome");
        const auto* transport = a.root->find("transport");
        const auto* banner = a.root->find("crash.notice");
        REQUIRE(chrome);
        REQUIRE(transport);
        REQUIRE(banner);
        CHECK(chrome->bounds().h > 0);
        CHECK(chrome->bounds().y < transport->bounds().y);
        CHECK(banner->bounds().y >= transport->bounds().bottom() - 1);
        a.snapshot(look.light ? "crash-banner-light-1280x800.png"
                              : "crash-banner-dark-1600x1000.png");
        REQUIRE(a.root->click("crash.notice.show"));
        a.root->frame(false);
        REQUIRE(a.root->click("crash.viewer.section.threads.toggle"));
        REQUIRE(a.root->click("crash.viewer.section.limits.toggle"));
        a.root->frame(false);
        a.snapshot(look.name);
    }
}

TEST_CASE("the crash viewer opened on a report that is gone says so and keeps the list") {
    App a;
    REQUIRE(a.ok);
    const auto dir = a.app->diagnosticsDir();
    REQUIRE(diagnostics::writeSampleReport(kNoticeTwo, dir, diagnostics::Role::Gui));
    gui::HelpActions help(*a.root, *a.actions, a.dialogs, a.post, gui::help::ownExecutable(), dir);
    help.crashReports().open(kNoticeOne);  // not there
    a.root->frame(false);
    REQUIRE(a.root->find("crash.viewer"));
    CHECK(a.root->find("crash.viewer.status")->valueText().find("no longer on this computer") !=
          std::string::npos);
    CHECK(a.root->find("crash.viewer.row.0"));
    a.root->closePopups();
    help.crashReports().open(kNoticeTwo);  // there: the intro line
    a.root->frame(false);
    CHECK(a.root->find("crash.viewer.status")->valueText().find("no longer") == std::string::npos);
}

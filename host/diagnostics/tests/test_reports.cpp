// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What an application is told about its earlier runs (supple/diagnostics/reports.h).
#include <doctest/doctest.h>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "supple/product.h"
#include "support.h"

using namespace supple;
using namespace supple::diagnostics;
using namespace supple::diagnostics::detail;
using namespace supple::diagnostics::detail::test;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {
using Ids = std::vector<std::string>;
const std::string kApp{product::kName};

ReportListing listed(const Root& root) { return requireValue(listReports(root.path)); }
const ReportSummary* find(const ReportListing& listing, unsigned id) {
    for (const auto& r : listing.reports)
        if (r.incident == incident(id)) return &r;
    return nullptr;
}
std::optional<RestartNotice> noticeFor(const Root& root, std::optional<Role> role = {}) {
    return requireValue(lastRunNotice(root.path, role));
}
std::vector<Suspect> suspectsOf(const Root& root) { return requireValue(suspects(root.path)); }

struct Plug {
    std::string name = "Canary", version = "1.2", id = "com.acme.canary";
    diagctx::BuildId build = test::build({0x01, 0x23});
    std::string level = "fault_in_image";
    diagctx::InstanceKind kind = diagctx::InstanceKind::Clap;
    diagctx::InstanceOrigin origin = diagctx::InstanceOrigin::Foreign;
};
// The report of a run whose crash points at `plug`, `hoursAgo` old.
void crashing(const Root& root, unsigned id, const Plug& plug, int hoursAgo,
              diagctx::RunRole role = diagctx::RunRole::Fixture) {
    auto record = run(id, role);
    auto& entry = addPlugin(*record, 4, plug.name);
    setText(entry, 2, plug.version);
    setText(entry, 3, plug.id);
    entry.build = plug.build;
    entry.kind = plug.kind;
    entry.origin = plug.origin;
    auto& crash = crashed(*record);
    crash.threadCount = 2;
    if (plug.level == "fault_in_image") crash.modules[0] = plug.build;
    if (plug.level == "active_token") inside(crash.threads[0], diagctx::Entry::Process, 4);
    if (plug.level == "concurrent_activity") inside(crash.threads[1], diagctx::Entry::Process, 4);
    leave(root, *record);
    REQUIRE(openFolder(root.path));
    age(root, id, std::chrono::hours(hoursAgo));
}
Plug other() {
    Plug plug;
    plug.id = "com.acme.other";
    plug.build = build({0xbb});
    return plug;
}
void bridgeDeath(const Root& root, unsigned id, int hoursAgo) {
    crashing(root, id, {}, hoursAgo, diagctx::RunRole::Bridge);
}
}  // namespace

TEST_CASE("an application with no diagnostics folder yet has nothing to say") {
    const auto missing =
        fs::temp_directory_path() / requireValue(newIncident()) / "none" / "diagnostics";
    const auto none = requireValue(listReports(missing));
    CHECK(none.reports.empty());
    CHECK(none.unreported.empty());
    CHECK(none.liveRuns == 0);
    CHECK_FALSE(requireValue(lastRunNotice(missing)));
    CHECK(requireValue(suspects(missing)).empty());
    CHECK_FALSE(fs::exists(missing));
}

TEST_CASE("a folder that is not the user's own is refused by every reader") {
#if !defined(_WIN32)
    Root root;
    report(root, 1);
    const fs::path link = root.path.parent_path() / "linked";
    fs::create_directory_symlink(root.path, link);
    CHECK_FALSE(listReports(link));
    CHECK_FALSE(readReport(incident(1), link));
    CHECK_FALSE(acknowledge(incident(1), link));
    CHECK_FALSE(settle(incident(1), link));
    CHECK_FALSE(deleteReport(incident(1), link));
    CHECK_FALSE(suspects(link));
    CHECK_FALSE(lastRunNotice(link));
#endif
}

TEST_CASE("a listing summarises each report, newest first, and reads one back unchanged") {
    Root root;
    for (unsigned id = 1; id <= 3; ++id) report(root, id);
    age(root, 1, 3h);
    age(root, 3, 2h);
    age(root, 2, 1h);
    const auto listing = listed(root);
    REQUIRE(listing.reports.size() == 3);
    CHECK(listing.reports[0].incident == incident(2));
    CHECK(listing.reports[1].incident == incident(3));
    CHECK(listing.reports[2].incident == incident(1));
    const auto& first = listing.reports[0];
    CHECK(first.kind == ReportKind::UnexpectedExit);
    CHECK(first.role == "fixture");
    CHECK_FALSE(first.acknowledged);
    CHECK(first.attribution == "unknown");
    CHECK_FALSE(first.culprit);
    CHECK(first.pluginCount == 0);
    CHECK(first.version == product::kVersion);
    CHECK(first.path == file(root, 2));
    CHECK(requireValue(readReport(incident(2), root.path)) == *readTextFile(file(root, 2)));
    for (const auto& name : {incident(9), "../" + incident(2), std::string("not an incident")}) {
        const auto refused = readReport(name, root.path);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().code == "diagnostics.no_report");
    }
}

TEST_CASE("a crash report names its plug-in, its vendor and its binary") {
    Root root;
    crashing(root, 1, {}, 1);
    const auto listing = listed(root);
    REQUIRE(listing.reports.size() == 1);
    const auto& r = listing.reports[0];
    CHECK(r.kind == ReportKind::Crash);
    CHECK(r.attribution == "fault_in_image");
    CHECK(r.pluginCount == 1);
    REQUIRE(r.culprit);
    CHECK(r.culprit->name == "Canary");
    CHECK(r.culprit->vendor == "Acme");
    CHECK(r.culprit->buildId == "0123");
    CHECK(r.culprit->pluginId == "com.acme.canary");
    CHECK(r.culprit->kind == "clap");
    CHECK(r.culprit->format == "clap");
    CHECK(r.culprit->origin == "foreign");
}

TEST_CASE("a report of a newer build is listed, never hidden or refused") {
    Root root;
    report(root, 1);
    rewrite(root, 1, [](json::Value& v) {
        v["kind"] = "from_the_future";
        v["future_field"] = true;
        v["attribution"]["confidence"] = "certain";
        v["threads"] = "elsewhere";
    });
    const auto listing = listed(root);
    CHECK(listing.ignored == 0);
    REQUIRE(listing.reports.size() == 1);
    CHECK(listing.reports[0].kind == ReportKind::Other);
    CHECK(listing.reports[0].attribution == "other");
    CHECK(readReport(incident(1), root.path));
    const auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::Report);
}

TEST_CASE("a file that is no report is counted and left alone") {
    Root root;
    REQUIRE(privatePublish(file(root, 7), "{\"not\":\"a report\"}"));
    const auto listing = listed(root);
    CHECK(listing.ignored == 1);
    CHECK(listing.reports.empty());
    CHECK_FALSE(readReport(incident(7), root.path));
    CHECK_FALSE(acknowledge(incident(7), root.path));
    CHECK_FALSE(settle(incident(7), root.path));
    CHECK_FALSE(deleteReport(incident(7), root.path));
    CHECK(requireValue(deleteAllReports(root.path)) == 0);
    CHECK(has(root, 7));
    CHECK_FALSE(noticeFor(root));
}

TEST_CASE("a report of an earlier build is read with everything it says") {
    Root root;
    REQUIRE(privatePublish(
        file(root, 1),
        R"({"architecture":"x86_64","attribution":{"confidence":"bridge_exit","plugin":0},)"
        R"("bridge":1,"bridges":[{"ended":{"code":11,"how":"signal"},"id":1,"instances":[0],)"
        R"("state":"ended"}],"build":{"commit":"abc","dirty":false,"version":"0.7.1"},)"
        R"("cause":0,"code":11,"commands":[],"complete":false,"dropped":{"bridges":0},)"
        R"("incident":")" +
            incident(1) +
            R"(","kind":"bridge_exit","native_fatal_status":false,)"
            R"("platform":"linux","plugins":[{"id":0,"kind":"clap","mode":"bridged",)"
            R"("name":"Old Verb","origin":"foreign","plugin_id":"com.old.verb","state":"active"}],)"
            R"("role":"gui","schema":"supple.crash-report/1.0","terminal_context":false,)"
            R"("threads":[],"unavailable":[]})"));
    const auto listing = listed(root);
    REQUIRE(listing.reports.size() == 1);
    CHECK(listing.reports[0].kind == ReportKind::BridgeExit);
    REQUIRE(listing.reports[0].culprit);
    CHECK(listing.reports[0].culprit->name == "Old Verb");
    CHECK_FALSE(noticeFor(root));
}

TEST_CASE("runs that are alive are counted, and nothing can be done to them") {
    Root root;
    auto live = requireValue(OpenRun::create(root.path, run(1)->header));
    const auto listing = listed(root);
    CHECK(listing.liveRuns == 1);
    CHECK(listing.reports.empty());
    CHECK_FALSE(readReport(incident(1), root.path));
    CHECK_FALSE(acknowledge(incident(1), root.path));
    CHECK_FALSE(settle(incident(1), root.path));
    CHECK_FALSE(deleteReport(incident(1), root.path));
    CHECK(requireValue(deleteAllReports(root.path)) == 0);
    CHECK_FALSE(noticeFor(root));
    CHECK(has(root, 1, ".run"));
    live.remove();
}

TEST_CASE("acknowledging records the sighting and changes nothing else") {
    Root root;
    report(root, 1);
    report(root, 2);
    leaveDamaged(root, 3);
    const auto before = *readTextFile(file(root, 1));
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(acknowledge(incident(1), root.path));  // idempotent
    REQUIRE(acknowledge(incident(3), root.path));
    CHECK_FALSE(acknowledge(incident(9), root.path));  // no such incident, no orphan file
    CHECK_FALSE(has(root, 9, ".ack"));
    CHECK(*readTextFile(file(root, 1)) == before);
    auto listing = listed(root);
    CHECK(find(listing, 1)->acknowledged);
    CHECK_FALSE(find(listing, 2)->acknowledged);
    REQUIRE(listing.unreported.size() == 1);
    CHECK(listing.unreported[0].acknowledged);
    // One that is not what this build writes does not count, and is replaced.
    REQUIRE(privatePublish(file(root, 2, ".ack"), "{\"schema\":\"supple.crash-ack/1.0\"}\n"));
    CHECK_FALSE(find(listed(root), 2)->acknowledged);
    REQUIRE(acknowledge(incident(2), root.path));
    CHECK(find(listed(root), 2)->acknowledged);
}

TEST_CASE("deleting an incident removes its report and its marks only") {
    Root root;
    report(root, 1);
    report(root, 2);
    leaveDamaged(root, 3);
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(settle(incident(1), root.path));
    REQUIRE(deleteReport(incident(1), root.path));
    for (const char* extension : {".json", ".ack", ".settled"})
        CHECK_FALSE(has(root, 1, extension));
    CHECK_FALSE(deleteReport(incident(1), root.path));  // gone: no such incident now
    REQUIRE(deleteReport(incident(3), root.path));
    CHECK_FALSE(has(root, 3, ".run"));
    CHECK_FALSE(deleteReport("../" + incident(2), root.path));
    CHECK(has(root, 2));
    leaveDamaged(root, 4);
    CHECK(requireValue(deleteAllReports(root.path)) == 2);
    CHECK(fs::is_empty(root.path));
}

TEST_CASE("a restart says nothing when there is nothing unacknowledged") {
    Root root;
    CHECK_FALSE(noticeFor(root));
    report(root, 1);
    leaveDamaged(root, 2);
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(acknowledge(incident(2), root.path));
    CHECK_FALSE(noticeFor(root));
}

TEST_CASE("a restart notice names the report, the plug-in it points at, or the missing report") {
    Root root;
    report(root, 1);
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::Report);
    CHECK(notice->incidents == Ids{incident(1)});
    CHECK(notice->earlier == 0);
    CHECK(notice->earlierNote.empty());
    CHECK(notice->plugin.empty());
    CHECK(notice->headline == kApp + " closed unexpectedly last time.");
    CHECK(notice->detail.find("not sent anywhere") != std::string::npos);
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(writeSampleCrash(incident(2), "Canary", "Acme", root.path));
    notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->plugin == "Canary");
    CHECK(notice->headline ==
          "Canary by Acme was running when " + kApp + " closed unexpectedly last time.");
    CHECK(notice->detail.find("cannot prove it was the cause") != std::string::npos);
    CHECK(noticeText(*notice) == notice->headline + " " + notice->detail);
    REQUIRE(acknowledge(incident(2), root.path));
    leaveDamaged(root, 3);
    notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::NoReport);
    CHECK(notice->headline.find("no crash report was written") != std::string::npos);
    CHECK(notice->incidents == Ids{incident(3)});
}

TEST_CASE("the newest incident leads, the earlier ones are counted, and dismissing covers all") {
    Root root;
    for (unsigned id = 1; id <= 6; ++id) {
        report(root, id);
        age(root, id, std::chrono::hours(20 - id));
    }
    leaveDamaged(root, 7);
    age(root, 7, 1h, ".run");
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::NoReport);
    CHECK(notice->incidents == Ids{incident(7), incident(6), incident(5), incident(4), incident(3),
                                   incident(2), incident(1)});
    CHECK(notice->earlier == 6);
    CHECK(notice->earlierNote == kApp + " also closed unexpectedly 6 times before that.");
    REQUIRE(acknowledgeNotice(*notice, root.path));
    CHECK_FALSE(noticeFor(root));
    for (unsigned id = 1; id <= 6; ++id) CHECK(has(root, id));  // nothing was deleted
    CHECK(has(root, 7, ".run"));
    report(root, 8);
    report(root, 9);
    age(root, 8, 30min);
    notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->earlierNote == kApp + " also closed unexpectedly once before that.");
}

TEST_CASE("a notice covers the incidents of its own role, and dismissing it touches no other") {
    Root root;
    report(root, 1, Role::Gui);
    report(root, 2, Role::Engine);
    leaveDamaged(root, 3, Role::Engine);
    leaveDamaged(root, 4, Role::Gui);
    age(root, 1, 9h);
    age(root, 2, 7h);
    age(root, 3, 5h, ".run");
    age(root, 4, 3h, ".run");
    // One whose role cannot be read is nobody's.
    REQUIRE(privatePublish(file(root, 5, ".run"), ""));
    const auto gui = noticeFor(root, Role::Gui);
    REQUIRE(gui);
    CHECK(gui->role == "gui");
    CHECK(gui->incidents == Ids{incident(4), incident(1)});
    CHECK(gui->headline.starts_with(kApp + " closed"));
    const auto engine = noticeFor(root, Role::Engine);
    REQUIRE(engine);
    CHECK(engine->incidents == Ids{incident(3), incident(2)});
    CHECK(engine->headline.starts_with(kApp + " engine closed"));
    CHECK(noticeFor(root)->incidents.size() == 5);
    REQUIRE(acknowledgeNotice(*gui, root.path));
    CHECK_FALSE(noticeFor(root, Role::Gui));
    CHECK(noticeFor(root, Role::Engine)->incidents == engine->incidents);
}

TEST_CASE("a bridge's death is listed as its own kind, and is not the application closing") {
    Root root;
    bridgeDeath(root, 1, 1);
    auto listing = listed(root);
    REQUIRE(listing.reports.size() == 1);
    CHECK(listing.reports[0].kind == ReportKind::BridgeExit);
    CHECK(listing.reports[0].role == "bridge");
    CHECK(listing.reports[0].attribution == "fault_in_image");
    CHECK(listing.reports[0].culprit->buildId == "0123");
    CHECK_FALSE(noticeFor(root));
    CHECK_FALSE(noticeFor(root, Role::Fixture));
    // Beside a real unexpected close it is neither the headline nor counted among the earlier
    // ones, and dismissing the notice leaves it alone.
    report(root, 2);
    age(root, 2, 5h);
    bridgeDeath(root, 3, 2);
    const auto notice = noticeFor(root, Role::Fixture);
    REQUIRE(notice);
    CHECK(notice->incidents == Ids{incident(2)});
    REQUIRE(acknowledgeNotice(*notice, root.path));
    CHECK_FALSE(has(root, 1, ".ack"));
    REQUIRE(acknowledge(incident(1), root.path));  // by name, like any other
    REQUIRE(deleteReport(incident(1), root.path));
}

// ---- Suspects -----------------------------------------------------------------------------

TEST_CASE("a report that points at a plug-in makes it a suspect, keyed on its build") {
    Root root;
    CHECK(suspectsOf(root).empty());
    crashing(root, 1, {}, 1);
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].format == "clap");
    CHECK(found[0].pluginId == "com.acme.canary");
    CHECK(found[0].buildId == "0123");
    CHECK(found[0].name == "Canary");
    CHECK(found[0].vendor == "Acme");
    CHECK(found[0].version == "1.2");
    CHECK(found[0].origin == "foreign");
    CHECK(found[0].attribution == "fault_in_image");
    CHECK(found[0].incidents == Ids{incident(1)});
    REQUIRE(found[0].incidentTimes.size() == 1);
    CHECK(found[0].incidentTimes[0] == found[0].newest);
}

TEST_CASE(
    "reports of one build are one suspect; the build, or without one the version, tells apart") {
    Root root;
    crashing(root, 1, {}, 3);
    crashing(root, 2, {}, 2);
    Plug rebuilt;
    rebuilt.build = build({0xaa});
    crashing(root, 3, rebuilt, 1);
    auto found = suspectsOf(root);
    REQUIRE(found.size() == 2);
    CHECK(found[0].buildId == "aa");  // the newest evidence first
    CHECK(found[0].incidents == Ids{incident(3)});
    CHECK(found[1].incidents == Ids{incident(2), incident(1)});
    REQUIRE(found[1].incidentTimes.size() == 2);
    CHECK(found[1].incidentTimes[0] == found[1].newest);
    CHECK(found[1].incidentTimes[0] > found[1].incidentTimes[1]);
    Root second;
    Plug token;
    token.build = {};
    token.level = "active_token";
    crashing(second, 1, token, 3);
    crashing(second, 2, token, 2);
    token.version = "1.3";
    crashing(second, 3, token, 1);
    found = suspectsOf(second);
    REQUIRE(found.size() == 2);
    CHECK(found[0].buildId.empty());
    CHECK(found[0].version == "1.3");
    CHECK(found[1].version == "1.2");
    CHECK(found[1].incidents.size() == 2);
    CHECK(found[1].attribution == "active_token");
    // The strongest level among a key's reports is the one reported.
    Root mixed;
    Plug seen;
    seen.level = "active_token";
    crashing(mixed, 1, {}, 2);
    crashing(mixed, 2, seen, 1);
    found = suspectsOf(mixed);
    REQUIRE(found.size() == 1);
    CHECK(found[0].attribution == "fault_in_image");
    REQUIRE(deleteReport(incident(1), mixed.path));
    CHECK(suspectsOf(mixed)[0].attribution == "active_token");
}

TEST_CASE("only a certain enough report that names a matchable plug-in yields a suspect") {
    Root root;
    for (const char* level : {"concurrent_activity", "unknown"}) {
        Plug plug;
        plug.level = level;
        crashing(root, 1, plug, 3);
        CAPTURE(level);
        CHECK(suspectsOf(root).empty());
        REQUIRE(deleteReport(incident(1), root.path));
    }
    Plug noId;
    noId.id = "";  // nothing to match a project's plug-in to
    crashing(root, 1, noId, 3);
    report(root, 2);
    CHECK(suspectsOf(root).empty());
    REQUIRE(deleteAllReports(root.path));
    Plug vst;
    vst.kind = diagctx::InstanceKind::Vst3;
    vst.level = "active_token";
    vst.build = {};
    vst.origin = diagctx::InstanceOrigin::Stock;
    crashing(root, 1, vst, 3);
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].format == "vst3");
    CHECK(found[0].origin == "stock");
}

TEST_CASE("the window is the newest three reports, acknowledged or not, and it slides") {
    Root root;
    crashing(root, 1, {}, 40);
    crashing(root, 2, other(), 38);
    report(root, 3);  // names nobody, and still counts toward the three
    age(root, 3, 37h);
    CHECK(suspectsOf(root).size() == 2);
    REQUIRE(acknowledge(incident(1), root.path));
    CHECK(suspectsOf(root).size() == 2);
    // What is no report, and what a bridge left, take no place in it.
    REQUIRE(privatePublish(file(root, 50), "not json"));
    for (unsigned id = 60; id < 65; ++id) bridgeDeath(root, id, static_cast<int>(70 - id));
    CHECK(suspectsOf(root).size() == 2);
    crashing(root, 4, other(), 1);
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.other");
    CHECK(has(root, 1));
}

TEST_CASE("a bridged plug-in that died makes no suspect, however certain its report") {
    Root root;
    bridgeDeath(root, 1, 1);
    CHECK(listed(root).reports[0].attribution == "fault_in_image");
    CHECK(suspectsOf(root).empty());
}

TEST_CASE("settling resolves a suspicion without touching the report or the acknowledgement") {
    Root root;
    crashing(root, 1, {}, 3);
    crashing(root, 2, {}, 2);
    crashing(root, 3, other(), 1);
    const auto text = *readTextFile(file(root, 1));
    const auto before = suspectsOf(root);
    REQUIRE(before.size() == 2);
    REQUIRE(before[1].incidents.size() == 2);
    REQUIRE(settle(before[1], root.path));
    REQUIRE(settle(before[1], root.path));  // idempotent
    CHECK(has(root, 1, ".settled"));
    CHECK(has(root, 2, ".settled"));
    CHECK_FALSE(has(root, 3, ".settled"));
    CHECK_FALSE(has(root, 1, ".ack"));
    CHECK(*readTextFile(file(root, 1)) == text);
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.other");
    // A settled report keeps its place in the window: an older one does not slide back in.
    crashing(root, 9, other(), 100);
    CHECK(suspectsOf(root)[0].incidents == Ids{incident(3)});
    // One that is not what this build writes does not count, and is replaced.
    REQUIRE(privatePublish(file(root, 3, ".settled"), "{}"));
    CHECK(suspectsOf(root).size() == 1);
    REQUIRE(settle(incident(3), root.path));
    CHECK(suspectsOf(root).empty());
}

TEST_CASE("only a report can be settled") {
    Root root;
    leaveDamaged(root, 3);
    CHECK_FALSE(settle(incident(3), root.path));
    CHECK_FALSE(settle(incident(9), root.path));
    CHECK_FALSE(settle("not an incident", root.path));
    CHECK(count(root, ".settled") == 0);
}

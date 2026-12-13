// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <algorithm>
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#endif
#include <chrono>
#include <fstream>
#include <limits>
#include "supple/diagnostics/reports.h"
#include "supple/product.h"
#include "support.h"
using namespace supple;
using namespace supple::diagnostics;
using namespace supple::diagnostics::detail;
using namespace supple::diagnostics::detail::test;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace {
// A report of the kind the supervisor writes when it saw no terminal packet.
void report(const Root& root, unsigned id, const Inventory* inventory = nullptr,
            const TraceSnapshot* trace = nullptr) {
    REQUIRE(publishReport(root.path, boot(id), nullptr, 31, false, trace, inventory));
}
// A report text of a build that knows more: `edit` changes the parsed report, which is written
// back under the same name.
void rewrite(const Root& root, unsigned id, const std::function<void(json::Value&)>& edit) {
    auto value = readJson(file(root, id));
    edit(value);
    republish(file(root, id), value);
}
// A run that ended without anyone removing its marker: created, then its holder gone.
void staleMarker(const Root& root, unsigned id) {
    auto handle = createMarker(root.path, boot(id));
    REQUIRE(handle);
    releaseMarker(*handle);
}
TraceSnapshot faultIn(const std::string& moduleId) {
    TraceSnapshot trace;
    trace.table = TableState::Read;
    trace.modules.resize(1);
    trace.modules[0].id = moduleId;
    trace.regions = {{0x5000, 0x6000, 0}};
    trace.threads.resize(1);
    trace.threads[0].role = detail::Role::Fault;
    trace.threads[0].missing = Missing::None;
    Frame frame;
    frame.module = 0;
    trace.threads[0].walk.frames.push_back(frame);
    return trace;
}
// An active plug-in by Acme whose binary holds `image`.
Packet plugin(std::uint32_t cell, std::uint64_t image, std::string_view pluginName) {
    auto p = add(cell, 0, diagctx::InstanceState::Active, pluginName);
    p.instance.image = image;
    return p;
}
ReportListing listed(const Root& root) {
    auto listing = listReports(root.path);
    REQUIRE(listing);
    return std::move(*listing);
}
// The notice the next start would show, for every role or for `role`'s incidents only.
std::optional<RestartNotice> noticeFor(const Root& root,
                                       std::optional<diagnostics::Role> role = {}) {
    auto notice = lastRunNotice(root.path, role);
    REQUIRE(notice);
    return *notice;
}
const ReportSummary* find(const ReportListing& listing, unsigned id) {
    for (const auto& r : listing.reports)
        if (r.incident == incident(id)) return &r;
    return nullptr;
}
}  // namespace
TEST_CASE("an application with no diagnostics folder yet has an empty listing") {
    const auto missing = fs::temp_directory_path() / *incidentId() / "none" / "diagnostics";
    const auto none = listReports(missing);
    REQUIRE(none);
    CHECK(none->reports.empty());
    CHECK(none->unreported.empty());
    CHECK(none->liveRuns == 0);
}
TEST_CASE("a listing summarises each report, newest first, and reads one back unchanged") {
    Root root;
    report(root, 1);
    report(root, 2);
    report(root, 3);
    age(root, 1, 3h);
    age(root, 3, 2h);
    age(root, 2, 1h);
    auto listing = listed(root);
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
    CHECK_FALSE(first.version.empty());
    CHECK(first.path == file(root, 2));
    auto text = readReport(incident(2), root.path);
    REQUIRE(text);
    CHECK(*text == *readTextFile(file(root, 2)));
    CHECK_FALSE(readReport(incident(9), root.path));
    CHECK_FALSE(readReport("../" + incident(2), root.path));
    CHECK_FALSE(readReport("not an incident", root.path));
}
TEST_CASE("a crash report names its plug-in, its vendor and its binary") {
    Root root;
    Inventory inventory;
    REQUIRE(inventory.apply(plugin(4, 0x5100, "Canary")));
    const auto trace = faultIn("0123456789abcdef");
    report(root, 1, &inventory, &trace);
    auto listing = listed(root);
    REQUIRE(listing.reports.size() == 1);
    const auto& r = listing.reports[0];
    CHECK(r.attribution == "fault_in_image");
    REQUIRE(r.culprit);
    CHECK(r.culprit->name == "Canary");
    CHECK(r.culprit->vendor == "Acme");
    CHECK(r.culprit->buildId == "0123456789abcdef");
    CHECK(r.pluginCount == 1);
}
TEST_CASE("a report of a newer build is listed, never hidden or refused") {
    Root root;
    report(root, 1);
    report(root, 2);
    report(root, 3);
    // A kind and a top-level field this build does not know.
    rewrite(root, 1, [](json::Value& v) {
        v["kind"] = "from_the_future";
        v["bridges_of_the_future"] = json::Value::array();
    });
    // An attribution level it does not know.
    rewrite(root, 2, [](json::Value& v) {
        v["attribution"]["confidence"] = "from_the_future";
        v["attribution"]["plugin"] = json::Value();
    });
    auto listing = listed(root);
    CHECK(listing.ignored == 0);
    REQUIRE(listing.reports.size() == 3);
    CHECK(find(listing, 1)->kind == ReportKind::Other);
    CHECK(find(listing, 2)->attribution == "other");
    CHECK(find(listing, 3)->kind == ReportKind::UnexpectedExit);
    CHECK(readReport(incident(1), root.path));
}
TEST_CASE("a damaged report is counted and left alone; its known parts must hold") {
    Root root;
    report(root, 1);
    report(root, 2);
    report(root, 3);
    report(root, 4);
    rewrite(root, 1, [](json::Value& v) { v["role"] = "toaster"; });            // a closed set
    rewrite(root, 2, [](json::Value& v) { v["threads"] = json::Value(7LL); });  // a nested shape
    rewrite(root, 3, [](json::Value& v) { v["incident"] = incident(9); });      // not its name
    REQUIRE(privatePublish(root.path / "00000000000000000000000000000099.json", "{not json"));
    REQUIRE(privatePublish(root.path / "notes.json", "{}"));  // not a report's name: not counted
    auto listing = listed(root);
    CHECK(listing.reports.size() == 1);
    CHECK(listing.ignored == 4);
    CHECK_FALSE(readReport(incident(1), root.path));
    CHECK_FALSE(acknowledge(incident(1), root.path));
    CHECK(fs::exists(file(root, 1)));
}
TEST_CASE("a report counts only once its run is over, in the order the product publishes") {
    Root root;
    // The worker makes its marker; the supervisor took its own hold before the worker started.
    auto hold = createPublishHold(root.path, boot(1));
    REQUIRE(hold);
    auto handle = createMarker(root.path, boot(1));
    REQUIRE(handle);
    releaseMarker(*handle);  // the worker dies: its marker is free, the supervisor is publishing

    SUBCASE("before the report exists, the run is live, not one that wrote nothing (F1)") {
        auto listing = listed(root);
        CHECK(listing.liveRuns == 1);
        CHECK(listing.unreported.empty());
        CHECK_FALSE(noticeFor(root));  // nothing to say yet, certainly not "no report"
        // A Dismiss or crash.acknowledge now is refused, so the report does not arrive
        // acknowledged; and a deletion does not take the marker from under the supervisor.
        CHECK_FALSE(acknowledge(incident(1), root.path));
        CHECK_FALSE(deleteReport(incident(1), root.path));
        auto cleared = deleteAllReports(root.path);
        REQUIRE(cleared);
        CHECK(*cleared == 0);
        CHECK(fs::exists(file(root, 1, ".run")));
        CHECK(fs::exists(file(root, 1, ".pub")));
    }
    SUBCASE("the report is published while the hold is still there") {
        report(root, 1);
        auto listing = listed(root);
        CHECK(listing.reports.empty());
        CHECK(listing.pending == 1);
        CHECK(listing.liveRuns == 1);
        CHECK(listing.unreported.empty());
        CHECK_FALSE(readReport(incident(1), root.path));
        CHECK_FALSE(acknowledge(incident(1), root.path));
        CHECK_FALSE(settle(incident(1), root.path));
        CHECK_FALSE(deleteReport(incident(1), root.path));
        CHECK_FALSE(noticeFor(root));
        auto found = suspects(root.path);
        REQUIRE(found);
        CHECK(found->empty());
        // The supervisor finishes: it removes the worker's marker, then its own hold.
        removeMarker(root.path, boot(1));
        removePublishHold(root.path, boot(1), *hold);
        hold = Result<std::intptr_t>(std::intptr_t{-1});
        listing = listed(root);
        CHECK(listing.reports.size() == 1);
        CHECK(listing.pending == 0);
        CHECK(listing.liveRuns == 0);
        CHECK(listing.unreported.empty());
        CHECK(readReport(incident(1), root.path));
        CHECK_FALSE(fs::exists(file(root, 1, ".pub")));
    }
    SUBCASE("a supervisor that died holds nothing: the run left no report") {
        releaseMarker(*hold);  // dead, with the files still there
        auto listing = listed(root);
        CHECK(listing.liveRuns == 0);
        REQUIRE(listing.unreported.size() == 1);
        CHECK(listing.unreported[0].incident == incident(1));
        CHECK(deleteReport(incident(1), root.path));
        CHECK_FALSE(fs::exists(file(root, 1, ".run")));
        CHECK_FALSE(fs::exists(file(root, 1, ".pub")));  // nothing left of it
        hold = Result<std::intptr_t>(std::intptr_t{-1});
    }
    SUBCASE("a hold with no marker, its supervisor gone, is cleaned up at the next start") {
        releaseMarker(*hold);
        hold = Result<std::intptr_t>(std::intptr_t{-1});
        REQUIRE(privateRemove(file(root, 1, ".run")));
        REQUIRE(fs::exists(file(root, 1, ".pub")));
        auto next = createMarker(root.path, boot(2));  // a later run starts
        REQUIRE(next);
        CHECK_FALSE(fs::exists(file(root, 1, ".pub")));
        releaseMarker(*next);
    }
    if (hold && *hold >= 0) removePublishHold(root.path, boot(1), *hold);
}
TEST_CASE("a report counts once its run's marker is gone, or released when no one else holds") {
    Root root;
    auto handle = createMarker(root.path, boot(1));
    REQUIRE(handle);
    report(root, 1);  // the marker is still held (no supervisor hold: one that could not be made)
    auto listing = listed(root);
    CHECK(listing.reports.empty());
    CHECK(listing.pending == 1);
    releaseMarker(*handle);  // the holder lets go, the marker is still there
    listing = listed(root);
    CHECK(listing.reports.size() == 1);
    CHECK(listing.pending == 0);
    CHECK(listing.unreported.empty());  // it has a report
    // Or the marker is gone.
    report(root, 2);
    removeMarker(root.path, boot(1));
    listing = listed(root);
    CHECK(listing.reports.size() == 2);
}
TEST_CASE("a marker with no holder and no report is an unreported run; a held one is live") {
    Root root;
    staleMarker(root, 1);
    auto live = createMarker(root.path, boot(2));
    REQUIRE(live);
    auto listing = listed(root);
    CHECK(listing.liveRuns == 1);
    REQUIRE(listing.unreported.size() == 1);
    CHECK(listing.unreported[0].incident == incident(1));
    CHECK(listing.unreported[0].role == "fixture");
    CHECK_FALSE(listing.unreported[0].acknowledged);
    CHECK(listing.reports.empty());
    releaseMarker(*live);
    listing = listed(root);
    CHECK(listing.liveRuns == 0);
    CHECK(listing.unreported.size() == 2);
}
TEST_CASE("unreported runs are listed newest first by the time read once, ties by incident") {
    Root root;
    for (unsigned id : {1, 2, 3, 4}) staleMarker(root, id);
    const auto now = fs::file_time_type::clock::now();
    fs::last_write_time(file(root, 1, ".run"), now - std::chrono::hours(3));
    fs::last_write_time(file(root, 2, ".run"), now - std::chrono::hours(1));
    fs::last_write_time(file(root, 3, ".run"), now - std::chrono::hours(2));
    fs::last_write_time(file(root, 4, ".run"), now - std::chrono::hours(2));
    auto listing = listed(root);
    REQUIRE(listing.unreported.size() == 4);
    std::vector<std::string> order;
    for (const auto& run : listing.unreported) order.push_back(run.incident);
    CHECK(order == std::vector<std::string>{incident(2), incident(4), incident(3), incident(1)});
    for (std::size_t i = 1; i < listing.unreported.size(); ++i)
        CHECK(listing.unreported[i - 1].started >= listing.unreported[i].started);
}
TEST_CASE("a marker still being created is live, however its lock looks") {
    Root root;
    // The creator takes its lock before it writes: an empty marker is one being created.
    {
        std::ofstream(file(root, 1, ".run"));
    }
    auto listing = listed(root);
    CHECK(listing.liveRuns == 1);
    CHECK(listing.unreported.empty());
}
namespace {
// A marker left empty by a creator that failed between creating it and its first write, as the
// product would leave it: made by createMarker, so that it is private to the user (on Windows,
// the owner-only access list that deleting requires; a file made by a plain stream has the
// folder's, which the product refuses to remove), then emptied once nobody holds it.
void emptyMarker(const Root& root, unsigned id) {
    auto handle = createMarker(root.path, boot(id));
    REQUIRE(handle);
    releaseMarker(*handle);
    std::error_code ec;
    fs::resize_file(file(root, id, ".run"), 0, ec);
    REQUIRE_FALSE(ec);
}
}  // namespace
TEST_CASE("an empty marker dated in the future is judged by its lock, not taken as young") {
    // The clock was set back after a creation failed: the empty file's time is ahead of now. It
    // is no younger than any other empty marker, so it must not read as held until the clock
    // catches up.
    Root root;
    emptyMarker(root, 1);
    age(root, 1, -2h, ".run");  // ahead of the clock
    auto listing = listed(root);
    CHECK(listing.liveRuns == 0);
    REQUIRE(listing.unreported.size() == 1);
    // A creator that really holds the lock is held, whatever the time says.
    auto live = createMarker(root.path, boot(2));
    REQUIRE(live);
    age(root, 2, -2h, ".run");  // ahead of the clock
    listing = listed(root);
    CHECK(listing.liveRuns == 1);
    releaseMarker(*live);
}
TEST_CASE("an empty marker stamped just ahead of the clock is still one being created") {
    // A file system may stamp a file with a finer clock than the one the product reads for "now"
    // (multigrain timestamps): a marker created at the end of a second can carry the next
    // second's time while the coarse clock still shows the old one. No clock granularity decides:
    // a time up to a second ahead is young.
    Root root;
    emptyMarker(root, 1);
    // Stamped with the start of the next whole second: always ahead of the clock by under a
    // second, and in a later second than the one the coarse clock shows now.
    namespace chrono = std::chrono;
    const auto system = chrono::system_clock::now();
    const auto nextSecond = chrono::floor<chrono::seconds>(system) + chrono::seconds(1) - system;
    fs::last_write_time(file(root, 1, ".run"),
                        fs::file_time_type::clock::now() +
                            chrono::duration_cast<fs::file_time_type::duration>(nextSecond));
    auto listing = listed(root);
    CHECK(listing.liveRuns == 1);
    CHECK(listing.unreported.empty());
}
TEST_CASE("whether an empty marker is young depends on the two times, not on a clock's grain") {
    constexpr std::int64_t second = 1'000'000'000;
    const std::int64_t now = 1'700'000'000 * second + 999'000'000;
    CHECK(markerIsYoung(now, now));
    CHECK(markerIsYoung(now - 59 * second, now));
    CHECK_FALSE(markerIsYoung(now - 60 * second, now));
    CHECK_FALSE(markerIsYoung(now - 5 * 60 * second, now));
    // Ahead of the clock by less than a second: the file system's finer clock, young.
    CHECK(markerIsYoung(now + 1, now));
    CHECK(markerIsYoung(now + second / 2, now));
    CHECK(markerIsYoung(now + second, now));
    // Further ahead: the clock was set back, which is not young.
    CHECK_FALSE(markerIsYoung(now + second + 1, now));
    CHECK_FALSE(markerIsYoung(now + 2 * 3600 * second, now));
    // The ends of the range saturate: they are neither young nor wrapped into young.
    constexpr auto least = std::numeric_limits<std::int64_t>::min();
    constexpr auto most = std::numeric_limits<std::int64_t>::max();
    CHECK_FALSE(markerIsYoung(least, now));
    CHECK_FALSE(markerIsYoung(most, now));
    CHECK_FALSE(markerIsYoung(least, most));
    CHECK_FALSE(markerIsYoung(most, least));
    CHECK(markerIsYoung(most, most));
    CHECK(markerIsYoung(least, least));
}
#if !defined(_WIN32)
TEST_CASE("an empty marker dated beyond the nanosecond range is not young, and does not wrap") {
    // A modification time whose seconds do not fit in nanoseconds (set by hand: utimensat takes
    // any 64-bit value a file system holds) must saturate, not overflow into a young marker.
    Root root;
    emptyMarker(root, 1);
    const auto marker = file(root, 1, ".run");
    for (const long long seconds : {1LL << 62, -(1LL << 62), 9'223'372'037LL, -9'223'372'037LL}) {
        timespec stamp[2] = {{seconds, 0}, {seconds, 0}};
        if (::utimensat(AT_FDCWD, marker.c_str(), stamp, 0) != 0) continue;  // not held here
        auto listing = listed(root);
        CHECK(listing.liveRuns == 0);
        CHECK(listing.unreported.size() == 1);
    }
}
#endif
TEST_CASE("seconds and nanoseconds convert to Unix nanoseconds, saturating at the ends") {
    constexpr auto least = std::numeric_limits<std::int64_t>::min();
    constexpr auto most = std::numeric_limits<std::int64_t>::max();
    CHECK(unixNanoseconds(0, 0) == 0);
    CHECK(unixNanoseconds(1, 5) == 1'000'000'005);
    CHECK(unixNanoseconds(-1, 0) == -1'000'000'000);
    CHECK(unixNanoseconds(-1, 999'999'999) == -1);
    // The last whole second that fits, with and without a part that would overflow it.
    CHECK(unixNanoseconds(9'223'372'036, 0) == 9'223'372'036'000'000'000);
    CHECK(unixNanoseconds(9'223'372'036, 854'775'807) == most);
    CHECK(unixNanoseconds(9'223'372'036, 999'999'999) == most);
    CHECK(unixNanoseconds(9'223'372'037, 0) == most);
    CHECK(unixNanoseconds(-9'223'372'036, 0) == -9'223'372'036'000'000'000);
    CHECK(unixNanoseconds(-9'223'372'037, 0) == least);
    CHECK(unixNanoseconds(std::numeric_limits<std::int64_t>::max(), 0) == most);
    CHECK(unixNanoseconds(std::numeric_limits<std::int64_t>::min(), 999'999'999) == least);
}
TEST_CASE("a file time converts to Unix nanoseconds, saturating at the ends of the range") {
    constexpr std::uint64_t epoch = 116'444'736'000'000'000ULL;  // 1970 in 1601's 100 ns ticks
    CHECK(unixNanosecondsOfFileTime(epoch) == 0);
    CHECK(unixNanosecondsOfFileTime(epoch + 10'000'000) == 1'000'000'000);
    CHECK(unixNanosecondsOfFileTime(epoch - 10'000'000) == -1'000'000'000);
    CHECK(unixNanosecondsOfFileTime(0) == std::numeric_limits<std::int64_t>::min());
    CHECK(unixNanosecondsOfFileTime(~std::uint64_t{0}) == std::numeric_limits<std::int64_t>::max());
    // The last tick that fits, and the first that does not.
    constexpr std::uint64_t fits = std::numeric_limits<std::int64_t>::max() / 100;
    CHECK(unixNanosecondsOfFileTime(epoch + fits) == static_cast<std::int64_t>(fits * 100));
    CHECK(unixNanosecondsOfFileTime(epoch + fits + 1) == std::numeric_limits<std::int64_t>::max());
    CHECK(unixNanosecondsOfFileTime(epoch - fits) == -static_cast<std::int64_t>(fits * 100));
    CHECK(unixNanosecondsOfFileTime(epoch - fits - 1) == std::numeric_limits<std::int64_t>::min());
}
TEST_CASE("an empty marker that stays empty is a run that ended, not one being created") {
    // A marker is empty for the instant between its creation and its first write. One left empty
    // (the creator failed in between) must not read as held for ever: it could never be listed,
    // deleted or pruned.
    Root root;
    emptyMarker(root, 1);
    age(root, 1, 5min, ".run");
    auto listing = listed(root);
    CHECK(listing.liveRuns == 0);
    REQUIRE(listing.unreported.size() == 1);
    CHECK(listing.unreported[0].incident == incident(1));
    CHECK(deleteReport(incident(1), root.path));
    CHECK_FALSE(fs::exists(file(root, 1, ".run")));
    // Held for real, however old: a creator that stalled still holds its lock.
    auto live = createMarker(root.path, boot(2));
    REQUIRE(live);
    age(root, 2, 5min, ".run");
    listing = listed(root);
    CHECK(listing.liveRuns == 1);
    releaseMarker(*live);
}
TEST_CASE("acknowledging records the sighting and changes nothing else") {
    Root root;
    report(root, 1);
    report(root, 2);
    staleMarker(root, 3);
    const auto before = *readTextFile(file(root, 1));
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(acknowledge(incident(1), root.path));  // idempotent
    REQUIRE(acknowledge(incident(3), root.path));
    CHECK_FALSE(acknowledge(incident(9), root.path));  // no such incident, no orphan file
    CHECK_FALSE(fs::exists(file(root, 9, ".ack")));
    CHECK(*readTextFile(file(root, 1)) == before);
    auto listing = listed(root);
    CHECK(find(listing, 1)->acknowledged);
    CHECK_FALSE(find(listing, 2)->acknowledged);
    REQUIRE(listing.unreported.size() == 1);
    CHECK(listing.unreported[0].acknowledged);
    // An acknowledgement that is not the one this build writes does not count.
    REQUIRE(privatePublish(file(root, 2, ".ack"), "{\"schema\":\"supple.crash-ack/1.0\"}\n"));
    REQUIRE(privatePublish(file(root, 4, ".ack"), "stray"));
    listing = listed(root);
    CHECK_FALSE(find(listing, 2)->acknowledged);
    // Acknowledging replaces such a file (the only way it is replaced on Windows, where
    // publishing never overwrites): the incident is acknowledged afterwards.
    REQUIRE(acknowledge(incident(2), root.path));
    listing = listed(root);
    CHECK(find(listing, 2)->acknowledged);
}
TEST_CASE(
    "retention removes a report's acknowledgement with it, and keeps one whose report stays") {
    Root root;
    report(root, 0);
    REQUIRE(acknowledge(incident(0), root.path));
    age(root, 0, 48h);
    report(root, 1);
    REQUIRE(acknowledge(incident(1), root.path));
    for (unsigned i = 2; i < 21; ++i) report(root, i);  // one too many: the oldest, 0, goes
    CHECK_FALSE(fs::exists(file(root, 0)));
    CHECK_FALSE(fs::exists(file(root, 0, ".ack")));
    CHECK(fs::exists(file(root, 1)));
    CHECK(fs::exists(file(root, 1, ".ack")));
}
TEST_CASE("a folder that is not the user's own is refused") {
#if !defined(_WIN32)
    Root root;
    fs::path link = root.path.parent_path() / "linked";
    fs::create_directory_symlink(root.path, link);
    CHECK_FALSE(listReports(link));
    CHECK_FALSE(readReport(incident(1), link));
    CHECK_FALSE(acknowledge(incident(1), link));
#endif
}
TEST_CASE("deleting an incident removes its report, acknowledgement and idle marker only") {
    Root root;
    report(root, 1);
    report(root, 2);
    staleMarker(root, 1);  // a run that left both
    staleMarker(root, 3);
    auto live = createMarker(root.path, boot(4));
    REQUIRE(live);
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(deleteReport(incident(1), root.path));
    CHECK_FALSE(fs::exists(file(root, 1)));
    CHECK_FALSE(fs::exists(file(root, 1, ".ack")));
    CHECK_FALSE(fs::exists(file(root, 1, ".run")));
    CHECK(fs::exists(file(root, 2)));
    CHECK_FALSE(deleteReport(incident(1), root.path));  // gone: no such incident now
    REQUIRE(deleteReport(incident(3), root.path));      // an unreported run
    CHECK_FALSE(fs::exists(file(root, 3, ".run")));
    CHECK_FALSE(deleteReport(incident(4), root.path));  // live
    CHECK(fs::exists(file(root, 4, ".run")));
    CHECK_FALSE(deleteReport(incident(9), root.path));
    CHECK_FALSE(deleteReport("../" + incident(2), root.path));
    CHECK(fs::exists(file(root, 2)));
    releaseMarker(*live);
}
TEST_CASE("deleting a report file this build cannot read removes nothing, whatever its marker") {
    // A newer build's report this one cannot validate, whose run ended and left its marker (a
    // crash during teardown leaves it): not this build's to remove (P11, review 38b F3).
    Root root;
    staleMarker(root, 7);
    REQUIRE(privatePublish(file(root, 7), "{\"not\":\"a report\"}"));
    auto listing = listed(root);
    CHECK(listing.ignored == 1);
    CHECK(listing.unreported.empty());
    CHECK_FALSE(deleteReport(incident(7), root.path));
    CHECK(fs::exists(file(root, 7)));
    CHECK(fs::exists(file(root, 7, ".run")));
    auto cleared = deleteAllReports(root.path);
    REQUIRE(cleared);
    CHECK(*cleared == 0);
    CHECK(fs::exists(file(root, 7)));
    // The dismissal of an unreported run, with no report file at all, still works.
    staleMarker(root, 8);
    CHECK(deleteReport(incident(8), root.path));
    CHECK_FALSE(fs::exists(file(root, 8, ".run")));
}
TEST_CASE("deleting all leaves live runs, reports in the making and files it cannot read") {
    Root root;
    report(root, 1);
    report(root, 2);
    REQUIRE(acknowledge(incident(2), root.path));
    staleMarker(root, 3);
    auto live = createMarker(root.path, boot(4));
    REQUIRE(live);
    auto making = createMarker(root.path, boot(5));
    REQUIRE(making);
    report(root, 5);
    rewrite(root, 1, [](json::Value& v) { v["role"] = "toaster"; });  // damaged: not ours to delete
    report(root, 6);
    auto removed = deleteAllReports(root.path);
    REQUIRE(removed);
    CHECK(*removed == 3);  // 2, 3 and 6
    CHECK(fs::exists(file(root, 1)));
    CHECK_FALSE(fs::exists(file(root, 2)));
    CHECK_FALSE(fs::exists(file(root, 2, ".ack")));
    CHECK_FALSE(fs::exists(file(root, 3, ".run")));
    CHECK(fs::exists(file(root, 4, ".run")));
    CHECK(fs::exists(file(root, 5)));
    CHECK_FALSE(fs::exists(file(root, 6)));
    releaseMarker(*live);
    releaseMarker(*making);
}
TEST_CASE("a restart says nothing when there is nothing unacknowledged") {
    Root root;
    CHECK_FALSE(noticeFor(root));
    report(root, 1);
    REQUIRE(acknowledge(incident(1), root.path));
    staleMarker(root, 2);
    REQUIRE(acknowledge(incident(2), root.path));
    auto live = createMarker(root.path, boot(3));  // this run: not an ended one
    REQUIRE(live);
    CHECK_FALSE(noticeFor(root));
    releaseMarker(*live);
}
TEST_CASE("a restart notice names the report, the plug-in it points at, or the missing report") {
    Root root;
    report(root, 1);
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::Report);
    CHECK(notice->incidents == std::vector<std::string>{incident(1)});
    CHECK(notice->earlier == 0);
    CHECK(notice->plugin.empty());
    CHECK(notice->headline.find("closed unexpectedly") != std::string::npos);
    CHECK(notice->headline.find("last time") != std::string::npos);
    CHECK(notice->detail.find("not sent anywhere") != std::string::npos);
    // The product's own name, whatever it is called.
    CHECK(notice->headline.starts_with(std::string(product::kName)));
    REQUIRE(acknowledge(incident(1), root.path));
    // A crash inside a plug-in's binary names it.
    REQUIRE(writeSampleCrash(incident(2), "Canary", "Acme", root.path));
    notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->plugin == "Canary");
    CHECK(notice->headline.find("Canary by Acme was running when") == 0);
    CHECK(notice->detail.find(
              "The report points at that plug-in but cannot prove it was the cause.") !=
          std::string::npos);
    CHECK(noticeText(*notice).find(notice->headline) == 0);
    REQUIRE(acknowledge(incident(2), root.path));
    // A run that left no report says so.
    staleMarker(root, 3);
    notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::NoReport);
    CHECK(notice->headline.find("no crash report was written") != std::string::npos);
    CHECK(notice->incidents == std::vector<std::string>{incident(3)});
}
TEST_CASE("the newest incident leads, the earlier ones are counted, and dismissing covers all") {
    Root root;
    report(root, 1);
    report(root, 2);
    staleMarker(root, 3);
    age(root, 1, 5h);
    age(root, 2, 3h);
    age(root, 3, 1h, ".run");
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::NoReport);  // the run without a report is newest
    CHECK(notice->incidents == std::vector<std::string>{incident(3), incident(2), incident(1)});
    CHECK(notice->earlier == 2);
    CHECK(notice->earlierNote.find(std::string(product::kName) +
                                   " also closed unexpectedly 2 times before that.") !=
          std::string::npos);
    REQUIRE(acknowledgeNotice(*notice, root.path));
    CHECK_FALSE(noticeFor(root));
    CHECK(fs::exists(file(root, 3, ".ack")));  // the run that left no report too, for good
    // Nothing was deleted or changed by it.
    CHECK(fs::exists(file(root, 1)));
    CHECK(fs::exists(file(root, 3, ".run")));
    // One earlier reads in the singular.
    report(root, 4);
    report(root, 5);
    age(root, 4, 2h);
    notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->earlier == 1);
    CHECK(notice->earlierNote.find(std::string(product::kName) +
                                   " also closed unexpectedly once before that.") !=
          std::string::npos);
}
TEST_CASE("an unexpected report a newer build wrote still counts for the notice") {
    Root root;
    report(root, 1);
    rewrite(root, 1, [](json::Value& v) { v["kind"] = "from_the_future"; });
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->kind == RestartNotice::Kind::Report);
}

TEST_CASE("the notice reads the newest three reports and counts the rest by name") {
    Root root;
    for (unsigned id = 1; id <= 6; ++id) {
        report(root, id);
        age(root, id, std::chrono::hours(10 - id));  // 6 is the newest
    }
    // The three older ones are not valid reports: if the notice parsed them it would drop them.
    for (unsigned id = 1; id <= 3; ++id) {
        REQUIRE(privateRemove(file(root, id)));
        REQUIRE(privatePublish(file(root, id), "not json"));
        age(root, id, std::chrono::hours(10 - id));
    }
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->incidents == std::vector<std::string>{incident(6), incident(5), incident(4),
                                                        incident(3), incident(2), incident(1)});
    CHECK(notice->earlier == 5);
    // Dismissing covers the ones it did not read, without reading them.
    REQUIRE(acknowledgeNotice(*notice, root.path));
    CHECK_FALSE(noticeFor(root));
    CHECK(fs::exists(file(root, 1, ".ack")));
}
TEST_CASE("an unreadable report among the newest three is not announced") {
    Root root;
    report(root, 1);
    report(root, 2);
    age(root, 1, 5h);
    age(root, 2, 1h);
    REQUIRE(privateRemove(file(root, 2)));
    REQUIRE(privatePublish(file(root, 2), "not json"));
    age(root, 2, 1h);
    auto notice = noticeFor(root);
    REQUIRE(notice);
    CHECK(notice->incidents == std::vector<std::string>{incident(1)});
}
TEST_CASE("a notice covers the incidents of its own role, and dismissing it touches no other") {
    Root root;
    auto asRole = [&](unsigned id, diagnostics::Role role) {
        auto b = boot(id);
        b.role = static_cast<unsigned>(role);
        return b;
    };
    REQUIRE(publishReport(root.path, asRole(1, diagnostics::Role::Gui), nullptr, 31, false));
    REQUIRE(publishReport(root.path, asRole(2, diagnostics::Role::Engine), nullptr, 31, false));
    {  // an engine run that left no report, and a GUI one
        auto engine = createMarker(root.path, asRole(3, diagnostics::Role::Engine));
        REQUIRE(engine);
        releaseMarker(*engine);
        auto gui = createMarker(root.path, asRole(4, diagnostics::Role::Gui));
        REQUIRE(gui);
        releaseMarker(*gui);
    }
    age(root, 1, 9h);
    age(root, 2, 7h);
    age(root, 3, 5h, ".run");
    age(root, 4, 3h, ".run");

    auto gui = noticeFor(root, diagnostics::Role::Gui);
    REQUIRE(gui);
    CHECK(gui->role == "gui");
    CHECK(gui->incidents == std::vector<std::string>{incident(4), incident(1)});  // its own two
    CHECK(gui->headline.find(std::string(product::kName) + " closed") == 0);
    auto engine = noticeFor(root, diagnostics::Role::Engine);
    REQUIRE(engine);
    CHECK(engine->role == "engine");
    CHECK(engine->incidents == std::vector<std::string>{incident(3), incident(2)});
    // The engine's text says which app closed.
    CHECK(engine->headline.find(std::string(product::kName) + " engine closed") == 0);
    // No role: every incident, as before.
    auto all = noticeFor(root);
    REQUIRE(all);
    CHECK(all->role.empty());
    CHECK(all->incidents.size() == 4);

    // Dismissing the banner acknowledges the GUI's incidents and none of the engine's.
    REQUIRE(acknowledgeNotice(*gui, root.path));
    auto listing = listed(root);
    CHECK(find(listing, 1)->acknowledged);
    CHECK_FALSE(find(listing, 2)->acknowledged);
    for (const auto& run : listing.unreported)
        CHECK(run.acknowledged == (run.incident == incident(4)));
    gui = noticeFor(root, diagnostics::Role::Gui);
    CHECK_FALSE(gui);
    engine = noticeFor(root, diagnostics::Role::Engine);
    REQUIRE(engine);
    CHECK(engine->incidents.size() == 2);
    // An explicit acknowledgement by name still works for any role.
    REQUIRE(acknowledge(incident(2), root.path));
    engine = noticeFor(root, diagnostics::Role::Engine);
    REQUIRE(engine);
    CHECK(engine->incidents == std::vector<std::string>{incident(3)});
    // An incident whose role cannot be read belongs to no one: not announced to a role.
    REQUIRE(privatePublish(file(root, 5), "{not json"));
    {
        std::ofstream(file(root, 6, ".run"));
    }
    fs::permissions(file(root, 6, ".run"), fs::perms::owner_read | fs::perms::owner_write,
                    fs::perm_options::replace);
    age(root, 6, 5min, ".run");
    engine = noticeFor(root, diagnostics::Role::Engine);
    REQUIRE(engine);
    CHECK(engine->incidents == std::vector<std::string>{incident(3)});
    all = noticeFor(root);
    REQUIRE(all);
    CHECK(all->incidents.size() >= 2);
}
TEST_CASE("with a role, the notice reads only the newest few report files") {
    Root root;
    auto engineBoot = [&](unsigned id) {
        auto b = boot(id);
        b.role = static_cast<unsigned>(diagnostics::Role::Engine);
        return b;
    };
    const unsigned total = static_cast<unsigned>(kNoticeRoleReads) + 4;
    for (unsigned id = 1; id <= total; ++id) {
        REQUIRE(publishReport(root.path, engineBoot(id), nullptr, 31, false));
        age(root, id, std::chrono::hours(100 - id));  // a higher id is newer
    }
    auto notice = noticeFor(root, diagnostics::Role::Engine);
    REQUIRE(notice);
    // The newest kNoticeRoleReads are covered; the rest wait for a later start.
    CHECK(notice->incidents.size() == kNoticeRoleReads);
    REQUIRE(acknowledgeNotice(*notice, root.path));
    notice = noticeFor(root, diagnostics::Role::Engine);
    REQUIRE(notice);
    CHECK(notice->incidents.size() == 4);
}
namespace {
// Markers of runs 1 to `count` that nobody holds, run 1 the oldest, written without
// `createMarker` (which prunes as it goes).
void rawMarkers(const Root& root, unsigned count) {
    for (unsigned id = 1; id <= count; ++id) {
        REQUIRE(privatePublish(file(root, id, ".run"), "{\"schema\":\"supple.crash-run/1.0\"}\n"));
        age(root, id, std::chrono::hours(100 - id), ".run");
    }
}
}  // namespace
TEST_CASE("only the newest twenty unreported runs keep their markers, with what goes with them") {
    Root root;
    // A marker beside a report and a marker held by a live run are not unreported runs. They are
    // made first: creating a marker prunes.
    report(root, 100);
    auto beside = createMarker(root.path, boot(100));
    REQUIRE(beside);
    releaseMarker(*beside);
    auto live = createMarker(root.path, boot(101));
    REQUIRE(live);
    constexpr unsigned kRuns = 24;
    rawMarkers(root, kRuns);
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(privatePublish(file(root, 1, ".settled"), "stray"));
    REQUIRE(pruneMarkers(root.path));
    for (unsigned id = 1; id <= kRuns; ++id) {
        CAPTURE(id);
        CHECK(fs::exists(file(root, id, ".run")) == (id > kRuns - kKeepUnreportedRuns));
    }
    CHECK_FALSE(fs::exists(file(root, 1, ".ack")));  // they go with their marker
    CHECK_FALSE(fs::exists(file(root, 1, ".settled")));
    CHECK(fs::exists(file(root, 100, ".run")));
    CHECK(fs::exists(file(root, 101, ".run")));
    CHECK(fs::exists(file(root, 100)));
    releaseMarker(*live);
}
TEST_CASE("starting a run prunes the runs that ended without a report") {
    Root root;
    rawMarkers(root, kKeepUnreportedRuns + 3);
    auto mine = createMarker(root.path, boot(200));
    REQUIRE(mine);
    std::size_t markers = 0;
    for (const auto& entry : fs::directory_iterator(root.path))
        if (entry.path().extension() == ".run") ++markers;
    CHECK(markers == kKeepUnreportedRuns + 1);  // the newest twenty and this run's own
    releaseMarker(*mine);
}

// --- Suspects (topic 7d, P4-P8). The window is read from file times, which the tests set; no
// test waits for a clock.
namespace {
struct Plug {
    std::string name = "Canary", version = "1.2", id = "com.acme.canary";
    std::string build = "0123456789abcdef";  // empty: the report records no build for it
    std::string level = "fault_in_image";
    std::string kind = "clap", origin = "foreign";
};
// A report that points at `plug`, `hoursAgo` old (the newest has the smallest number).
void crashing(const Root& root, unsigned id, const Plug& plug, int hoursAgo) {
    Inventory inventory;
    auto p = plugin(4, 0x5100, plug.name);
    setText(p, 2, plug.version);
    setText(p, 3, plug.id);
    p.instance.kind =
        static_cast<std::uint8_t>(plug.kind == "vst3"           ? diagctx::InstanceKind::Vst3
                                  : plug.kind == "clap_library" ? diagctx::InstanceKind::ClapLibrary
                                                                : diagctx::InstanceKind::Clap);
    REQUIRE(inventory.apply(p));
    // The attribution comes from the trace, as a real report's does: a fault in the plug-in's
    // binary, the fault thread inside the instance, another thread inside it, or nothing.
    TraceSnapshot trace = faultIn(plug.build);
    if (plug.level != "fault_in_image") {
        trace.modules[0].id.reset();  // the fault is in a module with no identity
        if (!plug.build.empty()) {    // and the plug-in's own binary is another module
            trace.modules.resize(2);
            trace.modules[1].id = plug.build;
            trace.regions = {{0x1000, 0x2000, 0}, {0x5000, 0x6000, 1}};
        }
    }
    trace.threads.resize(2);
    trace.threads[1].role = detail::Role::Main;
    if (plug.level == "active_token") {
        trace.threads[0].entry = diagctx::Entry::Process;
        trace.threads[0].entryCell = 4;
    }
    if (plug.level == "concurrent_activity") {
        trace.threads[1].entry = diagctx::Entry::Process;
        trace.threads[1].entryCell = 4;
    }
    report(root, id, &inventory, &trace);
    rewrite(root, id, [&](json::Value& v) { v["plugins"].asArray()[0]["origin"] = plug.origin; });
    age(root, id, std::chrono::hours(hoursAgo));
}
std::vector<Suspect> suspectsOf(const Root& root) {
    auto found = suspects(root.path);
    REQUIRE(found);
    return *found;
}
}  // namespace
TEST_CASE("a report that points at a plug-in makes it a suspect, keyed on its build") {
    Root root;
    CHECK(suspectsOf(root).empty());
    crashing(root, 1, {}, 1);
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].format == "clap");
    CHECK(found[0].pluginId == "com.acme.canary");
    CHECK(found[0].buildId == "0123456789abcdef");
    CHECK(found[0].name == "Canary");
    CHECK(found[0].vendor == "Acme");
    CHECK(found[0].version == "1.2");
    CHECK(found[0].origin == "foreign");
    CHECK(found[0].attribution == "fault_in_image");
    CHECK(found[0].incidents == std::vector<std::string>{incident(1)});
    REQUIRE(found[0].incidentTimes.size() == 1);
    CHECK(found[0].incidentTimes[0] == found[0].newest);
    // The listing gives the same fields to a viewer.
    auto listing = listed(root);
    REQUIRE(listing.reports[0].culprit);
    CHECK(listing.reports[0].culprit->pluginId == "com.acme.canary");
    CHECK(listing.reports[0].culprit->kind == "clap");
    CHECK(listing.reports[0].culprit->format == "clap");
    CHECK(listing.reports[0].culprit->origin == "foreign");
}
TEST_CASE("a report with a trace is published, validated and retained like any other") {
    Root root;
    TraceSnapshot snapshot = faultIn("deadbeef01020304");
    snapshot.threads.resize(3, snapshot.threads[0]);
    snapshot.threads[1].role = detail::Role::Main;
    snapshot.threads[2].role = detail::Role::Other;
    Packet terminal = boot(1);
    terminal.kind = Message::Terminal;
    terminal.pc = 0x400200;
    REQUIRE(publishReport(root.path, boot(1), &terminal, 11, true, &snapshot));
    auto text = privateRead(file(root, 1));
    REQUIRE(text);
    auto value = json::parse(*text);
    REQUIRE(value);
    CHECK(value->find("threads")->size() == 3);
    CHECK(value->find("modules")->size() == 1);
    CHECK_FALSE(value->find("complete")->asBool());
    CHECK(text->find("secret") == std::string::npos);
    // Validated reports take part in retention: the oldest of 22 goes. Each report is
    // aged into the past right after it is published, so the one being published is
    // always the newest and report 1 the oldest.
    age(root, 1, std::chrono::seconds(999));
    for (unsigned i = 2; i < 23; ++i) {
        REQUIRE(publishReport(root.path, boot(i), &terminal, 11, true, &snapshot));
        age(root, i, std::chrono::seconds(1000 - i));
    }
    CHECK(jsonCount(root.path) == 20);
    // A report whose nested trace is malformed is never authority to delete itself.
    auto bad = *value;
    bad["incident"] = incident(200);
    bad["threads"].asArray()[0]["frames"].asArray()[0]["module"] = 77;
    REQUIRE(privatePublish(file(root, 200), json::writeCanonical(bad)));
    age(root, 200, 48h);
    // Over the limit again, with the malformed report the oldest entry of all.
    for (unsigned i = 23; i < 25; ++i)
        REQUIRE(publishReport(root.path, boot(i), &terminal, 11, true, &snapshot));
    REQUIRE(pruneReports(root.path));
    CHECK(fs::exists(file(root, 200)));
    CHECK(jsonCount(root.path) == 21);  // 20 validated reports plus the preserved malformed one
}
TEST_CASE("a missing folder, or one that is not the user's own, has no suspects or an error") {
    const auto none = suspects(fs::temp_directory_path() / "supple-no-such-diagnostics-folder");
    REQUIRE(none);
    CHECK(none->empty());
#if !defined(_WIN32)
    Root root;
    fs::path link = root.path.parent_path() / "linked";
    fs::create_directory_symlink(root.path, link);
    CHECK_FALSE(suspects(link));
    CHECK_FALSE(settle(incident(1), link));
#endif
}
TEST_CASE(
    "reports of one build are one suspect; the build, or without one the version, tells apart") {
    Root root;
    crashing(root, 1, {}, 3);
    crashing(root, 2, {}, 2);
    Plug rebuilt;
    rebuilt.build = "aaaaaaaaaaaaaaaa";
    crashing(root, 3, rebuilt, 1);
    auto found = suspectsOf(root);
    REQUIRE(found.size() == 2);
    CHECK(found[0].buildId == "aaaaaaaaaaaaaaaa");  // the newest evidence first
    CHECK(found[0].incidents == std::vector<std::string>{incident(3)});
    CHECK(found[1].buildId == "0123456789abcdef");
    CHECK(found[1].incidents == std::vector<std::string>{incident(2), incident(1)});
    // Each incident carries its report's file time, in the same order.
    REQUIRE(found[1].incidentTimes.size() == 2);
    CHECK(found[1].incidentTimes[0] == found[1].newest);
    CHECK(found[1].incidentTimes[0] > found[1].incidentTimes[1]);
    // An active_token report records no build; two versions are two suspects, one version one.
    Root second;
    Plug token;
    token.build = "";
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
    seen.level = "active_token";  // the same build, found by a token rather than by the fault
    crashing(mixed, 1, {}, 2);
    crashing(mixed, 2, seen, 1);
    found = suspectsOf(mixed);
    REQUIRE(found.size() == 1);
    CHECK(found[0].incidents.size() == 2);
    CHECK(found[0].attribution == "fault_in_image");  // in either order
    crashing(mixed, 3, seen, 0);
    REQUIRE(deleteReport(incident(1), mixed.path));
    found = suspectsOf(mixed);
    REQUIRE(found.size() == 1);
    CHECK(found[0].attribution == "active_token");
}
TEST_CASE("only fault_in_image and active_token naming a matchable plug-in yield a suspect") {
    Root root;
    for (const char* level : {"concurrent_activity", "unknown"}) {
        Plug p;
        p.level = level;
        crashing(root, 1, p, 3);
        CAPTURE(level);
        CHECK(suspectsOf(root).empty());
        REQUIRE(deleteReport(incident(1), root.path));
    }
    Plug noId;
    noId.id = "";  // the plug-in sent no id of its own: nothing to match a project to
    crashing(root, 1, noId, 3);
    CHECK(suspectsOf(root).empty());
    REQUIRE(deleteReport(incident(1), root.path));
    report(root, 1);  // an unexpected exit with no attribution
    CHECK(suspectsOf(root).empty());
    REQUIRE(deleteReport(incident(1), root.path));
    // A VST3 and a library entry map to their format; origin is carried for P8.
    Plug vst;
    vst.kind = "vst3";
    vst.level = "active_token";
    vst.build = "";
    vst.origin = "stock";
    crashing(root, 1, vst, 3);
    Plug lib;
    lib.kind = "clap_library";
    lib.id = "com.acme.lib";
    crashing(root, 2, lib, 2);
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 2);
    CHECK(found[0].format == "clap");
    CHECK(found[1].format == "vst3");
    CHECK(found[1].origin == "stock");
}
TEST_CASE("the window is the newest three valid reports, acknowledged or not, and it slides") {
    Root root;
    Plug other;
    other.id = "com.acme.other";
    other.build = "bbbbbbbbbbbbbbbb";
    crashing(root, 1, {}, 40);  // the oldest: the suspect
    for (unsigned id = 2; id <= 3; ++id) crashing(root, id, other, 40 - static_cast<int>(id));
    auto found = suspectsOf(root);
    REQUIRE(found.size() == 2);
    // A fourth report pushes the oldest out of the window: it is derived, no file changes.
    crashing(root, 4, other, 1);
    found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.other");
    CHECK(fs::exists(file(root, 1)));
    // Reports that name nobody still count toward the three (E4).
    Root quiet;
    crashing(quiet, 1, {}, 40);
    for (unsigned id = 2; id <= 4; ++id) {
        report(quiet, id);
        age(quiet, id, std::chrono::hours(40 - static_cast<int>(id)));
    }
    CHECK(suspectsOf(quiet).empty());
    // Acknowledging, one report or all, changes nothing (E15).
    Root seen;
    crashing(seen, 1, {}, 2);
    crashing(seen, 2, {}, 1);
    const auto before = suspectsOf(seen);
    REQUIRE(acknowledge(incident(1), seen.path));
    REQUIRE(acknowledge(incident(2), seen.path));
    const auto after = suspectsOf(seen);
    REQUIRE(after.size() == 1);
    CHECK(after[0].incidents == before[0].incidents);
    CHECK(after[0].incidents.size() == 2);
}
TEST_CASE("a report that is damaged or still being written is not part of the window") {
    Root root;
    crashing(root, 1, {}, 5);
    crashing(root, 2, {}, 4);
    crashing(root, 3, {}, 3);
    // A damaged newer file is skipped, not counted as one of the three.
    report(root, 4);
    rewrite(root, 4, [](json::Value& v) { v["role"] = "toaster"; });
    age(root, 4, 1h);
    auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].incidents.size() == 3);
    // A newer report whose run is still live is not counted either (T8).
    auto handle = createMarker(root.path, boot(5));
    REQUIRE(handle);
    Plug other;
    other.id = "com.acme.other";
    crashing(root, 5, other, 0);
    found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.canary");
    CHECK_FALSE(settle(incident(5), root.path));
    CHECK_FALSE(fs::exists(file(root, 5, ".settled")));
    releaseMarker(*handle);  // the run is over: the report counts
    CHECK(suspectsOf(root).size() == 2);
}
TEST_CASE("only a limited number of files is opened looking for the newest three") {
    Root root;
    crashing(root, 1, {}, 100);
    for (unsigned id = 2; id < 2 + kSuspectAttempts; ++id) {
        report(root, id);
        rewrite(root, id, [](json::Value& v) { v["role"] = "toaster"; });
        age(root, id, std::chrono::hours(90 - static_cast<int>(id)));
    }
    CHECK(suspectsOf(root).empty());  // the good, old one is behind the attempts that were made
}
TEST_CASE("settling resolves a suspicion without touching the report or the acknowledgement") {
    Root root;
    crashing(root, 1, {}, 3);
    crashing(root, 2, {}, 2);
    Plug other;
    other.id = "com.acme.other";
    crashing(root, 3, other, 1);
    const auto reportText = *readTextFile(file(root, 1));
    auto found = suspectsOf(root);
    REQUIRE(found.size() == 2);
    const Suspect canary = found[1];
    REQUIRE(canary.incidents.size() == 2);
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(settle(canary, root.path));
    REQUIRE(settle(canary, root.path));  // idempotent
    CHECK(fs::exists(file(root, 1, ".settled")));
    CHECK(fs::exists(file(root, 2, ".settled")));
    CHECK_FALSE(fs::exists(file(root, 3, ".settled")));
    CHECK(*readTextFile(file(root, 1)) == reportText);
    CHECK(fs::exists(file(root, 1, ".ack")));
    CHECK_FALSE(fs::exists(file(root, 2, ".ack")));
    found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.other");
    // The marker says what it is.
    auto marker = json::parse(*readTextFile(file(root, 1, ".settled")));
    REQUIRE(marker);
    CHECK((*marker)["schema"].asString() == "supple.crash-settled/1.0");
    CHECK((*marker)["incident"].asString() == incident(1));
    // A settled report keeps its place in the window: an older one does not slide back in.
    Root crowded;
    crashing(crowded, 1, {}, 40);
    crashing(crowded, 2, other, 3);
    crashing(crowded, 3, other, 2);
    crashing(crowded, 4, other, 1);
    CHECK(suspectsOf(crowded).size() == 1);
    REQUIRE(settle(incident(4), crowded.path));
    CHECK(suspectsOf(crowded).size() == 1);  // the two others still yield; incident 1 is not back
    CHECK(suspectsOf(crowded)[0].incidents.size() == 2);
    // A settlement that is not the one this build writes does not count.
    Root forged;
    crashing(forged, 1, {}, 1);
    REQUIRE(
        privatePublish(file(forged, 1, ".settled"), "{\"schema\":\"supple.crash-settled/1.0\"}\n"));
    CHECK(suspectsOf(forged).size() == 1);
    REQUIRE(settle(incident(1), forged.path));  // replaces it
    CHECK(suspectsOf(forged).empty());
}
TEST_CASE("only a valid finished report can be settled") {
    Root root;
    staleMarker(root, 3);  // a run that ended with no report
    report(root, 2);
    rewrite(root, 2, [](json::Value& v) { v["role"] = "toaster"; });
    CHECK_FALSE(settle(incident(9), root.path));  // nothing there
    CHECK_FALSE(settle(incident(3), root.path));  // a run with no report has nothing to settle
    CHECK_FALSE(settle(incident(2), root.path));  // not a valid report
    CHECK_FALSE(settle("../" + incident(2), root.path));
    CHECK_FALSE(settle("not an incident", root.path));
    for (unsigned id : {9u, 3u, 2u}) CHECK_FALSE(fs::exists(file(root, id, ".settled")));
}
TEST_CASE("deleting a report takes its settlement with it, and the suspicion with the report") {
    Root root;
    crashing(root, 1, {}, 2);
    crashing(root, 2, {}, 1);
    REQUIRE(settle(incident(1), root.path));
    REQUIRE(deleteReport(incident(1), root.path));
    CHECK_FALSE(fs::exists(file(root, 1, ".settled")));
    CHECK(suspectsOf(root).size() == 1);
    REQUIRE(deleteReport(incident(2), root.path));
    CHECK(suspectsOf(root).empty());
    crashing(root, 3, {}, 1);
    REQUIRE(settle(incident(3), root.path));
    auto removed = deleteAllReports(root.path);
    REQUIRE(removed);
    CHECK(*removed == 1);
    CHECK_FALSE(fs::exists(file(root, 3, ".settled")));
}
TEST_CASE("retention removes a settlement with its report and cleans up strays") {
    Root root;
    report(root, 0);
    REQUIRE(settle(incident(0), root.path));
    age(root, 0, 48h);
    for (unsigned i = 1; i < 22; ++i) report(root, i);
    CHECK_FALSE(fs::exists(file(root, 0)));
    CHECK_FALSE(fs::exists(file(root, 0, ".settled")));
    // A settlement or acknowledgement whose report and run are both gone (a write that raced a
    // deletion) is removed at the next prune; one beside a report or a run marker stays.
    Root strays;
    report(strays, 1);
    REQUIRE(settle(incident(1), strays.path));
    REQUIRE(acknowledge(incident(1), strays.path));
    staleMarker(strays, 2);
    REQUIRE(acknowledge(incident(2), strays.path));
    REQUIRE(privatePublish(file(strays, 7, ".settled"), "stray"));
    REQUIRE(privatePublish(file(strays, 8, ".ack"), "stray"));
    REQUIRE(privatePublish(strays.path / "notes.settled", "kept"));  // not an incident's name
    REQUIRE(pruneMarkers(strays.path));
    CHECK_FALSE(fs::exists(file(strays, 7, ".settled")));
    CHECK_FALSE(fs::exists(file(strays, 8, ".ack")));
    CHECK(fs::exists(file(strays, 1, ".settled")));
    CHECK(fs::exists(file(strays, 1, ".ack")));
    CHECK(fs::exists(file(strays, 2, ".ack")));
    CHECK(fs::exists(strays.path / "notes.settled"));
}
namespace {
constexpr unsigned kBridgeKeepForTest = static_cast<unsigned>(kKeepBridgeReports);
// The report of a bridge that died while its program lived (topic 6a), as the supervisor writes
// it, under the incident `id` and the age given: an ordinary sample report with the parts of that
// kind swapped in, so the reader sees what it would see.
void bridgeDeath(const Root& root, unsigned id, int hoursAgo = 0) {
    report(root, id);
    rewrite(root, id, [](json::Value& v) {
        v["kind"] = "bridge_exit";
        v["bridge"] = 1;
        v["code"] = 11;
        v["bridges"] =
            json::parse(
                R"([{"id":1,"state":"ended","ended":{"how":"signal","code":11},"instances":[]}])")
                .value();
        v["attribution"]["confidence"] = "bridge_exit";
        v["attribution"]["plugin"] = json::Value();
    });
    age(root, id, std::chrono::hours(hoursAgo));
}
}  // namespace

TEST_CASE("a bridge's death is listed as its own kind, and is a report like any other") {
    Root root;
    bridgeDeath(root, 1);
    report(root, 2);
    auto listing = listed(root);
    CHECK(listing.ignored == 0);
    REQUIRE(listing.reports.size() == 2);
    CHECK(find(listing, 1)->kind == ReportKind::BridgeExit);
    CHECK(find(listing, 1)->attribution == "bridge_exit");
    CHECK(find(listing, 2)->kind == ReportKind::UnexpectedExit);
    CHECK(readReport(incident(1), root.path));
    REQUIRE(acknowledge(incident(1), root.path));
    REQUIRE(deleteReport(incident(1), root.path));
    CHECK_FALSE(readReport(incident(1), root.path));
}

TEST_CASE("a bridge's death is not the application closing: no restart notice for it") {
    Root root;
    bridgeDeath(root, 1);
    // Unfiltered and by role: nothing to say, since the program itself ended well.
    CHECK_FALSE(noticeFor(root));
    CHECK_FALSE(noticeFor(root, diagnostics::Role::Fixture));
    // Beside a real unexpected close it is neither the headline nor counted among the earlier
    // ones, and acknowledging the notice leaves it alone.
    report(root, 2);
    age(root, 2, 5h);
    bridgeDeath(root, 3, 1);
    for (const auto role :
         {std::optional<diagnostics::Role>(), std::optional(diagnostics::Role::Fixture)}) {
        auto notice = noticeFor(root, role);
        REQUIRE(notice);
        CHECK(notice->kind == RestartNotice::Kind::Report);
        CHECK(notice->incidents == std::vector<std::string>{incident(2)});
        CHECK(notice->earlier == 0);
    }
    auto notice = noticeFor(root, diagnostics::Role::Fixture);
    REQUIRE(notice);
    REQUIRE(acknowledgeNotice(*notice, root.path));
    CHECK(fs::exists(file(root, 2, ".ack")));
    CHECK_FALSE(fs::exists(file(root, 1, ".ack")));
    CHECK_FALSE(fs::exists(file(root, 3, ".ack")));
}

TEST_CASE(
    "bridge deaths do not use up the notice's reads: a real close behind them is still found") {
    Root root;
    report(root, 1);
    age(root, 1, 40h);
    for (unsigned id = 2; id < 14; ++id) bridgeDeath(root, id, static_cast<int>(30 - id));
    auto notice = noticeFor(root, diagnostics::Role::Fixture);
    REQUIRE(notice);
    CHECK(notice->incidents == std::vector<std::string>{incident(1)});
}

TEST_CASE("bridge deaths take no place in the window of reports that decides who is a suspect") {
    Root root;
    crashing(root, 1, {}, 50);
    // Five newer bridge deaths: if they counted as reports, the window of three would hold only
    // them and the plug-in's crash would drop out of it.
    for (unsigned id = 2; id < 7; ++id) bridgeDeath(root, id, static_cast<int>(40 - id));
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.canary");
    CHECK(found[0].incidents == std::vector<std::string>{incident(1)});
}

namespace {
// The report of a bridge that died of a fault in Canary's own code, with the bridge's own capsule,
// as the supervisor writes it: attributed to Canary by `fault_in_image` with an exact build.
void capsuleBridgeDeath(const Root& root, unsigned id, int hoursAgo) {
    Inventory inventory;
    auto member = addIn(4, 0, 1, "Canary");
    setText(member, 3, "com.acme.canary");
    REQUIRE(inventory.apply(member));
    // An address in the bridge, inside the capsule's first module.
    REQUIRE(inventory.apply(childEvent(4, 0, 2, 1, 0x5100)));
    auto ended = bridgeEvent(1, diagctx::BridgeHow::Signal, 11);
    setText(ended, 3, incident(id));  // the incident it is written under
    REQUIRE(inventory.apply(ended));
    const TraceSnapshot trace = faultIn("0123456789abcdef");
    REQUIRE(publishBridgeReport(root.path, boot(0), inventory, 1, &trace));
    age(root, id, std::chrono::hours(hoursAgo));
}
}  // namespace

TEST_CASE("a bridge's own capsule can name a plug-in in its report, which still makes no suspect") {
    Root root;
    capsuleBridgeDeath(root, 1, 1);
    // The reader and the viewer see the attribution and the plug-in with its build...
    const auto listing = listed(root);
    REQUIRE(listing.reports.size() == 1);
    const auto& summary = listing.reports[0];
    CHECK(summary.kind == ReportKind::BridgeExit);
    CHECK(summary.attribution == "fault_in_image");
    REQUIRE(summary.culprit);
    CHECK(summary.culprit->name == "Canary");
    CHECK(summary.culprit->pluginId == "com.acme.canary");
    CHECK(summary.culprit->buildId == "0123456789abcdef");
    // ...but a bridged plug-in's crash while the application runs is not a suspect (decision 3):
    // nothing is named, so no safe-load question follows from it.
    CHECK(suspectsOf(root).empty());
    // Nor does it take a place in the window of reports, however many there are: the crash of a
    // run that did close, older than five of them, is still the one that makes its plug-in a
    // suspect.
    crashing(root, 20, {"Other", "2.0", "com.acme.other"}, 50);
    for (unsigned id = 2; id < 7; ++id) capsuleBridgeDeath(root, id, static_cast<int>(40 - id));
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].pluginId == "com.acme.other");
}

TEST_CASE("bridge deaths cannot push out the crash that makes a plug-in a suspect") {
    Root root;
    crashing(root, 1, {}, 100);
    // Far more bridge deaths than the folder holds, each followed by retention as the supervisor
    // does when it publishes one (round 6a, F1).
    for (unsigned id = 2; id < 40; ++id) {
        bridgeDeath(root, id, static_cast<int>(90 - id));
        REQUIRE(pruneReports(root.path));
    }
    CHECK(fs::exists(file(root, 1)));
    const auto found = suspectsOf(root);
    REQUIRE(found.size() == 1);
    CHECK(found[0].incidents == std::vector<std::string>{incident(1)});
    // The bridge deaths keep to their own budget, the newest ones.
    unsigned kept = 0;
    for (unsigned id = 2; id < 40; ++id) {
        const bool there = fs::exists(file(root, id));
        kept += there ? 1 : 0;
        CHECK(there == (id >= 40 - kBridgeKeepForTest));
    }
    CHECK(kept == kBridgeKeepForTest);
}

TEST_CASE("bridge deaths do not count against the twenty crash reports either") {
    Root root;
    for (unsigned id = 1; id <= 5; ++id) bridgeDeath(root, id, static_cast<int>(200 - id));
    for (unsigned id = 10; id < 30; ++id) {
        report(root, id);
        age(root, id, std::chrono::hours(100 - id));
    }
    REQUIRE(pruneReports(root.path));
    for (unsigned id = 1; id <= 5; ++id) CHECK(fs::exists(file(root, id)));
    for (unsigned id = 10; id < 30; ++id) CHECK(fs::exists(file(root, id)));
    // One more crash report removes the oldest crash report, not a bridge death.
    report(root, 30);
    CHECK_FALSE(fs::exists(file(root, 10)));
    for (unsigned id = 1; id <= 5; ++id) CHECK(fs::exists(file(root, id)));
}

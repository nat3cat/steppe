// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The diagnostics folder: runs, the reports made of them, and what is kept.
#include <doctest/doctest.h>

#include <array>
#include <barrier>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>

#include "support.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace supple;
using namespace supple::diagnostics;
using namespace supple::diagnostics::detail;
using namespace supple::diagnostics::detail::test;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {
Folder opened(const Root& root) { return requireValue(openFolder(root.path)); }
}  // namespace

TEST_CASE("a run is alive while its file is open and has a report once it is not") {
    Root root;
    std::string id;
    {
        auto kept = requireValue(OpenRun::create(root.path, diagctx::RunRole::Fixture));
        id = kept.incident();
        CHECK(isIncident(id));
        const auto folder = opened(root);
        CHECK(folder.live == 1);
        CHECK(folder.reports.empty());
        CHECK(folder.unreported.empty());
    }
    const auto folder = opened(root);
    CHECK(folder.live == 0);
    REQUIRE(folder.reports.size() == 1);
    CHECK(folder.reports.begin()->first == id);
    CHECK_FALSE(fs::exists(root.path / (id + ".run")));
    const auto report = readJson(folder.reports.begin()->second);
    CHECK(report.find("kind")->asString() == "unexpected_exit");
    CHECK(report.find("incident")->asString() == id);
}

TEST_CASE("a run that ends well leaves nothing") {
    Root root;
    auto kept = requireValue(OpenRun::create(root.path, diagctx::RunRole::Fixture));
    kept.remove();
    CHECK(fs::is_empty(root.path));
}

TEST_CASE("a report is dated when its run last wrote, whenever it is made") {
    Root root;
    leave(root, *run(1));
    age(root, 1, 50h, ".run");
    const auto written = fs::last_write_time(file(root, 1, ".run"));
    REQUIRE(opened(root).reports.size() == 1);
    // To the grain of the file system's clock.
    const std::chrono::duration<double> apart = fs::last_write_time(file(root, 1)) - written;
    CHECK(std::abs(apart.count()) < 1.0);
}

TEST_CASE("a bridge's run leaves a report only if the bridge died") {
    Root root;
    leave(root, *run(1, diagctx::RunRole::Bridge));  // it went with its host
    auto exited = run(2, diagctx::RunRole::Bridge);
    exited->ended = {diagctx::BridgeHow::Exit, {}, 3};
    leave(root, *exited);
    auto killed = run(3, diagctx::RunRole::Bridge);
    killed->ended = {diagctx::BridgeHow::Signal, {}, 9};
    leave(root, *killed);
    auto failed = run(4, diagctx::RunRole::Bridge);  // its host died before it could say so
    crashed(*failed);
    leave(root, *failed);
    const auto folder = opened(root);
    CHECK(folder.unreported.empty());
    CHECK(folder.reports.size() == 2);
    CHECK(has(root, 3));
    CHECK(has(root, 4));
    CHECK(count(root, ".run") == 0);
}

TEST_CASE("a record cut short is still a report, and one without a header is not") {
    Root root;
    leave(root, *run(1));
    fs::resize_file(file(root, 1, ".run"), sizeof(diagctx::RunHeader));
    leave(root, *run(2));
    fs::resize_file(file(root, 2, ".run"), sizeof(diagctx::RunHeader) - 1);
    REQUIRE(privatePublish(file(root, 3, ".run"), ""));
    REQUIRE(privatePublish(file(root, 4, ".run"), "{\"schema\":\"something else\"}"));
    leaveDamaged(root, 5);
    const auto folder = opened(root);
    CHECK(folder.reports.size() == 1);
    CHECK(folder.reports.count(incident(1)) == 1);
    CHECK(folder.unreported.size() == 4);
    CHECK(count(root, ".run") == 4);
}

TEST_CASE("the marker of an earlier build's run becomes a report") {
    Root root;
    REQUIRE(privatePublish(
        file(root, 1, ".run"),
        R"({"schema":"supple.crash-run/1.0","incident":")" + incident(1) +
            R"(","role":"gui","build":{"version":"0.7.1","commit":"abc","dirty":false},)"
            R"("platform":"linux","architecture":"x86_64"})"));
    REQUIRE(privatePublish(file(root, 1, ".pub"), "{}"));
    const auto listing = requireValue(listReports(root.path));
    REQUIRE(listing.reports.size() == 1);
    CHECK(listing.reports[0].kind == ReportKind::UnexpectedExit);
    CHECK(listing.reports[0].role == "gui");
    CHECK(listing.reports[0].version == "0.7.1");
    CHECK(count(root, ".pub") == 0);
}

TEST_CASE("a run whose report is there already is only cleaned up") {
    Root root;
    report(root, 1);
    const auto text = readTextFile(file(root, 1));
    auto again = run(1);
    crashed(*again);
    leave(root, *again);
    CHECK(opened(root).reports.size() == 1);
    CHECK_FALSE(has(root, 1, ".run"));
    CHECK(*readTextFile(file(root, 1)) == *text);
}

TEST_CASE("readers that start together make one report") {
    Root root;
    for (unsigned id = 1; id <= 5; ++id) leave(root, *run(id));
    std::barrier start(2);
    std::array<bool, 2> good{};
    const auto read = [&](std::size_t i) {
        start.arrive_and_wait();
        good[i] = static_cast<bool>(openFolder(root.path));
    };
    std::thread first(read, 0), second(read, 1);
    first.join();
    second.join();
    CHECK(good[0]);
    CHECK(good[1]);
    CHECK(count(root) == 5);
    CHECK(count(root, ".run") == 0);
}

TEST_CASE("the newest twenty reports are kept, with their marks, and the newest five of bridges") {
    Root root;
    for (unsigned id = 0; id < 23; ++id) {
        auto record = run(id);
        leave(root, *record);
        age(root, id, std::chrono::hours(200 - id), ".run");
    }
    for (unsigned id = 100; id < 108; ++id) {
        auto record = run(id, diagctx::RunRole::Bridge);
        crashed(*record);
        leave(root, *record);
        age(root, id, std::chrono::hours(200 - id), ".run");
    }
    for (const unsigned id : {0u, 22u})
        for (const char* mark : {".ack", ".settled"})
            REQUIRE(privatePublish(file(root, id, mark), "mark"));
    // Marks whose incident is gone, a file of a writer that died, and files that are not ours.
    REQUIRE(privatePublish(file(root, 77, ".ack"), "stray"));
    REQUIRE(privatePublish(root.path / ".tmp-old", "stray"));
    fs::last_write_time(root.path / ".tmp-old", fs::file_time_type::clock::now() - 48h);
    REQUIRE(privatePublish(root.path / ".tmp-new", "being written"));
    REQUIRE(privatePublish(root.path / "notes.settled", "kept"));
    const auto folder = opened(root);
    CHECK(folder.reports.size() == kKeepReports + kKeepBridgeReports);
    for (unsigned id = 0; id < 23; ++id) CHECK(has(root, id) == (id >= 3));
    for (unsigned id = 100; id < 108; ++id) CHECK(has(root, id) == (id >= 103));
    CHECK_FALSE(has(root, 0, ".ack"));
    CHECK_FALSE(has(root, 0, ".settled"));
    CHECK(has(root, 22, ".ack"));
    CHECK(has(root, 22, ".settled"));
    CHECK_FALSE(has(root, 77, ".ack"));
    CHECK_FALSE(fs::exists(root.path / ".tmp-old"));
    CHECK(fs::exists(root.path / ".tmp-new"));
    CHECK(fs::exists(root.path / "notes.settled"));
}

TEST_CASE("fifty megabytes of reports are kept, whatever their number") {
    Root root;
    for (unsigned id = 0; id < 14; ++id) {
        report(root, id);
        rewrite(root, id, [](json::Value& v) {
            for (int n = 0; n < 128; ++n)
                v["unavailable"].asArray().push_back(std::string(31000, 'x'));
        });
        age(root, id, 24h - std::chrono::seconds(id));
    }
    REQUIRE(prune(root.path));
    CHECK(count(root) == 13);
    CHECK_FALSE(has(root, 0));
}

TEST_CASE("only the newest twenty runs of which no report could be made are kept") {
    Root root;
    for (unsigned id = 1; id <= 24; ++id) {
        leaveDamaged(root, id);
        age(root, id, std::chrono::hours(100 - id), ".run");
    }
    REQUIRE(privatePublish(file(root, 1, ".ack"), "mark"));
    auto live = requireValue(OpenRun::create(root.path, run(200)->header));
    age(root, 200, 1000h, ".run");
    const auto folder = opened(root);
    CHECK(folder.unreported.size() == kKeepUnreportedRuns);
    CHECK(folder.live == 1);
    for (unsigned id = 1; id <= 24; ++id) CHECK(has(root, id, ".run") == (id > 4));
    CHECK_FALSE(has(root, 1, ".ack"));
    CHECK(has(root, 200, ".run"));
    live.remove();
}

TEST_CASE("a file this build does not know as a report is never removed") {
    Root root;
    REQUIRE(privatePublish(file(root, 100), "not json"));
    REQUIRE(privatePublish(file(root, 101), "{\"not\":\"a report\"}"));
    REQUIRE(privatePublish(file(root, 102), R"({"schema":"supple.crash-report/2.0","incident":")" +
                                                incident(102) + "\"}"));
    report(root, 103);
    const auto other = *readTextFile(file(root, 103));
    REQUIRE(privatePublish(file(root, 104), other));  // under another's name
    REQUIRE(privateRemove(file(root, 103)));
    for (const unsigned id : {100u, 101u, 102u, 104u}) age(root, id, 1000h);
    for (unsigned id = 0; id < 21; ++id) {
        report(root, id);
        age(root, id, std::chrono::hours(100 - id));
    }
    REQUIRE(prune(root.path));
    for (const unsigned id : {100u, 101u, 102u, 104u}) CHECK(has(root, id));
    CHECK_FALSE(has(root, 0));
    CHECK(count(root) == kKeepReports + 4);
}

namespace {
// One report more than are kept, the first the oldest, without the retention that makes one.
void fillPastRetention(const Root& root) {
    for (unsigned id = 0; id < 21; ++id) {
        REQUIRE(privatePublish(file(root, id), json::writeCanonical(reportFrom(*run(id)))));
        age(root, id, std::chrono::hours(100 - id));
    }
}
}  // namespace

TEST_CASE("a report with a second name is not the retention's to remove") {
    Root root;
    fillPastRetention(root);
    fs::create_hard_link(file(root, 0), root.path / "alias");
    CHECK(prune(root.path));
    CHECK(has(root, 0));
    CHECK(count(root) == 21);
}

#if !defined(_WIN32)
TEST_CASE("a report that cannot be removed is an error of the retention") {
    if (::geteuid() == 0) return;  // no folder is closed to root
    Root root;
    fillPastRetention(root);
    fs::permissions(root.path, fs::perms::owner_read | fs::perms::owner_exec);
    CHECK_FALSE(prune(root.path));
    fs::permissions(root.path, fs::perms::owner_all);
    CHECK(has(root, 0));
}
#endif

TEST_CASE("a folder that is a link, or that others may use, is refused") {
#if !defined(_WIN32)
    Root root;
    const fs::path link = root.path.parent_path() / "linked";
    fs::create_directory_symlink(root.path, link);
    CHECK_FALSE(prepareDirectory(link));
    CHECK_FALSE(checkDirectory(link));
    CHECK_FALSE(openFolder(link));
    fs::permissions(root.path, fs::perms::group_read, fs::perm_options::add);
    CHECK_FALSE(openFolder(root.path));
    CHECK_FALSE(prepareDirectory(root.path));
#endif
    CHECK_FALSE(prepareDirectory("relative"));
}

TEST_CASE("a run file that is not the user's own is left alone") {
#if !defined(_WIN32)
    Root root;
    leave(root, *run(1));
    fs::permissions(file(root, 1, ".run"), fs::perms::others_read, fs::perm_options::add);
    leave(root, *run(2));
    fs::create_hard_link(file(root, 2, ".run"), root.path / "alias");
    fs::create_symlink("/etc/hostname", file(root, 3, ".run"));
    const auto folder = opened(root);
    CHECK(folder.reports.empty());
    CHECK(folder.unreported.empty());
    CHECK(folder.live == 0);
    CHECK(count(root, ".run") == 3);
#endif
}

TEST_CASE("private files reject hard links and oversized payloads") {
    Root root;
    const auto path = root.path / "private.json";
    REQUIRE(privatePublish(path, "{}"));
    REQUIRE(privateRead(path));
    CHECK_FALSE(privatePublish(path, "[]"));  // never replaces
    CHECK(*privateRead(path) == "{}");
#if !defined(_WIN32)
    CHECK((fs::status(path).permissions() & (fs::perms::group_all | fs::perms::others_all)) ==
          fs::perms::none);
#endif
    const auto alias = root.path / "alias.json";
    fs::create_hard_link(path, alias);
    CHECK_FALSE(privateRead(path));
    CHECK_FALSE(privateRead(alias));
    CHECK_FALSE(privateRemove(path));
    REQUIRE(fs::remove(alias));
    REQUIRE(privateRead(path));
    fs::resize_file(path, 4 * 1024 * 1024 + 1);
    CHECK_FALSE(privateRead(path));
}

TEST_CASE("private files are published on a disk without hard links") {
    struct PlainRenames {
        PlainRenames() { setPlainRenamesForTesting(true); }
        ~PlainRenames() { setPlainRenamesForTesting(false); }
    } const renames;
    Root root;
    const auto path = root.path / "private.json";
    const auto written = fs::file_time_type::clock::now() - std::chrono::hours(5);
    REQUIRE(privatePublish(path, "{}", written));
    CHECK(requireValue(privateRead(path)) == "{}");  // whole, and still the user's alone
    const std::chrono::duration<double> apart = fs::last_write_time(path) - written;
    CHECK(std::abs(apart.count()) < 3.0);
    CHECK_FALSE(privatePublish(path, "[]"));  // never replaces
    CHECK(requireValue(privateRead(path)) == "{}");
    CHECK(std::distance(fs::directory_iterator(root.path), fs::directory_iterator()) == 1);
}

TEST_CASE("removal is idempotent and refuses what is not a private file") {
    Root root;
    const auto path = root.path / "private.json";
    CHECK(privateRemove(path));
    REQUIRE(privatePublish(path, "{}"));
    CHECK(privateRemove(path));
    CHECK(privateRemove(path));
    CHECK_FALSE(privateRemove(root.path));
}

TEST_CASE("removal failure classification separates delete-pending from refusal") {
    constexpr std::uint32_t notFound = 2, pathNotFound = 3, denied = 5, sharing = 32;
    constexpr std::uint32_t deletePending = 0xC0000056u;  // STATUS_DELETE_PENDING
    constexpr std::uint32_t cannotDelete = 0xC0000121u;   // STATUS_CANNOT_DELETE
    constexpr std::uint32_t accessDenied = 0xC0000022u;   // STATUS_ACCESS_DENIED
    // Absent files are removed whatever the status says.
    CHECK(removalTargetGone(notFound, std::nullopt));
    CHECK(removalTargetGone(pathNotFound, std::nullopt));
    CHECK(removalTargetGone(notFound, accessDenied));
    // A delete-pending file is another remover's work in progress.
    CHECK(removalTargetGone(denied, deletePending));
    // Real refusals and unknown statuses stay errors.
    CHECK_FALSE(removalTargetGone(denied, accessDenied));
    CHECK_FALSE(removalTargetGone(denied, cannotDelete));
    CHECK_FALSE(removalTargetGone(denied, 0));
    CHECK_FALSE(removalTargetGone(denied, std::nullopt));
    CHECK_FALSE(removalTargetGone(sharing, deletePending));
    CHECK_FALSE(removalTargetGone(0, deletePending));
}

#if defined(_WIN32)
TEST_CASE("windows removal tolerates a pending deletion but not a refusal") {
    Root root;
    const auto path = root.path / "pending.json";
    REQUIRE(privatePublish(path, "{}"));
    // Another pruner has condemned the report and still holds its handle: every open
    // of the name now fails with ERROR_ACCESS_DENIED until that handle closes.
    HANDLE condemning = CreateFileW(path.c_str(), DELETE | READ_CONTROL | FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    REQUIRE(condemning != INVALID_HANDLE_VALUE);
    FILE_DISPOSITION_INFO disposition{TRUE};
    REQUIRE(SetFileInformationByHandle(condemning, FileDispositionInfo, &disposition,
                                       sizeof(disposition)));
    HANDLE probe =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, 0, nullptr);
    const DWORD probeError = GetLastError();
    CHECK(probe == INVALID_HANDLE_VALUE);  // the precondition: the name is delete-pending
    CHECK(probeError == ERROR_ACCESS_DENIED);
    if (probe != INVALID_HANDLE_VALUE) CloseHandle(probe);
    CHECK(privateRemove(path));
    CHECK(privateRemove(path));
    CloseHandle(condemning);
    CHECK_FALSE(fs::exists(path));
    CHECK(privateRemove(path));

    // A genuine refusal reports the same Win32 error with a different NT status.
    const auto readonly = root.path / "readonly.json";
    REQUIRE(privatePublish(readonly, "{}"));
    REQUIRE(SetFileAttributesW(readonly.c_str(), FILE_ATTRIBUTE_READONLY));
    CHECK_FALSE(privateRemove(readonly));
    CHECK(fs::exists(readonly));
    REQUIRE(SetFileAttributesW(readonly.c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK(privateRemove(readonly));
}
#endif

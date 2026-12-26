// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <map>
#include <string>

#include "../src/scan.h"
#include "supple/base/files.h"
#include "supple/host/app_paths.h"
#include "supple/host/instance.h"
#include "supple/json/json.h"
#include "supple/script_export.h"

using namespace supple;
using namespace supple::host;
namespace fs = std::filesystem;
namespace {
constexpr int kPatientScanMs = 120000;
constexpr int kShortScanMs = 2000;
struct ScanTest {
    fs::path dir;
    ScanOptions options;
    std::optional<std::string> previousLog;
    ScanTest() {
        char pattern[] = "/tmp/supple-scan-XXXXXX";
        const char* created = ::mkdtemp(pattern);
        REQUIRE(created);
        dir = created;
        options.cacheDirectory = dir / "cache";
        options.bridgeExecutable = BRIDGE_PATH;
        // A healthy scan may not race a deadline: the scanner child must
        // start, load the module and answer, and under a sanitizer on a
        // loaded machine that takes seconds (test_native_host.cpp). A test
        // of a deadline sets kShortScanMs only for what must not answer.
        options.timeoutMs = kPatientScanMs;
        if (const char* log = std::getenv("SUPPLE_SCAN_FIXTURE_LOG")) previousLog = log;
        REQUIRE(::setenv("SUPPLE_SCAN_FIXTURE_LOG", (dir / "calls").c_str(), 1) == 0);
    }
    ~ScanTest() {
        if (previousLog)
            ::setenv("SUPPLE_SCAN_FIXTURE_LOG", previousLog->c_str(), 1);
        else
            ::unsetenv("SUPPLE_SCAN_FIXTURE_LOG");
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path copy(const fs::path& source, const char* name) {
        const auto target = dir / name;
        fs::copy_file(source, target);
        return target;
    }
    // How often a scanner ran each mode of a fixture. `ended`: every one of them is over.
    std::map<int, int> calls(bool ended = true) {
        std::ifstream log(dir / "calls");
        std::map<int, int> counts;
        int mode;
        long pid;
        while (log >> mode >> pid) {
            ++counts[mode];
            if (!ended) continue;
            int status = 0;
            errno = 0;
            CHECK(::waitpid(static_cast<pid_t>(pid), &status, WNOHANG) == -1);
            CHECK(errno == ECHILD);  // scanners were reaped, not left as zombies
        }
        return counts;
    }
    fs::path bridgeScript(std::string_view body) {
        const auto script = dir / "scanner";
        REQUIRE(writeFileAtomic(script, "#!/bin/sh\n" + std::string(body)));
        fs::permissions(script, fs::perms::owner_all);
        options.bridgeExecutable = script;
        return script;
    }
};
void touch(const fs::path& path) {
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(1));
}
int callsOf(const std::map<int, int>& calls, int mode) {
    const auto found = calls.find(mode);
    return found == calls.end() ? 0 : found->second;
}
std::size_t fdCount() {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& file : fs::directory_iterator("/proc/self/fd")) ++count;
    return count;
}
}  // namespace

TEST_CASE("a scan that nobody waits for ends at once and remembers nothing of what it cut off") {
    ScanTest fixture;
    const std::vector<fs::path> paths{fixture.copy(SCAN_GOOD_PATH, "good.clap"),
                                      fixture.copy(SCAN_HANG_PATH, "hang.clap")};
    fixture.options.atOnce = 1;
    // Cancelled when the hanging one's module runs, long before its time is up.
    fixture.options.cancelled = [&] { return callsOf(fixture.calls(false), 2) > 0; };
    ScanReport report;
    const auto stopped = requireError(scan(paths, fixture.options, &report));
    CHECK(stopped.code == "host.scan.cancelled");
    CHECK(callsOf(fixture.calls(), 2) == 1);  // and its process is gone
    // What it had read stays known. What was cut off has not failed: it is read again.
    fixture.options.cancelled = {};
    fixture.options.timeoutMs = kShortScanMs;
    REQUIRE(scan(paths, fixture.options, &report));
    CHECK(report.cachedModules == 1);
    REQUIRE(report.failures.size() == 1);
    CHECK(report.failures[0].module.filename() == "hang.clap");
    CHECK_FALSE(report.failures[0].cached);
    CHECK(callsOf(fixture.calls(), 0) == 1);
}

TEST_CASE("supervised scan isolates entry crashes/hangs and caches results until touch") {
    ScanTest fixture;
    const std::vector<fs::path> paths{fixture.copy(SCAN_GOOD_PATH, "good.clap"),
                                      fixture.copy(SCAN_CRASH_PATH, "crash.clap"),
                                      fixture.copy(SCAN_HANG_PATH, "hang.clap")};
    const auto beforeFds = fdCount();
    // Neither the good module's scan nor the crash may race a deadline; a
    // hang outlasts any, so only its own scan has a short one.
    const std::vector<fs::path> goodAndCrash{paths[0], paths[1]};
    const std::vector<fs::path> hang{paths[2]};
    ScanReport report;
    auto first = requireValue(scan(goodAndCrash, fixture.options, &report));
    REQUIRE(first.size() == 1);
    CHECK(first.front().id == "com.suppleaudio.test.scan");
    REQUIRE(report.failures.size() == 1);
    CHECK(report.failures[0].reason.code == "host.scan.crashed");
    CHECK(report.failures[0].reason.message.find("signal 9") != std::string::npos);
    CHECK_FALSE(report.failures[0].cached);
    CHECK(report.cachedModules == 0);
    fixture.options.timeoutMs = kShortScanMs;
    auto hung = scan(hang, fixture.options, &report);
    fixture.options.timeoutMs = kPatientScanMs;
    REQUIRE(hung);
    CHECK(hung->empty());
    REQUIRE(report.failures.size() == 1);
    CHECK(report.failures[0].reason.code == "host.scan.timeout");
    CHECK(report.failures[0].reason.hint == "rescan to try it again, or repair or reinstall it");
    CHECK(report.failures[0].reason.message == "the plugin's scan timed out after 2000 ms");
    CHECK_FALSE(report.failures[0].cached);
    CHECK(report.cachedModules == 0);
    // The hang's short deadline starts at its spawn, so its scanner may not
    // have logged its module's entry by then: the checks that follow compare
    // with what the first scans left, and decide nothing by that race.
    const auto base = fixture.calls();
    CHECK(callsOf(base, 0) == 1);
    CHECK(callsOf(base, 1) == 1);
    CHECK(callsOf(base, 2) <= 1);
    auto second = requireValue(scan(paths, fixture.options, &report));
    REQUIRE(second.size() == 1);
    REQUIRE(report.failures.size() == 2);
    CHECK(report.cachedModules == 3);
    CHECK(report.failures[0].cached);
    CHECK(report.failures[1].cached);
    CHECK(fixture.calls() == base);
    fixture.options.bridgeExecutable = fixture.dir / "missing";
    REQUIRE(scan(paths, fixture.options, &report));
    CHECK(report.cachedModules == 3);
    REQUIRE(report.failures.size() == 2);
    CHECK(report.failures[0].cached);
    CHECK(report.failures[1].cached);
    CHECK(fixture.calls() == base);
    fixture.options.bridgeExecutable = BRIDGE_PATH;
    // A rescan someone asked for tries what failed again, and only that.
    fixture.options.retryFailed = true;
    REQUIRE(scan(goodAndCrash, fixture.options, &report));
    fixture.options.retryFailed = false;
    CHECK(report.cachedModules == 1);
    REQUIRE(report.failures.size() == 1);
    CHECK_FALSE(report.failures[0].cached);
    CHECK(callsOf(fixture.calls(), 0) == 1);
    CHECK(callsOf(fixture.calls(), 1) == 2);
    for (const auto& path : paths) touch(path);
    auto third = scan(goodAndCrash, fixture.options, &report);
    REQUIRE(third);
    CHECK(report.cachedModules == 0);
    fixture.options.timeoutMs = kShortScanMs;
    auto thirdHang = scan(hang, fixture.options, &report);
    fixture.options.timeoutMs = kPatientScanMs;
    REQUIRE(thirdHang);
    CHECK(report.cachedModules == 0);
    const auto again = fixture.calls();
    CHECK(callsOf(again, 0) == 2);
    CHECK(callsOf(again, 1) == 3);
    CHECK(callsOf(again, 2) >= callsOf(base, 2));
    CHECK(callsOf(again, 2) <= callsOf(base, 2) + 1);
    CHECK(fdCount() == beforeFds);
    for (const auto& file : fs::directory_iterator(fixture.options.cacheDirectory)) {
        auto text = requireValue(readTextFile(file.path()));
        auto json = requireValue(json::parse(text));
        CHECK(text == json::writeCanonical(json));
    }
}

TEST_CASE("the stock folder's modules are scanned afresh, never from the cache") {
    // The script player lists the scripts in its library: its file does not change when they do.
    // Skipped only without stock plug-ins: a stock folder without the player is a build that left
    // it out.
    const auto stock = stockPluginDir();
    if (!stock) {
        MESSAGE("skipped: no stock plugin folder");
        return;
    }
    const fs::path player = *stock / "Script Player.clap";
    REQUIRE_MESSAGE(fs::exists(player), player.string() << " is missing from the stock folder");
    ScanTest fixture;
    fixture.options.superviseAll = true;  // as a background plugin.scan does
    REQUIRE(scan(std::span<const fs::path>(&player, 1), fixture.options));
    std::error_code ec;
    CHECK((!fs::exists(fixture.options.cacheDirectory, ec) ||
           fs::is_empty(fixture.options.cacheDirectory, ec)));
}

TEST_CASE("a script player anywhere is scanned afresh, never from the cache") {
    // Its plugins are its library's scripts, which its file does not show.
    ScanTest fixture;
    const fs::path plain = fixture.copy(SCAN_GOOD_PATH, "plain.clap");
    const fs::path player = fixture.copy(SCAN_GOOD_PATH, "player.clap");
    std::ofstream(player, std::ios::app | std::ios::binary) << SUPPLE_SCRIPT_PLAYER_MARK;
    const std::vector<fs::path> paths{plain, player};
    ScanReport report;
    REQUIRE(scan(paths, fixture.options, &report));
    REQUIRE(scan(paths, fixture.options, &report));
    CHECK(report.cachedModules == 1);  // the plain copy only
}

TEST_CASE("scan canonicalizes and deduplicates aliases in search path order") {
    ScanTest fixture;
    const auto good = fixture.copy(SCAN_GOOD_PATH, "good.clap");
    const auto alias = fixture.dir / "alias.clap";
    fs::create_symlink(good, alias);
    const std::vector<fs::path> paths{alias, good, fixture.dir};
    auto result = requireValue(scan(paths, fixture.options));
    REQUIRE(result.size() == 1);
    CHECK(result.front().path == fs::canonical(good));
    CHECK(fixture.calls()[0] == 1);
}

TEST_CASE("a folder that cannot be opened hides no module beside it") {
    ScanTest fixture;
    fs::create_directories(fixture.dir / "acme");
    fs::create_directories(fixture.dir / "closed");
    fixture.copy(SCAN_GOOD_PATH, "acme/good.clap");
    setFolderHookForTesting([](const fs::path& folder) {
        return folder.filename() == "closed"
                   ? std::make_error_code(std::errc::operation_not_permitted)
                   : std::error_code{};
    });
    const auto found = scan(std::span(&fixture.dir, 1), fixture.options);
    setFolderHookForTesting({});
    CHECK(requireValue(found).size() == 1);
}

TEST_CASE("invalid cache metadata causes a fresh scan") {
    ScanTest fixture;
    const auto good = fixture.copy(SCAN_GOOD_PATH, "good.clap");
    REQUIRE(scan(std::span<const fs::path>(&good, 1), fixture.options));
    const auto recordPath = fs::directory_iterator(fixture.options.cacheDirectory)->path();
    auto text = requireValue(readTextFile(recordPath));
    auto record = requireValue(json::parse(text));
    record["reply"]["plugins"].asArray().front()["instrument"] = 42;
    REQUIRE(writeFileAtomic(recordPath, json::writeCanonical(record)));
    ScanReport report;
    auto result = requireValue(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
    CHECK(result.size() == 1);
    CHECK(report.cachedModules == 0);
    CHECK(fixture.calls()[0] == 2);
}

TEST_CASE("scan caches invalid and excessive child output without losing healthy modules") {
    for (const bool excessive : {false, true}) {
        ScanTest fixture;
        const auto good = fixture.copy(SCAN_GOOD_PATH, "good.clap");
        fixture.bridgeScript(excessive ? "while :; do printf '12345678901234567890'; done\n"
                                       : "printf 'not JSON'\n");
        fixture.options.maxOutputBytes = 128;
        ScanReport report;
        auto result =
            requireValue(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
        CHECK(result.empty());
        REQUIRE(report.failures.size() == 1);
        CHECK(report.failures[0].reason.code ==
              (excessive ? "host.scan.output_limit" : "host.scan.invalid_output"));
        fixture.options.bridgeExecutable = BRIDGE_PATH;
        fixture.options.maxOutputBytes = 1u << 20;
        auto cached =
            requireValue(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
        CHECK(cached.empty());
        REQUIRE(report.failures.size() == 1);
        CHECK(report.failures[0].cached);
        CHECK(fixture.calls().empty());
        touch(good);
        auto retried =
            requireValue(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
        CHECK(retried.size() == 1);
        CHECK(report.failures.empty());
    }
}

TEST_CASE("scan kills descendants retaining stdout at its deadline") {
    struct Subreaper {
        int previous = 0;
        Subreaper() {
            REQUIRE(::prctl(PR_GET_CHILD_SUBREAPER, &previous) == 0);
            REQUIRE(::prctl(PR_SET_CHILD_SUBREAPER, 1) == 0);
        }
        ~Subreaper() { ::prctl(PR_SET_CHILD_SUBREAPER, previous); }
    } subreaper;
    ScanTest fixture;
    const auto good = fixture.copy(SCAN_GOOD_PATH, "good.clap");
    // The descendant outlives every deadline the case may reach (the 120 s
    // rung included): a `sleep 60` would end first, and the scan would return
    // its output instead of timing out. The scan kills it at the deadline.
    fixture.bridgeScript("sleep 600 &\necho $! > '" + (fixture.dir / "descendant").string() +
                         "'\nexit 0\n");
    // The deadline is what ends this scan and starts at its spawn, so the
    // script must have written its pid by then. A start slower than the short
    // deadline leaves nothing to examine (the scan itself behaved), so it is
    // asked again with a longer one; touching drops the cached failure.
    const auto pidFile = fixture.dir / "descendant";
    long pid = 0;
    for (const int ms : {kShortScanMs, 20000, kPatientScanMs}) {
        fixture.options.timeoutMs = ms;
        fs::remove(pidFile);
        ScanReport report;
        auto result = scan(std::span<const fs::path>(&good, 1), fixture.options, &report);
        REQUIRE(result);
        REQUIRE(report.failures.size() == 1);
        // No wall-clock assertion: the reported deadline is the behavior under test.
        CHECK(report.failures[0].reason.code == "host.scan.timeout");
        auto text = readTextFile(pidFile);
        if (text && !text->empty() && text->back() == '\n') {
            pid = std::stol(*text);
            break;
        }
        touch(good);
    }
    REQUIRE(pid > 0);
    int status = 0;
    REQUIRE(::waitpid(static_cast<pid_t>(pid), &status, 0) == pid);
    CHECK(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGKILL);
}

TEST_CASE("modules are read at once, and the list keeps the order of the search path") {
    ScanTest fixture;
    const std::vector<fs::path> files{fixture.copy(SCAN_GOOD_PATH, "a.clap"),
                                      fixture.copy(FIXTURE_CLAP_PATH, "b.clap"),
                                      fixture.copy(SCAN_GOOD_PATH, "c.clap")};
    // Each child waits for all three to have started: read one after another, the first would
    // wait until its deadline.
    fixture.bridgeScript("touch '" + fixture.dir.string() + "/started.'$$\n" + "while [ $(ls '" +
                         fixture.dir.string() +
                         "' | grep -c '^started') -lt 3 ]; do sleep 0.01; done\n" + "exec '" +
                         std::string(BRIDGE_PATH) + "' \"$@\"\n");
    fixture.options.atOnce = 3;
    ScanReport report;
    const auto found = requireValue(scan(files, fixture.options, &report));
    CHECK(report.failures.empty());
    REQUIRE(found.size() > 2);
    CHECK(found.front().path == files[0]);
    CHECK(found[1].path == files[1]);
    CHECK(found.back().path == files[2]);
}

TEST_CASE("missing scan bridge warns and preserves catalogue; explicit test hook bypasses cache") {
    ScanTest fixture;
    const auto good = fixture.copy(SCAN_GOOD_PATH, "good.clap");
    fixture.options.bridgeExecutable = fixture.dir / "missing";
    ScanReport report;
    auto fallback =
        requireValue(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
    CHECK(fallback.size() == 1);
    REQUIRE(report.warnings.size() == 1);
    CHECK(report.warnings[0].code == "host.scan.unsupervised");
    fixture.options.bridgeExecutable = fixture.dir;
    REQUIRE(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
    REQUIRE(report.warnings.size() == 1);
    CHECK(report.warnings[0].code == "host.scan.unsupervised");
    fixture.options.forceInProcess = true;
    auto local = requireValue(scan(std::span<const fs::path>(&good, 1), fixture.options, &report));
    CHECK(local.size() == 1);
    CHECK(report.warnings.empty());
    CHECK_FALSE(fs::exists(fixture.options.cacheDirectory));
}

TEST_CASE("VST3 scan bundle cache includes binary and metadata timestamps") {
    ScanTest fixture;
    const auto bundle = fixture.dir / "test-vst3.vst3";
    fs::copy(FIXTURE_VST3_PATH, bundle, fs::copy_options::recursive);
    ScanReport report;
    auto first =
        requireValue(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    CHECK_FALSE(first.empty());
    CHECK(report.failures.empty());
    auto second = scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report);
    REQUIRE(second);
    CHECK(report.cachedModules == 1);
    touch(bundle / "Contents/x86_64-linux/test-vst3.so");
    REQUIRE(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    CHECK(report.cachedModules == 0);
    touch(bundle / "Contents/Resources/moduleinfo.json");
    REQUIRE(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    CHECK(report.cachedModules == 0);
    // Linked architecture folders are valid bundles. Follow them while avoiding
    // directory cycles, and include changes to their actual binaries in the key.
    const auto architecture = bundle / "Contents/x86_64-linux";
    fs::rename(architecture, fixture.dir / "binaries");
    fs::create_directory_symlink(fixture.dir / "binaries", architecture);
    fs::create_directory_symlink(bundle, bundle / "Contents/cycle");
    REQUIRE(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    touch(architecture / "test-vst3.so");
    REQUIRE(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    CHECK(report.cachedModules == 0);
    const auto installed = fixture.dir / "test-vst3";
    fs::rename(bundle, installed);
    fs::create_directory_symlink(installed, bundle);
    auto linked =
        requireValue(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    CHECK_FALSE(linked.empty());
    REQUIRE(report.failures.empty());
    CHECK(linked.front().path == bundle);
    REQUIRE(Instance::create(linked.front(), HostIdentity{}));
    REQUIRE(scan(std::span<const fs::path>(&bundle, 1), fixture.options, &report));
    CHECK(report.cachedModules == 1);
}

TEST_CASE("scan reply rejects incomplete metadata and foreign module paths") {
    PluginInfo info;
    info.id = "com.suppleaudio.test.scan";
    info.path = "/tmp/test.clap";
    auto reply = scanReply(std::vector<PluginInfo>{info});
    REQUIRE(parseScanReply(reply, info.path));
    reply["plugins"].asArray().front()["path"] = "/tmp/other.clap";
    CHECK_FALSE(parseScanReply(reply, info.path));
    reply["plugins"].asArray().front()["path"] = info.path.string();
    reply["plugins"].asArray().front().asObject().erase("instrument");
    CHECK_FALSE(parseScanReply(reply, info.path));
}

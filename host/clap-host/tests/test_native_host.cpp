// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <array>
#include <filesystem>
#include <vector>
#include "../src/scan.h"
#include "supple/host/app_paths.h"
#include "supple/host/bridge.h"
#include "supple/host/scan.h"
using namespace supple;
using namespace supple::host;
namespace fs = std::filesystem;
namespace {
struct WorkDir {
    fs::path path;
    explicit WorkDir(const char* name) {
        // Atomic creation also isolates runs in separate PID namespaces that
        // share a temp directory (parallel sanitizer presets in the sandbox).
        for (std::size_t index = 0;; ++index) {
            auto candidate =
                fs::temp_directory_path() / (std::string(name) + "-" + std::to_string(index));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
    }
    ~WorkDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
}  // namespace
TEST_CASE("the agent skill and the interface fonts ship beside the binary") {
    const auto fonts = fontsDir();
    REQUIRE(fonts);
    CHECK(fs::is_regular_file(*fonts / "Inter-Regular.ttf"));
    const auto skill = skillDir();
    REQUIRE(skill);
    CHECK(fs::is_regular_file(*skill / "SKILL.md"));
    for (const auto* name :
         {"stolen-eighth.lua", "glasshouse/mouth.lua", "house-on-the-water/skater.lua",
          "house-on-the-water/water-piano.lua", "house-on-the-water/water-piano.instrument",
          "show-of-hands/ovation.instrument", "nobody-moves/hush.instrument",
          "nobody-moves/hush.lua", "nobody-moves/pressure.lua", "rainbell/rainbell.lua",
          "afterimage/afterimage.lua", "threadwood/threadwood.lua", "ripple-loom/wheel.cpp",
          "ripple-loom/reed.lua", "ripple-loom/answer.lua"})
        CHECK(fs::is_regular_file(*skill / "examples" / name));
}

TEST_CASE("an upgrade skips a stale bundled binary but keeps explicit third-party paths") {
    const fs::path stock("clap"), readers("sessions"), external("elsewhere");
    const fs::path file("Instrument.clap");
    const std::vector<fs::path> publicOnly{external / file, stock / file, stock / "Current.clap"};
    auto modules = publicOnly;
    omitRetiredCopies(modules, stock, readers);
    CHECK(modules == publicOnly);
    modules.push_back(readers / file);
    omitRetiredCopies(modules, stock, readers);
    const std::vector<fs::path> both{external / file, stock / "Current.clap", readers / file};
    CHECK(modules == both);
}

TEST_CASE("a missing bridge is named when a background scan needs it") {
    ScanOptions options;
    options.bridgeExecutable = fs::path(BRIDGE_PATH) / "missing";
    options.superviseAll = true;
    auto result = scan({}, options);
    REQUIRE_FALSE(result);
    CHECK(result.error().code == "host.scan.unsupervised");
    CHECK(result.error().path == "/bridge");
    CHECK(result.error().message == "a background scan needs the plugin bridge");
    CHECK(result.error().hint ==
          "install the bridge beside the application, or scan in the foreground");
}
TEST_CASE("a plug-in that crashes or hangs its scan is a failure, remembered until it changes") {
    WorkDir work("supple-native-scan");
    const std::vector<fs::path> modules{SCAN_GOOD_PATH, SCAN_CRASH_PATH, SCAN_HANG_PATH};
    ScanOptions options;
    options.bridgeExecutable = BRIDGE_PATH;
    options.cacheDirectory = work.path / "cache";
    options.superviseAll = true;
    ScanReport report;
    // Neither the good plugin's scan nor the crash may race a deadline: under
    // a sanitizer on a loaded machine the helper can take seconds to start.
    options.timeoutMs = 120000;
    const std::vector<fs::path> goodAndCrash{modules[0], modules[1]};
    auto first = requireValue(scan(goodAndCrash, options, &report));
    CHECK(first.size() == 1);
    REQUIRE(report.failures.size() == 1);
    CHECK(report.failures[0].reason.code == "host.scan.crashed");
    // A hang outlasts any deadline, so a short one decides nothing by the clock.
    options.timeoutMs = 2000;
    const std::vector<fs::path> hang{modules[2]};
    auto second = requireValue(scan(hang, options, &report));
    CHECK(second.empty());
    REQUIRE(report.failures.size() == 1);
    CHECK(report.failures[0].reason.code == "host.scan.timeout");
    // All three are cached: none is scanned again.
    REQUIRE(scan(modules, options, &report));
    CHECK(report.cachedModules == 3);
}
TEST_CASE("native VST3 bundle scanning is supervised and cached") {
    const fs::path module = FIXTURE_VST3_PATH;
    ScanOptions options;
    options.bridgeExecutable = BRIDGE_PATH;
    options.superviseAll = true;
    WorkDir work("supple-native-vst3-scan");
    options.cacheDirectory = work.path;
    ScanReport report;
    auto result = requireValue(scan(std::span<const fs::path>(&module, 1), options, &report));
    CHECK_FALSE(result.empty());
    CHECK(report.failures.empty());
    REQUIRE(scan(std::span<const fs::path>(&module, 1), options, &report));
    CHECK(report.cachedModules == 1);
}
TEST_CASE("scan does not populate the process-wide bridge executable") {
    struct RestoreBridge {
        fs::path previous = bridgeExecutable();
        ~RestoreBridge() { setBridgeExecutable(std::move(previous)); }
    } restore;
    setBridgeExecutable({});
    REQUIRE(bridgeExecutable().empty());

    WorkDir work("supple-scan-no-bridge-mutation");
    const fs::path module = SCAN_GOOD_PATH;
    ScanOptions options;
    options.cacheDirectory = work.path / "cache";
    options.superviseAll = true;
    options.timeoutMs = 120000;
    ScanReport report;
    auto result = requireValue(scan(std::span<const fs::path>(&module, 1), options, &report));
    CHECK(result.size() == 1);
    CHECK(report.warnings.empty());
    CHECK(report.failures.empty());
    CHECK(bridgeExecutable().empty());
}

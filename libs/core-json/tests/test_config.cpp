// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/json/config.h>
#include <supple/json/json.h>
#include <supple/test/result.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

using namespace supple;
namespace fs = std::filesystem;

namespace {

struct Folder {
    fs::path path = fs::temp_directory_path() /
                    ("supple-config-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// Settings of one list; entries that are not whole numbers are skipped.
json::Loaded<std::vector<std::int64_t>> load(const fs::path& file) {
    return json::loadConfig(
        file, "app.sizes/1.2", std::vector<std::int64_t>{7},
        [](const json::Value& doc, std::vector<std::int64_t>& sizes, std::vector<Error>& problems) {
            sizes.clear();
            for (const json::Value& v : doc.find("sizes")->asArray()) {
                if (v.isInt())
                    sizes.push_back(v.asInt());
                else
                    problems.push_back(Error("sizes.size", "a size is a whole number", "/sizes"));
            }
        });
}

}  // namespace

TEST_CASE("a settings file gives the defaults when it is missing and what it holds when saved") {
    const Folder dir;
    const fs::path file = dir.path / "app" / "sizes.json";
    CHECK(load({}));
    CHECK(*load(file) == std::vector<std::int64_t>{7});
    REQUIRE(json::saveConfig({}, json::Value::object()));  // no file: nothing is kept
    REQUIRE(json::saveConfig(
        file, requireValue(json::parse(R"({"sizes":[1,2],"schema":"app.sizes/1.2"})"))));
    const auto loaded = load(file);
    CHECK(loaded);
    CHECK(loaded->size() == 2);
    CHECK(loaded.copy.empty());
    CHECK_FALSE(fs::exists(dir.path / "app" / "sizes.json.bak"));
}

TEST_CASE("a settings file of an earlier minor version is read; one of another version is not") {
    const Folder dir;
    const fs::path file = dir.path / "sizes.json";
    auto with = [&](const std::string& schema) {
        REQUIRE(writeFileAtomic(file, R"({"schema":")" + schema + R"(","sizes":[1]})"));
        return load(file);
    };
    const std::vector<std::int64_t> saved{1}, defaults{7};
    for (const char* ours : {"app.sizes/1.0", "app.sizes/1.2"}) {
        CHECK(with(ours));
        CHECK(*with(ours) == saved);
    }
    // The format this one replaced: the defaults, and nothing to say.
    CHECK(with("app.sizes/0.9"));
    CHECK(*with("app.sizes/0.9") == defaults);
    for (const char* newer : {"app.sizes/1.3", "app.sizes/1.10", "app.sizes/2.0"}) {
        const auto loaded = with(newer);
        REQUIRE_FALSE(loaded);
        CHECK(loaded.error().code == "config.newer");
        CHECK(loaded.error().message.find(newer) != std::string::npos);
        CHECK(*loaded == defaults);
    }
    for (const char* other : {"app.colours/1.2", "app.sizes", "app.sizes/1", "app.sizes/1.x", ""}) {
        const auto loaded = with(other);
        REQUIRE_FALSE(loaded);
        CHECK(loaded.error().code == "config.schema");
        CHECK(*loaded == defaults);
    }
}

TEST_CASE("what a settings file holds and the app cannot use is named, skipped and kept") {
    const Folder dir;
    const fs::path file = dir.path / "sizes.json";
    const std::string mixed = R"({"schema":"app.sizes/1.2","sizes":[1,"two",3,null]})";
    REQUIRE(writeFileAtomic(file, mixed));
    auto loaded = load(file);
    CHECK(*loaded == std::vector<std::int64_t>{1, 3});
    REQUIRE(loaded.problems.size() == 2);
    CHECK(loaded.error().code == "sizes.size");
    CHECK(loaded.error().message == "sizes.json: a size is a whole number");
    CHECK(loaded.copy == dir.path / "sizes.json.bak");
    CHECK(requireValue(readTextFile(loaded.copy)) == mixed);

    // The same file again needs no other copy; a different one keeps both.
    CHECK(load(file).copy == loaded.copy);
    CHECK_FALSE(fs::exists(dir.path / "sizes.json.2.bak"));
    REQUIRE(writeFileAtomic(file, "{"));
    loaded = load(file);
    REQUIRE_FALSE(loaded);
    CHECK(loaded.error().code == "config.json");
    CHECK(loaded.copy == dir.path / "sizes.json.2.bak");
    CHECK(requireValue(readTextFile(dir.path / "sizes.json.bak")) == mixed);
}

TEST_CASE("a settings file that cannot be read is a problem, not a missing file") {
    const Folder dir;
    const fs::path file = dir.path / "sizes.json";
    fs::create_directories(file);  // a folder in its place
    const auto loaded = load(file);
    REQUIRE_FALSE(loaded);
    CHECK(loaded.error().code == "config.read");
    CHECK(*loaded == std::vector<std::int64_t>{7});
    CHECK(loaded.copy.empty());
}

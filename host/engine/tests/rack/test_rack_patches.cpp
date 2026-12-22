// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The factory rack patches (modules/patches, docs/specs/rack.md#modules-as-files): each
// is a canonical rack preset of stock modules that loads into a fresh rack
// without a warning and, played as a user would play it, sounds without
// going over full scale. An instrument patch hears notes from its track, an
// effect a saw sent into its In, and a self-playing one the song running.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "rack/rack_patches_support.h"

TEST_CASE("factory rack patches: canonical, stock only, and named once each") {
    const auto& patches = rack::factoryPatches();
    REQUIRE_FALSE(patches.empty());
    std::set<std::string> names;
    for (const rack::FactoryPatch& p : patches) {
        CAPTURE(p.file);
        auto doc = requireValue(json::parse(p.text));
        // As rack.preset.save writes it: identical content, identical bytes.
        CHECK(json::writeCanonical(doc) + "\n" == std::string(p.text));
        CHECK(doc["schema"].asString() == "supple.rack-preset/1.0");
        const std::string name = doc["name"].asString();
        CHECK(names.insert(name).second);
        const json::Value* description = doc.find("description");
        CHECK((description && description->isString() && !description->asString().empty()));
        CHECK(doc.find("sources") == nullptr);
        std::set<std::size_t> heard;
        const auto& modules = doc["modules"].asArray();
        for (std::size_t i = 0; i < modules.size(); ++i) {
            const auto& m = modules[i];
            const std::string type = m.find("type")->asString();
            CHECK_MESSAGE(type.rfind("com.suppleaudio.rack.", 0) == 0, type);
            CHECK(type != "com.suppleaudio.rack.plugin");
            if (const auto* params = m.find("params")) CHECK(params->find("oversample") == nullptr);
            // Join reuses the rack's own I/O. Its knobs keep their
            // existing settings, so the patch must balance itself upstream.
            if (type == model::kInModule || type == model::kOutModule)
                CHECK(m.find("params") == nullptr);
            if (type == model::kOutModule) heard.insert(i);
        }
        REQUIRE_MESSAGE(heard.size() == 1, name << " must have one Out");
        // Include modulation cables and cycles. No unconnected voice,
        // detector or control should be left over from authoring.
        const auto& cables = doc["cables"].asArray();
        std::size_t reached = 0;
        while (reached != heard.size()) {
            reached = heard.size();
            for (const auto& c : cables) {
                const auto from = static_cast<std::size_t>(c.find("from")->find("module")->asInt());
                const auto to = static_cast<std::size_t>(c.find("to")->find("module")->asInt());
                REQUIRE(from < modules.size());
                REQUIRE(to < modules.size());
                if (heard.contains(to)) heard.insert(from);
            }
        }
        for (std::size_t i = 0; i < modules.size(); ++i)
            CHECK_MESSAGE(heard.contains(i), name << " has no path from module " << i << " to Out");
    }
}

TEST_CASE("factory rack patches: each of the first half loads and plays under full scale") {
    const auto& patches = rack::factoryPatches();
    const std::size_t mid = patches.size() / 2;
    for (std::size_t i = 0; i < mid; ++i) playsUnderFullScale(patches[i]);
}

TEST_CASE("factory rack patches: full-velocity chords and simultaneous drums leave headroom") {
    // The standard phrase misses coincident attacks across all six drum pads
    // and the aligned partials of wide, octave-doubled keyboard voicings.
    struct Accent {
        const char* patch;
        const char* chord;
    };
    constexpr Accent accents[] = {
        {"Tin Parade", "[C3 D3 E3 F3 G3 A3]"},
        {"Felt & Nickel", "[F#3 F#4 C#5 F#5 Bb5 C#6 F#6 Bb6]"},
        {"Ink Wash", "[D2 G2 C3 F3 Bb3 C4 E4 A4]"},
        {"Weather Vane", "[D3 F#3 A3 C#4]"},
    };
    for (const auto& accent : accents) {
        const std::string name = accent.patch;
        CAPTURE(name);
        Fixture f;
        f.run("rack.add", "{}");
        const std::string score =
            std::string("voice touch vel 127; 1: ") + accent.chord + ":q r:h.";
        f.run("item.add", json::writeCanonical(json::Value::object(
                              {{"track", "tr_1"}, {"position", 0}, {"notation", score}})));
        f.run("rack.preset.load",
              json::writeCanonical(json::Value::object({{"rack", "rk_1"}, {"name", name}})));
        auto report = f.run("analyze.track", R"({"track":"tr_1","end_beat":2})");
        auto& level = report["loudness"];
        CHECK(level["sample_peak_dbfs"].asDouble() > kSilentDbfs);
        CHECK(level["sample_peak_dbfs"].asDouble() <= kCeilingDbfs);
        CHECK(level["true_peak_dbtp"].asDouble() <= kCeilingDbfs);
    }
}

TEST_CASE("factory rack patches: a saved preset of the name wins, and they are not deleted") {
    const auto& patches = rack::factoryPatches();
    REQUIRE_FALSE(patches.empty());
    const std::string name = json::parse(patches.front().text)->find("name")->asString();
    Fixture f;
    f.run("track.add", R"({"name": "Patch"})");
    f.run("rack.add", R"({"track": "tr_1"})");
    auto args = json::Value::object({{"name", name}});
    auto refused = requireError(f.bus->execute({"rack.preset.delete", args, origin}));
    CHECK(refused.code == "rack.preset_factory");
    // Saved under the factory patch's name, the user's version is the one listed and loaded.
    f.run("module.add", R"({"rack": "rk_1", "type": "vca", "label": "Mine"})");
    args["rack"] = "rk_1";
    f.run("rack.preset.save", json::writeCanonical(args));
    json::Value listed = f.run("rack.preset.list", R"({})");
    int rows = 0;
    for (const auto& row : listed["presets"].asArray())
        if (row.find("name")->asString() == name) {
            ++rows;
            CHECK(row.find("factory") == nullptr);
            CHECK(row.find("path") != nullptr);
        }
    CHECK(rows == 1);
    CHECK(f.run("rack.preset.list", R"({"factory": true})")["presets"].asArray().size() ==
          patches.size() - 1);
    // Deleting the user's version brings the factory patch back.
    auto del = json::Value::object({{"name", name}});
    f.run("rack.preset.delete", json::writeCanonical(del));
    CHECK(f.run("rack.preset.list", R"({"factory": true})")["presets"].asArray().size() ==
          patches.size());
}

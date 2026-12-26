// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <fstream>
#include <string>
#include <vector>

#include "app/record_targets.h"
#include "app_rig.h"
#include "supple/base/ascii.h"
#include "supple/base/files.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
struct TargetRig : AppRig {
    const std::filesystem::path folder = root.path / "rec";
    TargetRig() { std::filesystem::create_directories(folder); }

    void track(const std::string& name, const std::string& fields) {
        run("track.add", json::Value::object({{"name", name}}));
        const auto id = "tr_" + std::to_string(++tracks);
        run("track.set", R"({"track":")" + id + R"(",)" + fields + "}");
    }
    std::vector<RecordTarget> targets(const std::vector<std::string>& ports = {}) {
        return recordTargets(app->head(), folder, ports);
    }
    void occupy(const std::string& name) { std::ofstream(folder / name) << "x"; }
    int tracks = 0;
};
}  // namespace

TEST_CASE_FIXTURE(TargetRig, "recording targets: every armed track with an input, and only those") {
    track("Vocal", R"("armed":true,"record_input":[3,4])");
    track("Idle", R"("record_input":[1])");
    track("No input", R"("armed":true)");
    const auto found = targets();
    REQUIRE(found.size() == 1);
    CHECK(found[0].track == model::Id{model::Kind::Track, 1});
    CHECK(found[0].inputs == std::vector<int>{2, 3});  // counted from 0
    CHECK(found[0].file == folder / "Vocal-1.wav");
    CHECK_FALSE(found[0].midi);
    CHECK_FALSE(found[0].output);
}

TEST_CASE_FIXTURE(TargetRig, "recording targets: an armed master records its output") {
    run("track.set", R"({"track":"tr_0","armed":true})");
    const auto found = targets();
    REQUIRE(found.size() == 1);
    CHECK(found[0].output);
    CHECK(found[0].inputs.empty());
}

TEST_CASE_FIXTURE(TargetRig, "recording targets: a name is free only when nothing there uses it") {
    track("Lead vox", R"("armed":true,"record_input":[1])");
    track("lead VOX", R"("armed":true,"record_input":[2])");
    occupy("Lead-vox-1.wav");
    occupy("Lead-vox-2.rec.json");
    occupy("Lead-vox-3.midi.jsonl");
    occupy("Lead-vox-4.audio.jsonl");
    std::error_code ec;
    std::filesystem::create_symlink(folder / "gone", folder / "Lead-vox-5.wav", ec);
    if (ec) occupy("Lead-vox-5.wav");  // no permission for links here
    const auto found = targets();
    REQUIRE(found.size() == 2);
    CHECK(found[0].file == folder / "Lead-vox-6.wav");
    // Names that differ in case only are one file on some systems.
    CHECK(ascii::lower(found[1].file.filename().string()) != "lead-vox-6.wav");
}

TEST_CASE_FIXTURE(TargetRig, "recording targets: a very long name is cut, and stays the track's") {
    const std::string name(300, 'a');
    track(name + " left", R"("armed":true,"record_input":[1])");
    track(name + " right", R"("armed":true,"record_input":[2])");
    const auto found = targets();
    REQUIRE(found.size() == 2);
    const std::string stem = name.substr(0, 100);
    CHECK(found[0].file == folder / (stem + "-1.wav"));
    CHECK(found[1].file == folder / (stem + "-2.wav"));
    // Every file of a recording fits, and so do the temporary ones writeFileAtomic makes.
    for (const char* extension : {"-1.wav", "-1.rec.json", "-1.audio.jsonl", "-1.midi.jsonl"})
        CHECK(writeFileAtomic(folder / (stem + extension), "x"));
}

TEST_CASE_FIXTURE(TargetRig, "recording targets: the MIDI modes record notes other tracks send") {
    track("Chords", R"("name":"Chords")");
    track("Synth", R"("armed":true,"record_mode":"midi_overdub")");
    CHECK(targets().empty());
    run("route.add", R"({"from":"tr_1","to":"tr_2","midi":{}})");
    const auto found = targets();
    REQUIRE(found.size() == 1);
    REQUIRE(found[0].midi);
    CHECK(found[0].midi->routed);
    CHECK(found[0].midi->ports == 0);  // no device
    CHECK(found[0].file == folder / "Synth-1.midi.jsonl");
    run("track.set", R"({"track":"tr_2","record_mode":"input"})");
    CHECK(targets().empty());
}

TEST_CASE_FIXTURE(TargetRig, "recording targets: a numbered device is the one there is") {
    track("First", R"x("armed":true,"record_midi":"Keys (1)")x");
    track("Second", R"x("armed":true,"record_midi":"Keys (2)")x");
    const auto heard = [&](const std::vector<std::string>& ports) {
        std::vector<std::uint64_t> out;
        for (const RecordTarget& target : targets(ports)) out.push_back(target.midi->ports);
        return out;
    };
    CHECK(heard({"Keys (1)", "Keys (2)"}) == std::vector<std::uint64_t>{0b01, 0b10});
    // Alone it has no number, and one of the tracks records it.
    CHECK(heard({"Keys"}) == std::vector<std::uint64_t>{0b1, 0});
    run("track.set", R"({"track":"tr_1","record_midi":""})");
    CHECK(heard({"Pads", "Keys"}).back() == 0b10);
}

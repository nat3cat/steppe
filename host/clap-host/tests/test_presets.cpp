// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The presets a plug-in has of its own: what is found, and that loading one gives the state the
// plug-in would save.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "../src/platform.h"
#include "../src/preset_reading.h"
#include "host_fixture.h"
#include "preset_files.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/host/presets.h"

using namespace supple;
using namespace supple::host;
namespace fs = std::filesystem;
using namespace preset_files;
using Kind = NativePreset::Kind;

namespace {

struct Folder {
    fs::path path = fs::temp_directory_path() / ("presets-" + uniqueFileTag());
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path write(const fs::path& name, const std::string& text) const {
        const fs::path file = (path / name).make_preferred();
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
        return file;
    }
};

std::string classOf(const PluginInfo& info) { return info.id.substr(5); }

// The two halves of a saved VST3 state.
std::pair<std::string, std::string> halves(const std::vector<std::uint8_t>& state) {
    const std::size_t component = state[8] | (state[9] << 8);
    const std::string all(state.begin() + 16, state.end());
    return {all.substr(0, component), all.substr(component)};
}

PluginInfo presetFixture(const std::string& id) {
    const fs::path path = FIXTURE_PRESETS_PATH;
    ScanOptions options;
    options.forceInProcess = true;
    for (auto& p : requireValue(scan(std::span(&path, 1), options)))
        if (p.id == id) return p;
    FAIL("no ", id);
    return {};
}
PresetScanOptions patient() {
    PresetScanOptions options;
    options.bridgeExecutable = BRIDGE_PATH;
    options.timeoutMs = 120000;
    return options;
}
float level(Instance& bank) {
    const auto state = requireValue(bank.saveState());
    REQUIRE(state.size() == sizeof(float));
    float value = 0;
    std::memcpy(&value, state.data(), sizeof value);
    return value;
}
const NativePreset& named(const PresetListing& listing, const std::string& name) {
    const auto it = std::ranges::find(listing.presets, name, &NativePreset::name);
    REQUIRE(it != listing.presets.end());
    return *it;
}

}  // namespace

TEST_CASE("a .vstpreset file loads as the state its plug-in saves") {
    const Folder folder;
    const auto info = findVst3("Test VST3 Separate Gain");
    const auto source = create(info);
    REQUIRE(source->setParam(1, 0.8125));
    const auto saved = requireValue(source->saveState());
    const auto [component, controller] = halves(saved);
    REQUIRE_FALSE(component.empty());
    REQUIRE_FALSE(controller.empty());
    const auto file = folder.write("Loud.vstpreset",
                                   vstPreset(classOf(info), {{"Comp", component},
                                                             {"Cont", controller},
                                                             {"Info", "<?xml version=\"1.0\"?>"}}));
    CHECK(requireValue(readVstPreset(file, info)) == saved);
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        const auto instance = create(info, isolated);
        CHECK(requireValue(instance->saveState()) != saved);
        REQUIRE(
            instance->loadPreset({.kind = Kind::VstFile, .location = platform::pathText(file)}));
        CHECK(requireValue(instance->saveState()) == saved);
        CHECK(requireValue(instance->paramValue(1)) == 0.8125);
    }
}

TEST_CASE("a file that is no preset of the plug-in is refused, and leaves it as it was") {
    const Folder folder;
    const auto info = findVst3("Test VST3 Gain");
    const std::string whole = vstPreset(classOf(info), {{"Comp", number(0, 8)}});
    const auto instance = create(info);
    const auto before = requireValue(instance->saveState());
    const auto refused = [&](const std::string& bytes) {
        const auto file = folder.write("Some.vstpreset", bytes);
        const auto loaded =
            instance->loadPreset({.kind = Kind::VstFile, .location = platform::pathText(file)});
        REQUIRE_FALSE(loaded);
        CHECK(requireValue(instance->saveState()) == before);
        return loaded.error();
    };
    CHECK(refused(vstPreset(classOf(findVst3("Test VST3 Sine")), {{"Comp", number(0, 8)}}))
              .message.find("preset of another plug-in, not of Test VST3 Gain") !=
          std::string::npos);
    CHECK(refused(vstPreset(classOf(info), {{"Prog", "one"}})).message.find("one program") !=
          std::string::npos);
    for (std::size_t length = 0; length < whole.size(); ++length)
        CHECK(refused(whole.substr(0, length)).code == "host.preset_file");
    // Offsets and sizes that point outside the file, or wrap around.
    for (const std::size_t at : {std::size_t{40}, whole.size() - 16, whole.size() - 8}) {
        std::string wrong = whole;
        wrong.replace(at, 8, number(~std::uint64_t{0} - 4, 8));
        CHECK(refused(wrong).code == "host.preset_file");
    }
    CHECK(refused("VST3").code == "host.preset_file");
}

TEST_CASE("the presets of a VST3 are found where every host keeps them") {
    const Folder user, shared;
    auto info = findVst3("Test VST3 Gain");
    info.name = "Gain: Two/Three";  // as in a path: Gain_ Two_Three
    const std::string ours = vstPreset(classOf(info), {{"Comp", number(0, 8)}});
    const fs::path place = fs::path("Supple Audio") / "Gain_ Two_Three";
    const auto mine = user.write(place / "Mine.vstpreset", ours);
    user.write(place / "Bass/Deep/Low.VSTPRESET", ours);
    user.write(place / "Bass/High.vstpreset", ours);
    user.write(place / "notes.txt", ours);
    user.write(place / "Other.vstpreset",
               vstPreset(classOf(findVst3("Test VST3 Sine")), {{"Comp", number(0, 8)}}));
    user.write(fs::path("Supple Audio") / "Gain" / "Elsewhere.vstpreset", ours);
    shared.write(place / "Shipped.vstpreset", ours);
    PresetScanOptions options;
    options.folders = {{user.path, false}, {shared.path, true}, {user.path / "none", true}};
    const auto found = findPresets(info, options);
    CHECK_FALSE(found.problem);
    CHECK_FALSE(found.truncated);
    std::vector<std::string> rows;
    for (const auto& p : found.presets)
        rows.push_back(p.group + "|" + p.name + (p.factory ? "|factory" : ""));
    CHECK(rows ==
          std::vector<std::string>{"|Mine", "|Shipped|factory", "Bass|High", "Bass/Deep|Low"});
    CHECK(found.presets[0].location == platform::pathText(mine));
    CHECK(found.presets[0].id() == findPresets(info, options).presets[0].id());
    CHECK(found.presets[0].id() != found.presets[1].id());
    setFolderHookForTesting([](const fs::path& folder) {
        return folder.filename() == "Deep" ? std::make_error_code(std::errc::not_connected)
                                           : std::error_code{};
    });
    CHECK(findPresets(info, options).presets.size() == 3);
    setFolderHookForTesting({});
    options.cancelled = [] { return true; };
    CHECK(findPresets(info, options).presets.empty());
    CHECK(findPresets(info, options).truncated);
    options.cancelled = nullptr;
    // A name that would lead out of the folder names none.
    info.vendor = "..";
    CHECK(findPresets(info, options).presets.empty());

    const auto standard = platform::presetFolders();
    REQUIRE(standard.size() == 3);
    CHECK_FALSE(standard[0].factory);
    CHECK((standard[1].factory && standard[2].factory));
#if defined(_WIN32)
    CHECK(standard[0].path.filename() == "VST3 Presets");
    CHECK(standard[1].path == paths::config() / "VST3 Presets");
#elif defined(__APPLE__)
    CHECK(standard[0].path == paths::home() / "Library/Audio/Presets");
    CHECK(standard[1].path == "/Library/Audio/Presets");
#else
    CHECK(standard[0].path == paths::home() / ".vst3/presets");
    CHECK(standard[1].path == "/usr/share/vst3/presets");
    CHECK(standard[2].path == "/usr/local/share/vst3/presets");
#endif
}

TEST_CASE("the programs a VST3 lists are presets") {
    const auto info = findVst3("Test VST3 Programs");
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        const auto instance = create(info, isolated);
        const auto programs = requireValue(instance->programs());
        REQUIRE(programs.size() == 3);
        CHECK(programs[0].name == "Init");
        CHECK(programs[0].group.empty());
        CHECK(programs[1].name == "Loud");
        CHECK(programs[1].group == "Lead/Bright");
        CHECK(programs[2].group == "Pad");
        CHECK(programs[2].kind == Kind::Vst3Program);
        CHECK(programs[2].factory);
        for (const auto& [program, gain] : {std::pair{2, 0.25}, std::pair{1, 0.75}}) {
            REQUIRE(instance->loadPreset(programs[static_cast<std::size_t>(program)]));
            REQUIRE(instance->settleEdits(48000));
            const auto [component, none] = halves(requireValue(instance->saveState()));
            double kept = 0;
            REQUIRE(component.size() == sizeof kept);
            std::memcpy(&kept, component.data(), sizeof kept);
            CHECK(kept == gain);
        }
        auto missing = programs[1];
        missing.key = "3";
        const auto refused = instance->loadPreset(missing);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message == "the plug-in has no program \"Loud\" now");
        CHECK(requireValue(create(findVst3("Test VST3 Gain"), isolated)->programs()).empty());
    }
}

TEST_CASE("a CLAP's preset discovery finds the presets inside it and in its folders") {
    const Folder folder;
    const auto alone = folder.write("Bass/Alone.bank", "0.25\n");
    const auto many = folder.write("Many.bank", "0.5 First\n0.75 Shipped\n");
    folder.write("Broken.bank", "nothing\n");
    folder.write("Readme.txt", "0.5\n");
    const Variable where("SUPPLE_PRESET_FIXTURE_FOLDER", platform::pathText(folder.path));
    const auto found = findPresets(presetFixture("com.suppleaudio.test.bank"), patient());
    CHECK_FALSE(found.problem);
    CHECK_FALSE(found.truncated);
    const std::string all = platform::pathText(many);
    CHECK(found.presets ==
          std::vector<NativePreset>{
              {Kind::ClapFile, "First", "", false, all, "First"},
              {Kind::ClapFile, "Shipped", "", true, all, "Shipped"},
              {Kind::ClapFile, "Alone", "Bass", false, platform::pathText(alone), ""},
              {Kind::ClapInternal, "Half", "Loud", true, "", "k1"},
              {Kind::ClapInternal, "Eighth", "Soft", true, "", "k2"}});
    const auto other = findPresets(presetFixture("com.suppleaudio.test.no-bank"), patient());
    REQUIRE(other.presets.size() == 1);
    CHECK(other.presets[0].key == "k3");
    // A plug-in whose module offers no discovery.
    const auto none = findPresets(find("com.suppleaudio.test.gain"), patient());
    CHECK(none.presets.empty());
    CHECK_FALSE(none.problem);
}

TEST_CASE("a preset search that crashes or hangs is reported") {
    const auto info = presetFixture("com.suppleaudio.test.bank");
    {
        const Variable fault("SUPPLE_PRESET_FIXTURE", "crash");
        const auto found = findPresets(info, patient());
        CHECK(found.presets.empty());
        REQUIRE(found.problem);
        CHECK(found.problem->code == "host.presets.crashed");
        CHECK(found.problem->message.starts_with("the plugin crashed its preset search with "));
    }
    {
        const Variable fault("SUPPLE_PRESET_FIXTURE", "hang");
        auto options = patient();
        options.timeoutMs = 1500;
        const auto found = findPresets(info, options);
        REQUIRE(found.problem);
        CHECK(found.problem->code == "host.presets.timeout");
        CHECK(found.problem->message == "the plugin's preset search timed out after 1500 ms");
        // Nobody waits for it any more: it ends long before its time is up.
        options.timeoutMs = 120000;
        int asked = 0;
        options.cancelled = [&] { return ++asked > 3; };
        const auto stopped = findPresets(info, options);
        REQUIRE(stopped.problem);
        CHECK(stopped.problem->code == "host.presets.cancelled");
    }
    auto options = patient();
    options.bridgeExecutable = fs::path(BRIDGE_PATH) / "missing";
    const auto found = findPresets(info, options);
    REQUIRE(found.problem);
    CHECK(found.problem->code == "host.presets.unsupervised");
}

TEST_CASE("a CLAP loads its presets, those too that it takes over only while it processes") {
    const Folder folder;
    folder.write("Alone.bank", "0.25\n");
    folder.write("late.bank", "0.375\n");
    folder.write("Many.bank", "0.5 First\n0.75 Second\n");
    const Variable where("SUPPLE_PRESET_FIXTURE_FOLDER", platform::pathText(folder.path));
    const auto info = presetFixture("com.suppleaudio.test.bank");
    const auto found = findPresets(info, patient());
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        const auto bank = create(info, isolated);
        CHECK(level(*bank) == 1.0f);
        for (const auto& [name, value] : {std::pair{"Eighth", 0.125f}, std::pair{"Alone", 0.25f},
                                          std::pair{"Second", 0.75f}, std::pair{"late", 0.375f}}) {
            CAPTURE(name);
            REQUIRE(bank->loadPreset(named(found, name)));
            REQUIRE(bank->settleEdits(48000));
            CHECK(level(*bank) == value);
        }
        auto gone = named(found, "Second");
        gone.key = "Third";
        const auto refused = bank->loadPreset(gone);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message ==
              "com.suppleaudio.test.bank could not load \"Second\": no such preset in the bank");
        CHECK(level(*bank) == 0.375f);
        const auto plain = create(presetFixture("com.suppleaudio.test.no-bank"), isolated);
        const auto unable = plain->loadPreset(named(found, "Eighth"));
        REQUIRE_FALSE(unable);
        CHECK(unable.error().code == "host.preset.unsupported");
    }
}

TEST_CASE("what a preset search answers is checked") {
    const Error invalid("host.presets.invalid_output", "invalid");
    PresetListing listing;
    listing.presets = {{Kind::ClapFile, "A", "B", true, "/c", "d"}};
    listing.truncated = true;
    const json::Value good = presetsReply(listing);
    const auto back = requireValue(parsePresetsReply(good, invalid));
    CHECK(back.presets == listing.presets);
    CHECK(back.truncated);
    const auto refused = [&](const json::Value& reply) {
        const auto parsed = parsePresetsReply(reply, invalid);
        return !parsed && parsed.error().code == invalid.code;
    };
    CHECK(refused(json::Value()));
    for (const char* name : {"schema", "presets", "truncated"}) {
        auto reply = good;
        reply[name] = json::Value();
        CHECK(refused(reply));
    }
    for (const char* name : {"kind", "name", "group", "factory", "location", "key"}) {
        auto reply = good;
        reply["presets"].asArray()[0][name] = json::Value();
        CHECK(refused(reply));
    }
    auto reply = good;  // a kind only the host itself finds
    reply["presets"].asArray()[0]["kind"] = 0;
    CHECK(refused(reply));
    const auto failed =
        parsePresetsReply(presetsReply(Error("host.load", "why", "/p", "h")), invalid);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().message == "why");
}

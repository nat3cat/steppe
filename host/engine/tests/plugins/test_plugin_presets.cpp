// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Presets that a plug-in of another maker brings: .vstpreset files and programs of a VST3, and
// what a CLAP's preset discovery finds, listed and loaded by the fx.preset.* commands.
#include <supple/base/sleep.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/test/result.h>

#include <array>
#include <chrono>
#include <cstring>
#include <fstream>

#include "../../../clap-host/tests/preset_files.h"
#include "app_rig.h"

using namespace app_test;
using preset_files::number;

namespace {

constexpr const char* kProgramsClass = "11000114220002023300030344000404";
constexpr const char* kBankClass = "11000115220002023300030344000404";

struct PresetRig {
    Root root;
    const fs::path banks = root.path / "banks", vst3 = root.path / "vst3";
    // The search runs in a child of this process.
    const preset_files::Variable where{"SUPPLE_PRESET_FIXTURE_FOLDER", pathString(banks)};
    std::unique_ptr<EngineApp> app;
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<cmd::Dispatcher> d;

    PresetRig() {
        host::setBridgeExecutable(BRIDGE_PATH);
        AppOptions o;
        o.workdir = root.path;
        o.presetDir = root.path / "presets";
        o.pluginPath = {fs::path(FIXTURE_PRESETS_PATH), fs::path(FIXTURE_VST3_PATH), kFixture};
        o.vst3PresetFolders = {{vst3, false}};
        app = engine_fixture::createApp(o, model::Project::linear());
        d = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add");
    }
    static std::string pathString(const fs::path& path) {
        const auto text = path.u8string();
        return {text.begin(), text.end()};
    }
    json::Value run(std::string name, Args args = "{}") {
        return requireValue(d->execute({std::move(name), std::move(args.value), kTest}));
    }
    Error refusal(std::string name, Args args) {
        return requireError(d->execute({std::move(name), std::move(args.value), kTest}));
    }
    void write(const fs::path& file, const std::string& bytes) const {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << bytes;
    }
    model::Id add(const std::string& plugin) {
        const auto added =
            run("fx.add", json::Value::object({{"track", "tr_1"}, {"plugin", plugin}}));
        return *model::Id::parse(added.find("fx")->asString());
    }
    std::size_t history() const { return app->versions().history(1000).size(); }
    // The value of type T that the FX's state in the project ends with.
    template <class T>
    double kept(model::Id fx) const {
        const auto& state = app->head().fx.find(fx)->state;
        if (!state) return -1;
        const auto& bytes = app->head().blobs.at(*state)->data;
        T value{};
        REQUIRE(bytes.size() >= sizeof value);
        std::memcpy(&value, bytes.data() + bytes.size() - sizeof value, sizeof value);
        return static_cast<double>(value);
    }
    // The settings of a "Test VST3 Bank" in the project: level, trim, which bank.
    std::array<double, 3> bank(model::Id fx) const {
        std::array<double, 3> all{};
        const auto& bytes = app->head().blobs.at(*app->head().fx.find(fx)->state)->data;
        REQUIRE(bytes.size() >= sizeof all);
        std::memcpy(all.data(), bytes.data() + bytes.size() - sizeof all, sizeof all);
        return all;
    }
};

// The bytes of a state that is only numbers.
template <class... T>
std::string bytesOf(T... values) {
    const std::array all{values...};
    return {reinterpret_cast<const char*>(all.data()), sizeof all};
}

std::string text(const json::Value& row, const char* key) {
    const auto* value = row.find(key);
    return value ? value->asString() : std::string();
}
// "group|name" of the plug-in's own presets, in order.
std::vector<std::string> own(const json::Value& listed) {
    std::vector<std::string> out;
    for (const auto& row : listed.find("presets")->asArray())
        if (text(row, "source") == "plugin")
            out.push_back(text(row, "group") + "|" + text(row, "name"));
    return out;
}
std::string idOf(const json::Value& listed, const std::string& group, const std::string& name) {
    for (const auto& row : listed.find("presets")->asArray())
        if (text(row, "group") == group && text(row, "name") == name) return text(row, "id");
    FAIL("no preset ", name);
    return {};
}
using Rows = std::vector<std::string>;

}  // namespace

TEST_CASE("a VST3's programs and .vstpreset files are listed, and load in one edit") {
    PresetRig r;
    const auto file = r.vst3 / "Supple Audio" / "Test VST3 Programs" / "Lead" / "Mine.vstpreset";
    double level = 0.625;
    std::string bytes(sizeof level, '\0');
    std::memcpy(bytes.data(), &level, sizeof level);
    r.write(file, preset_files::vstPreset(kProgramsClass, {{"Comp", bytes}}));
    const model::Id fx = r.add("Test VST3 Programs");
    const std::string args = R"({"fx":")" + fx.str() + "\"";
    const auto listed = r.run("fx.preset.list", args + "}");
    CHECK(own(listed) == Rows{"|Init", "Lead/Bright|Loud", "Pad|Quiet", "Lead|Mine"});
    CHECK(listed.find("presets")->size() == 4);
    CHECK_FALSE(listed.find("problem"));
    CHECK_FALSE(listed.find("job"));
    CHECK(text(listed.find("presets")->at(3), "path") == PresetRig::pathString(file));
    CHECK(listed.find("presets")->at(1).find("factory")->asBool());
    CHECK_FALSE(listed.find("presets")->at(3).find("factory")->asBool());
    CHECK(own(r.run("fx.preset.list", args + R"(,"filter":"LEAD"})")) ==
          Rows{"Lead/Bright|Loud", "Lead|Mine"});

    const auto before = r.history();
    const auto loaded = r.run("fx.preset.load", args + R"(,"name":"Loud"})");
    CHECK(text(loaded, "source") == "plugin");
    CHECK(r.history() == before + 1);
    CHECK(r.kept<double>(fx) == 0.75);
    r.run("history.undo");
    CHECK_FALSE(r.app->head().fx.find(fx)->state);
    r.run("fx.preset.load", args + R"(,"id":")" + idOf(listed, "Lead", "Mine") + "\"}");
    CHECK(r.kept<double>(fx) == level);

    // The project has what it needs: without the file it opens and plays the same.
    fs::remove_all(r.vst3);
    r.run("project.save", R"({"path":"song.json"})");
    r.run("project.open", R"({"path":"song.json"})");
    CHECK(r.kept<double>(fx) == level);
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*r.app, backend);
    for (int i = 0; i < 4 || r.app->preparingAudio(); ++i) {
        backend.run(1);
        r.app->tick();
        if (r.app->preparingAudio()) supple::sleepFor(std::chrono::milliseconds(1));
    }
    host::Instance* instance = r.app->instanceOf(fx);
    REQUIRE(instance);
    CHECK(requireValue(instance->saveState()) ==
          r.app->head().blobs.at(*r.app->head().fx.find(fx)->state)->data);
    // The instance that plays lists its programs too, and takes one over.
    CHECK(own(r.run("fx.preset.list", args + R"(,"refresh":true})")) ==
          Rows{"|Init", "Lead/Bright|Loud", "Pad|Quiet"});
    r.run("fx.preset.load", args + R"(,"name":"Quiet"})");
    CHECK(r.kept<double>(fx) == 0.25);
    r.app->stopEngine();
}

TEST_CASE("a preset of whole settings moves a level lane and says what a curve hides") {
    PresetRig r;
    const model::Id fx = r.add("Test VST3 Programs");
    const std::string args = R"({"fx":")" + fx.str() + "\"";
    r.run("fx.param.set", args + R"(,"values":{"1":0.625}})");
    r.run("fx.preset.save", args + R"(,"name":"Own"})");
    r.run("env.add", args + R"(,"param":"1","points":[{"beat":0,"value":0.5}]})");
    const auto points = [&] {
        return r.app->head().envelopes.find({model::Kind::Envelope, 1})->points;
    };
    const auto load = [&](const char* name) {
        const auto loaded = r.run("fx.preset.load", args + R"(,"name":")" + name + "\"}");
        const auto* warnings = loaded.find("warnings");
        return warnings ? text(warnings->at(0), "code") : std::string();
    };
    CHECK(load("Loud") == "");
    REQUIRE(points().size() == 1);
    CHECK(points()[0].value == doctest::Approx(.75));
    CHECK(load("Own") == "");
    REQUIRE(points().size() == 1);
    CHECK(points()[0].value == doctest::Approx(.625));
    r.run("env.points.set",
          R"({"env":"en_1","points":[{"beat":0,"value":0.1},{"beat":4,"value":0.9}]})");
    CHECK(load("Own") == "");
    CHECK(load("Loud") == "automation.overrides");
    CHECK(load("Own") == "automation.overrides");
    CHECK(points().size() == 2);
}

TEST_CASE("a program comes from the bank in the plug-in's settings, which stay as they are") {
    // Another bank and another trim than a new instance of it has.
    PresetRig r;
    r.write(r.vst3 / "Supple Audio" / "Test VST3 Bank" / "Second bank.vstpreset",
            preset_files::vstPreset(kBankClass, {{"Comp", bytesOf(.9, .3, 1.)}}));
    const model::Id fx = r.add("Test VST3 Bank");
    const std::string args = R"({"fx":")" + fx.str() + "\"";
    const auto first = r.run("fx.preset.list", args + "}");
    CHECK(own(first) == Rows{"|Init", "Lead/Bright|Loud", "Pad|Quiet", "|Second bank"});
    r.run("fx.preset.load", args + R"(,"name":"Second bank"})");
    REQUIRE(r.bank(fx) == std::array{.9, .3, 1.});

    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    for (const bool playing : {false, true}) {
        CAPTURE(playing);
        if (playing) {
            startInCallback(*r.app, backend);
            for (int i = 0; i < 4 || r.app->preparingAudio(); ++i) {
                backend.run(1);
                r.app->tick();
                if (r.app->preparingAudio()) supple::sleepFor(std::chrono::milliseconds(1));
            }
        }
        const auto listed = r.run("fx.preset.list", args + "}");
        CHECK(own(listed) == Rows{"|Warm", "Lead/Bright|Cold", "Pad|Wide", "|Second bank"});
        r.run("fx.preset.load", args + R"(,"name":"Cold"})");
        CHECK(r.bank(fx) == std::array{.375, .3, 1.});
        r.run("fx.preset.load", args + R"(,"id":")" + idOf(listed, "Pad", "Wide") + "\"}");
        CHECK(r.bank(fx) == std::array{.625, .3, 1.});
        // The one in that place of the other bank is gone.
        const auto before = r.history();
        const Error gone = r.refusal(
            "fx.preset.load", args + R"(,"id":")" + idOf(first, "Lead/Bright", "Loud") + "\"}");
        CHECK(gone.code == "fx.unknown_preset");
        CHECK(r.history() == before);
    }
    r.app->stopEngine();
}

TEST_CASE("a preset that a branch loaded comes with a merge, whatever has become of its file") {
    for (const bool gone : {true, false}) {
        CAPTURE(gone);
        PresetRig r;
        const auto file = r.vst3 / "Supple Audio" / "Test VST3 Programs" / "Mine.vstpreset";
        const auto write = [&](double level) {
            r.write(file, preset_files::vstPreset(kProgramsClass, {{"Comp", bytesOf(level)}}));
        };
        const model::Id fx = r.add("Test VST3 Programs"), other = r.add("Test VST3 Programs"),
                        gain = r.add("com.suppleaudio.test.gain"),
                        saved = r.add("Test VST3 Programs"),
                        savedGain = r.add("com.suppleaudio.test.gain");
        const auto run = [&](const char* command, model::Id on, const std::string& more) {
            r.run(command, R"({"fx":")" + on.str() + "\"," + more + "}");
        };
        const auto savePresets = [&](double own, double low) {
            write(own / 2);
            run("fx.param.set", saved, R"("values":{"1":)" + std::to_string(own) + "}");
            run("fx.preset.save", saved, R"("name":"Own","replace":true)");
            run("fx.param.set", savedGain, R"("values":{"gain":)" + std::to_string(low) + "}");
            run("fx.preset.save", savedGain, R"("name":"Low","replace":true)");
        };
        savePresets(.625, -7);

        run("env.add", gain, R"("param":"gain","points":[{"beat":0,"value":-3}])");
        const auto level = [&] {
            return r.app->head().envelopes.find({model::Kind::Envelope, 1})->points.at(0).value;
        };

        r.run("branch.create", R"({"name":"mine"})");
        run("fx.preset.load", fx, R"("name":"Mine")");
        run("fx.preset.load", other, R"("name":"Own")");
        run("fx.preset.load", gain, R"("name":"Low")");
        const auto kept = r.app->head().fx;
        CHECK(r.kept<double>(fx) == .3125);
        CHECK(r.kept<double>(other) == .625);
        CHECK(level() == doctest::Approx(-7));
        r.run("branch.switch", R"({"name":"main"})");
        CHECK(level() == -3);
        savePresets(.75, -1);  // which also moves main on
        if (gone) {
            fs::remove_all(r.vst3);
            fs::remove_all(r.root.path / "presets");
        }
        r.run("branch.merge", R"({"from":"mine"})");
        for (const model::Id id : {fx, other}) {
            CHECK(r.app->head().fx.find(id)->state == kept.find(id)->state);
            CHECK(r.app->head().fx.find(id)->params == kept.find(id)->params);
        }
        CHECK(r.app->head().fx.find(gain)->patch == kept.find(gain)->patch);
        CHECK(r.kept<double>(fx) == .3125);
        CHECK(r.kept<double>(other) == .625);
        CHECK(level() == doctest::Approx(-7));
    }
}

TEST_CASE("a CLAP's own presets are searched once, again on request, and load by name or id") {
    PresetRig r;
    r.write(r.banks / "Bass" / "Low.bank", "0.25 Deep\n0.375 Same\n");
    r.write(r.banks / "Lead" / "Same.bank", "0.75\n");
    const model::Id fx = r.add("com.suppleaudio.test.bank");
    const std::string args = R"({"fx":")" + fx.str() + "\"";
    const Rows all{"Bass|Deep", "Bass|Same", "Lead|Same", "Loud|Half", "Soft|Eighth"};

    // Without waiting: what is known now, and the job that searches; a second caller shares it.
    const auto first = r.run("fx.preset.list", args + R"(,"wait":false})");
    CHECK(own(first).empty());
    const std::string job = text(first, "job");
    REQUIRE_FALSE(job.empty());
    const auto second = r.run("fx.preset.list", args + R"(,"wait":false})");
    if (second.find("job"))
        CHECK(text(second, "job") == job);
    else  // the search was over before it asked
        CHECK(own(second) == all);
    for (json::Value state; text(state, "status") != "done";) {
        state = r.run("job.wait", R"({"job":")" + job + "\"}");
        REQUIRE(text(state, "status") != "failed");
    }
    const auto known = r.run("fx.preset.list", args + R"(,"wait":false})");
    CHECK_FALSE(known.find("job"));
    CHECK(own(known) == all);

    // It is looked for again when asked to. A caller that can wait gets the same answer.
    r.write(r.banks / "New.bank", "0.5\n");
    CHECK(own(r.run("fx.preset.list", args + "}")) == all);
    const auto again = requireValue(
        r.d->executeWaiting({"fx.preset.list", j(args + R"(,"refresh":true})"), kTest}));
    CHECK_FALSE(again.find("job"));
    CHECK(own(again) ==
          Rows{"|New", "Bass|Deep", "Bass|Same", "Lead|Same", "Loud|Half", "Soft|Eighth"});

    const auto before = r.history();
    r.run("fx.preset.load", args + R"(,"name":"Deep"})");
    CHECK(r.kept<float>(fx) == 0.25);
    const Error two = r.refusal("fx.preset.load", args + R"(,"name":"Same"})");
    CHECK(two.code == "fx.preset_ambiguous");
    CHECK(two.hint == "give the id of one, from fx.preset.list");
    r.run("fx.preset.load", args + R"(,"id":")" + idOf(again, "Lead", "Same") + "\"}");
    CHECK(r.kept<float>(fx) == 0.75);
    r.run("fx.preset.load", args + R"(,"name":"Half","source":"plugin"})");
    CHECK(r.kept<float>(fx) == 0.5);
    CHECK(r.history() == before + 3);
    // The user's own preset of a name goes before the plug-in's.
    r.run("fx.preset.save", args + R"(,"name":"Deep"})");
    CHECK(text(r.run("fx.preset.load", args + R"(,"name":"Deep"})"), "source") == "user");
    CHECK(r.kept<float>(fx) == 0.5);
    CHECK(text(r.run("fx.preset.load", args + R"(,"name":"Deep","source":"plugin"})"), "source") ==
          "plugin");
    CHECK(r.kept<float>(fx) == 0.25);

    // One that has gone since says so, and nothing changes.
    fs::remove(r.banks / "New.bank");
    const auto then = r.history();
    CHECK(r.refusal("fx.preset.load", args + R"(,"name":"New"})").code == "fx.preset_invalid");
    CHECK(r.refusal("fx.preset.load", args + R"(,"name":"Nowhere"})").code == "fx.unknown_preset");
    const Error gone = r.refusal("fx.preset.load", args + R"(,"id":"0000000000000000"})");
    CHECK(gone.code == "fx.unknown_preset");
    CHECK(gone.path == "/args/id");
    CHECK(r.refusal("fx.preset.load", args + "}").code == "fx.unknown_preset");
    CHECK(r.history() == then);
    CHECK(r.kept<float>(fx) == 0.25);
}

TEST_CASE("an own preset loads by name before anything was listed") {
    PresetRig r;
    const model::Id fx = r.add("com.suppleaudio.test.bank");
    r.run("fx.preset.load", R"({"fx":")" + fx.str() + R"(","name":"Eighth"})");
    CHECK(r.kept<float>(fx) == 0.125);
}

TEST_CASE("a preset search that fails is said, and the user's presets are there") {
    PresetRig r;
    const model::Id fx = r.add("com.suppleaudio.test.bank");
    const std::string args = R"({"fx":")" + fx.str() + "\"";
    r.run("fx.preset.save", args + R"(,"name":"Mine"})");
    const preset_files::Variable fault("SUPPLE_PRESET_FIXTURE", "crash");
    const auto listed = r.run("fx.preset.list", args + "}");
    CHECK(text(listed, "problem").starts_with("the plugin crashed its preset search with "));
    REQUIRE(listed.find("presets")->size() == 1);
    CHECK(text(listed.find("presets")->at(0), "source") == "user");
    fault.set("");
    const auto again = r.run("fx.preset.list", args + R"(,"refresh":true})");
    CHECK_FALSE(again.find("problem"));
    CHECK(again.find("presets")->size() == 3);
    // Later it fails again: what was found before stays.
    fault.set("crash");
    const auto kept = r.run("fx.preset.list", args + R"(,"refresh":true})");
    CHECK(text(kept, "problem") == text(listed, "problem"));
    CHECK(kept.find("presets")->size() == 3);
}

TEST_CASE("a preset search that hangs ends when its job is cancelled, and can start again") {
    PresetRig r;
    const model::Id fx = r.add("com.suppleaudio.test.bank");
    const std::string args = R"({"fx":")" + fx.str() + R"(","wait":false)";
    const preset_files::Variable fault("SUPPLE_PRESET_FIXTURE", "hang");
    const std::string job = text(r.run("fx.preset.list", args + "}"), "job");
    r.run("job.cancel", R"({"job":")" + job + "\"}");
    fault.set("");
    const auto next = r.run("fx.preset.list", args + "}");
    CHECK(own(next).empty());
    REQUIRE(next.find("job"));
    CHECK(text(next, "job") != job);
    r.run("job.wait", R"({"job":")" + text(next, "job") + "\"}");
    CHECK(own(r.run("fx.preset.list", args + "}")) == Rows{"Loud|Half", "Soft|Eighth"});
}

TEST_CASE("each who waits for one preset search is answered for themselves") {
    PresetRig r;
    const model::Id fx = r.add("com.suppleaudio.test.bank");
    using Answer = std::optional<Result<json::Value>>;
    const auto ask = [&](const std::string& filter) {
        const auto answer = std::make_shared<Answer>();
        r.d->execute({"fx.preset.list",
                      j(R"({"fx":")" + fx.str() + R"(","filter":")" + filter + "\"}"), kTest},
                     [answer](Result<json::Value> result) { *answer = std::move(result); });
        return answer;
    };
    const auto running = [&] {
        std::vector<std::string> ids;
        const json::Value jobs = r.run("job.list");
        const json::Value* all = jobs.isArray() ? &jobs : jobs.find("jobs");
        for (const auto& job : all->asArray())
            if (text(job, "status") == "running") ids.push_back(text(job, "job"));
        return ids;
    };
    // What a search found is taken in between commands, so all of these ask while it runs.
    const auto first = ask("Half");
    const auto alone = running();
    REQUIRE(alone.size() == 1);
    const auto second = ask("Eighth"), third = ask("Half");
    CHECK(running().size() == 3);
    r.run("job.cancel", R"({"job":")" + alone.front() + "\"}");
    while (!*second || !*third) {
        r.d->jobs().waitForChange(0.05);
        r.d->flushJobEvents();
    }
    REQUIRE(*first);
    CHECK(requireError(**first).code == "job.cancelled");
    CHECK(own(requireValue(**second)) == Rows{"Soft|Eighth"});
    CHECK(own(requireValue(**third)) == Rows{"Loud|Half"});
}

TEST_CASE("a plug-in whose settings are a patch is never searched") {
    PresetRig r;
    const model::Id fx = r.add("com.suppleaudio.test.gain");
    const auto listed =
        r.run("fx.preset.list", R"({"fx":")" + fx.str() + R"(","refresh":true,"wait":false})");
    CHECK_FALSE(listed.find("job"));
    CHECK(own(listed).empty());
}

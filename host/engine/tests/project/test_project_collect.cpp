// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.collect (docs/specs/project-transfer.md): one guarded check of everything a
// song needs elsewhere, across every branch head, and an explicit write of only the
// copies it listed. A check changes nothing; a changed file refuses the write; nothing
// the folder cannot carry is left out of the reply.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/test/result.h>

#include <filesystem>
#include <map>
#include <memory>
#include <source_location>
#include <string>
#include <utility>

#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";
const cmd::Origin kOrigin{cmd::Origin::Type::Test, "collect", ""};

struct Folder {
    fs::path path = test::uniqueTempDir("supple-project-collect-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

// Every file under `root` with the digest of its contents (session locks aside).
std::map<std::string, std::string> contents(const fs::path& root) {
    std::map<std::string, std::string> out;
    if (!fs::exists(root)) return out;
    for (const auto& file : fs::recursive_directory_iterator(root))
        if (file.is_regular_file() && file.path().filename() != "session.lock")
            out[file.path().lexically_relative(root).generic_string()] =
                requireValue(sha256File(file.path()));
    return out;
}

struct Studio {
    Folder root;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Studio(std::vector<fs::path> plugins) {
        AppOptions options;
        options.workdir = root.path / "work";
        options.scratchDir = root.path / "unsaved";
        options.chainDir = root.path / "chains";
        options.presetDir = root.path / "presets";
        options.templateDir = root.path / "track-templates";
        options.projectTemplateDir = root.path / "templates";
        options.pluginPath = std::move(plugins);
        app = createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), kOrigin});
    }
    Value run(const std::string& name, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(name);
        return requireValue(call(name, std::move(args)), at);
    }
    Value runJson(const std::string& name, std::string_view text,
                  std::source_location at = std::source_location::current()) {
        return run(name, requireValue(json::parse(text)), at);
    }
    std::uint64_t version() const { return app->head().version; }
};

// A check reports a plan and leaves the song, the studio and its folder alone.
Value check(Studio& s, const fs::path& folder,
            std::source_location at = std::source_location::current()) {
    const auto version = s.version();
    const auto studio = contents(s.root.path), project = contents(folder);
    auto plan = s.run("project.collect", Value::object(), at);
    INFO(json::writeCompact(plan));
    REQUIRE(plan.find("ready"));
    REQUIRE(plan.find("plan_hash"));
    CHECK(plan["plan_hash"].asString().starts_with("sha256:"));
    CHECK(plan["scope"] == "branch_heads");
    CHECK(s.version() == version);
    CHECK(contents(s.root.path) == studio);
    CHECK(contents(folder) == project);
    return plan;
}

Value approve(const Value& plan) {
    return Value::object({{"dry_run", false}, {"expect_hash", *plan.find("plan_hash")}});
}

// The row of `section` (modules, scripts or media) whose `field` is `key`.
const Value* row(const Value& plan, const std::string& section, const std::string& field,
                 const std::string& key) {
    const Value& rows =
        section == "plugins" ? *plan.find("plugins") : *plan.find(section)->find("rows");
    for (const auto& r : rows.asArray())
        if (const auto* v = r.find(field); v && *v == key) return &r;
    return nullptr;
}
std::string status(const Value& plan, const std::string& section, const std::string& field,
                   const std::string& key) {
    const auto* r = row(plan, section, field, key);
    return r ? r->find("status")->asString() : "absent";
}
bool unresolved(const Value& plan, const std::string& kind, const std::string& status) {
    for (const auto& u : plan.find("unresolved")->asArray())
        if (*u.find("kind") == kind && *u.find("status") == status) return true;
    return false;
}

std::string module(const std::string& name, const std::string& id, const std::string& about) {
    return R"(#include <supple/script.h>

struct )" + name +
           R"( : Module {
    static constexpr ModuleInfo info = {.name = ")" +
           name + R"(", .id = ")" + id + R"(", .vendor = "Example", .description = ")" + about +
           R"("};
    Input in = audioIn("In");
    Param depth = percent("Depth", 50);
    Output out = audioOut("Out");
    void process(int frames) {
        for (int i = 0; i < frames; ++i) out[0][i] = in[0][i] * depth.at(i) / 100.0;
    }
};
)";
}

void addMedia(Studio& s, std::string path, std::string hash) {
    auto tx = requireValue(s.app->beginTransaction(kOrigin, "Media for collection"));
    model::MediaSource source;
    source.path = std::move(path);
    source.hash = std::move(hash);
    source.format = "wav";
    source.sampleRate = 48000;
    source.channels = 1;
    source.frames = 4;
    s.app->txn().create(source);
    REQUIRE(s.app->commitTransaction(tx));
}

}  // namespace

TEST_CASE("project collect: a check lists every dependency and only an approved plan writes") {
    Studio s({fs::path(FIXTURE_CLAP_PATH)});
    Folder elsewhere;
    const auto folder = s.root.path / "project";

    // Collection belongs to a project folder.
    auto unsaved = requireError(s.call("project.collect"));
    CHECK(unsaved.code == "project.collect");
    CHECK(unsaved.path == "/args/project");
    CHECK_FALSE(unsaved.hint.empty());
    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));

    // A library module on main, another only on a branch; a plug-in this studio has and
    // one it lacks; media inside the folder, missing, outside and edited since.
    const auto wobble = module("Wobble", "com.example.wobble", "Moves the level.");
    const auto pulse = module("PulseDepth", "com.example.pulse", "Pulses the level.");
    REQUIRE(s.run("module.write", Value::object({{"name", "wobble"}, {"source", wobble}}))["ok"] ==
            true);
    s.runJson("track.add", R"({"name": "Synth"})");
    s.runJson("rack.add", R"({"track": "tr_1"})");
    s.runJson("module.add", R"({"rack": "rk_1", "type": "com.example.wobble"})");
    s.runJson("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    const auto lacking =
        s.runJson("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})")["fx"];
    {
        const auto fx = model::Id::parse(lacking.asString());
        REQUIRE(fx);
        auto tx = requireValue(s.app->beginTransaction(kOrigin, "A plug-in this studio lacks"));
        s.app->txn().modify<model::FxInstance>(
            *fx, [](auto& missing) { missing.plugin.id = "com.example.absent"; });
        REQUIRE(s.app->commitTransaction(tx));
    }
    const auto media = s.app->mediaDir();
    fs::create_directories(media);
    REQUIRE(writeFileAtomic(media / "take.wav", "take bytes"));
    REQUIRE(writeFileAtomic(media / "edited.wav", "edited bytes"));
    REQUIRE(writeFileAtomic(elsewhere.path / "outside.wav", "outside bytes"));
    addMedia(s, "take.wav", requireValue(sha256File(media / "take.wav")));
    addMedia(s, (media / "take.wav").string(), {});
    // From the root, without a drive on Windows, where such a path is not absolute.
    const auto rooted = "/" + (media / "take.wav").relative_path().generic_string();
    addMedia(s, rooted, {});
    addMedia(s, "edited.wav", requireValue(sha256File(media / "take.wav")));
    addMedia(s, "gone.wav", {});
    addMedia(s, (elsewhere.path / "outside.wav").string(), {});
    s.runJson("branch.create", R"({"name": "alt"})");
    const auto pulsed =
        s.run("module.write", Value::object({{"name", "pulse"}, {"source", pulse}}));
    INFO(json::writeCompact(pulsed));
    REQUIRE(pulsed.find("ok")->asBool());
    s.runJson("module.add", R"({"rack": "rk_1", "type": "com.example.pulse"})");

    auto plan = check(s, folder);
    INFO(json::writeCompact(plan));
    CHECK(plan["operation"] == "project.collect");
    CHECK(plan["ready"] == true);
    CHECK(plan["portable"] == false);
    CHECK(plan["unsaved"] == true);
    // Modules, with the heads that use them.
    CHECK(status(plan, "modules", "type", "com.example.wobble") == "collect");
    CHECK(status(plan, "modules", "type", "com.example.pulse") == "collect");
    REQUIRE(row(plan, "modules", "type", "com.example.wobble"));
    CHECK(row(plan, "modules", "type", "com.example.wobble")->find("branches")->asArray().size() ==
          2);
    CHECK(row(plan, "modules", "type", "com.example.pulse")->find("branches")->asArray().size() ==
          1);
    bool builtin = false;
    for (const auto& r : plan["modules"]["rows"].asArray())
        builtin = builtin || *r.find("status") == "builtin";
    CHECK(builtin);
    CHECK(plan["create"]["modules"] == 2);
    // Plug-ins: what the other studio must install, and what this one lacks too.
    CHECK(status(plan, "plugins", "plugin", "com.suppleaudio.test.gain") == "external");
    CHECK(status(plan, "plugins", "plugin", "com.example.absent") == "missing");
    CHECK(unresolved(plan, "plugin", "external"));
    CHECK(unresolved(plan, "plugin", "missing"));
    // Media.
    CHECK(status(plan, "media", "path", "take.wav") == "present");
    CHECK(status(plan, "media", "path", (media / "take.wav").string()) == "external");
    CHECK(status(plan, "media", "path", rooted) == "external");
    CHECK(status(plan, "media", "path", "edited.wav") == "changed");
    CHECK(status(plan, "media", "path", "gone.wav") == "missing");
    CHECK(status(plan, "media", "path", (elsewhere.path / "outside.wav").string()) == "external");
    for (const auto* what : {"missing", "external", "changed"})
        CHECK(unresolved(plan, "media", what));
    CHECK(unresolved(plan, "project", "unsaved"));
    CHECK(plan["instruments"]["instruments"].asArray().empty());

    // Writing needs the hash of a check, and that check's hash exactly.
    auto blind = requireError(s.call("project.collect", Value::object({{"dry_run", false}})));
    CHECK(blind.code == "project.collect");
    CHECK(blind.path == "/args/expect_hash");
    auto wrong = approve(plan);
    wrong["expect_hash"] = "sha256:" + std::string(64, '0');
    CHECK(requireError(s.call("project.collect", wrong)).code == "project.stale");
    CHECK_FALSE(fs::exists(folder / "modules" / "pulse"));

    // A file appearing where a copy would go refuses the approved plan and is kept.
    const auto foreign = module("Other", "com.example.other", "Someone else's.");
    fs::create_directories(folder / "modules");
    std::error_code linkError;
    fs::create_directory_symlink(elsewhere.path, folder / "modules" / "pulse", linkError);
    if (!linkError) {
        auto blocked = check(s, folder);
        CHECK(blocked["ready"] == false);
        CHECK(unresolved(blocked, "module", "blocked"));
        CHECK_FALSE(s.call("project.collect", approve(blocked)));
        CHECK_FALSE(fs::exists(elsewhere.path / "pulse.cpp"));
        REQUIRE(fs::remove(folder / "modules" / "pulse"));
    }
    fs::create_directories(folder / "modules" / "pulse");
    REQUIRE(writeFileAtomic(folder / "modules" / "pulse" / "pulse.cpp", foreign));
    const auto before = contents(folder);
    CHECK(requireError(s.call("project.collect", approve(plan))).code == "project.stale");
    CHECK(contents(folder) == before);

    // Checked again, the copy goes beside it, and only the listed copies are written.
    plan = check(s, folder);
    REQUIRE(row(plan, "modules", "type", "com.example.pulse"));
    const fs::path pulseCopy =
        row(plan, "modules", "type", "com.example.pulse")->find("file")->asString();
    CHECK(pulseCopy == folder / "modules" / "pulse-2" / "pulse-2.cpp");
    const auto version = s.version();
    auto made = s.run("project.collect", approve(plan));
    INFO(json::writeCompact(made));
    CHECK(made["written"]["modules"] == 2);
    CHECK(made["written"]["scripts"] == 0);
    CHECK(made["written"]["instruments"] == 0);
    CHECK(s.version() == version);
    CHECK(requireValue(readTextFile(folder / "modules" / "pulse" / "pulse.cpp")) == foreign);
    CHECK(requireValue(readTextFile(pulseCopy)) == pulse);
    const fs::path wobbleCopy =
        row(plan, "modules", "type", "com.example.wobble")->find("file")->asString();
    CHECK(requireValue(readTextFile(wobbleCopy)) == wobble);

    // Collected copies are reported, never written twice.
    plan = check(s, folder);
    CHECK(status(plan, "modules", "type", "com.example.wobble") == "collected");
    CHECK(status(plan, "modules", "type", "com.example.pulse") == "collected");
    CHECK(plan["create"]["modules"] == 0);

    // A module changed in the library names the copy it replaces, and a later
    // library change makes that approval stale.
    const auto louder = module("Wobble", "com.example.wobble", "Moves the level more.");
    s.run("module.write", Value::object({{"name", "wobble"}, {"source", louder}}));
    plan = check(s, folder);
    const auto* update = row(plan, "modules", "type", "com.example.wobble");
    REQUIRE(update);
    CHECK(*update->find("status") == "update");
    CHECK(*update->find("replaces") == requireValue(sha256File(wobbleCopy)));
    const auto approved = approve(plan);
    s.run("module.write", Value::object({{"name", "wobble"}, {"source", wobble}}));
    CHECK(requireError(s.call("project.collect", approved)).code == "project.stale");
    CHECK(requireValue(readTextFile(wobbleCopy)) == wobble);
    s.run("module.write", Value::object({{"name", "wobble"}, {"source", louder}}));
    s.run("project.collect", approve(check(s, folder)));
    CHECK(requireValue(readTextFile(wobbleCopy)) == louder);
}

TEST_CASE("project collect: DSP scripts and instruments travel; a different file is kept") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Studio s({kPlayer});
    const auto folder = s.root.path / "project";
    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    const std::string script = R"(#include <supple/script.h>

struct Trim : Effect {
    static constexpr Info info = {.name = "Trim", .id = "com.example.trim"};
    Param gain = decibels("Gain", -24, 24, 0);
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= dbToGain(gain.at(i));
    }
};
)";
    REQUIRE(s.run("dsp.write", Value::object({{"name", "trim"}, {"source", script}}))["ok"] ==
            true);
    s.runJson("track.add", R"({"name": "Vocal"})");
    s.runJson("fx.add", R"({"track": "tr_1", "plugin": "com.example.trim"})");
    s.run("music.instrument", Value::object({{"source", R"lua(
local ring = knob("Ring", .25, .05, .8)
local sea = instrument("Sea", sine(pitch) * decay(ring) * adsr(.002,0,1,.02))
play(sea, 0, 57, .25, .4)
)lua"},
                                             {"seed", 7},
                                             {"length", 2},
                                             {"copy_notes", true},
                                             {"target", "track"}}));
    s.run("project.save");

    const auto copy = s.app->mediaDir() / "scripts" / "trim" / "trim.cpp";
    auto plan = check(s, folder);
    INFO(json::writeCompact(plan));
    CHECK(plan["ready"] == true);
    CHECK(plan["unsaved"] == false);
    CHECK(status(plan, "scripts", "plugin", "com.example.trim") == "collect");
    CHECK(fs::path(row(plan, "scripts", "plugin", "com.example.trim")->find("file")->asString()) ==
          copy);
    // Scripts and generated instruments are rows of their own, not other plug-ins.
    CHECK(status(plan, "plugins", "plugin", "com.example.trim") == "absent");
    CHECK(plan["instruments"]["instruments"].asArray().size() == 1);
    CHECK(plan["create"]["instruments"] == 1);
    CHECK(plan["create"]["scripts"] == 1);
    CHECK(plan["portable"] == true);
    CHECK(plan["unresolved"].asArray().empty());

    // A different file where the copy would go blocks the plan; nothing replaces it.
    fs::create_directories(copy.parent_path());
    REQUIRE(writeFileAtomic(copy, "// another script\n"));
    auto blocked = check(s, folder);
    CHECK(blocked["ready"] == false);
    CHECK(unresolved(blocked, "script", "blocked"));
    CHECK(status(blocked, "scripts", "plugin", "com.example.trim") == "blocked");
    const auto before = contents(folder);
    CHECK_FALSE(requireError(s.call("project.collect", approve(blocked))).hint.empty());
    CHECK(contents(folder) == before);
    CHECK(requireValue(readTextFile(copy)) == "// another script\n");

    fs::remove(copy);
    plan = check(s, folder);
    auto made = s.run("project.collect", approve(plan));
    INFO(json::writeCompact(made));
    CHECK(made["written"]["scripts"] == 1);
    CHECK(made["written"]["instruments"] == 1);
    CHECK(requireValue(readTextFile(copy)) == script);
    std::size_t instruments = 0;
    for (const auto& file : fs::directory_iterator(s.app->mediaDir() / "instruments"))
        instruments += file.path().extension() == ".instrument";
    CHECK(instruments == 1);

    plan = check(s, folder);
    CHECK(status(plan, "scripts", "plugin", "com.example.trim") == "collected");
    CHECK(plan["create"]["scripts"] == 0);
    CHECK(plan["create"]["instruments"] == 0);
}

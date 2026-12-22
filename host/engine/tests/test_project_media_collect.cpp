// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.media.collect (docs/specs/project-transfer.md): recordings outside the
// project folder are copied into its media folder and relinked on the active branch, in
// one undoable edit, only from an approved check. Originals, other branches and earlier
// versions keep naming what they named; whatever is still outside is listed.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/test/result.h>

#include <filesystem>
#include <map>
#include <memory>
#include <semaphore>
#include <source_location>
#include <string>
#include <utility>

#include "engine_fixture.h"
#include "supple/audio/audio_file.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
namespace fs = std::filesystem;

const cmd::Origin kOrigin{cmd::Origin::Type::Test, "media-collect", ""};

struct Folder {
    fs::path path = test::uniqueTempDir("supple-media-collect-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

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
    std::counting_semaphore<> jobsMayStart{0}, jobsDone{0};
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    Studio() {
        AppOptions options;
        options.workdir = root.path / "work";
        options.scratchDir = root.path / "unsaved";
        options.chainDir = root.path / "chains";
        options.presetDir = root.path / "presets";
        options.templateDir = root.path / "track-templates";
        options.projectTemplateDir = root.path / "templates";
        options.jobStartedHook = [this] { jobsMayStart.acquire(); };
        options.jobFinishedHook = [this] { jobsDone.release(); };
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
    std::uint64_t version() const { return app->head().version; }
    // Collects in a job, up to where the worker is done and the project does not have it yet.
    std::string startJob(Value args = Value::object()) {
        args["job"] = true;
        const auto id = run("project.media.collect", std::move(args)).find("job")->asString();
        jobsMayStart.release();  // only now: the command itself hands over what a job has finished
        jobsDone.acquire();
        return id;
    }
    Value endJob(const std::string& id) {
        bus->flushJobEvents();
        return requireValue(bus->jobs().status(id));
    }
};

model::Id addMedia(Studio& s, std::string path, std::string hash) {
    auto tx = requireValue(s.app->beginTransaction(kOrigin, "Media for collection"));
    model::MediaSource source;
    source.path = std::move(path);
    source.hash = std::move(hash);
    source.format = "wav";
    source.sampleRate = 48000;
    source.channels = 1;
    source.frames = 4;
    const auto id = s.app->txn().create(source);
    REQUIRE(s.app->commitTransaction(tx));
    return id;
}

std::string pathOf(const model::Session& song, model::Id id) {
    const auto* source = song.media.find(id);
    REQUIRE(source);
    return source->path;
}

// A check changes nothing: not the song, the project folder or the originals.
Value check(Studio& s, const fs::path& folder, const fs::path& outside,
            std::source_location at = std::source_location::current()) {
    const auto version = s.version();
    const auto project = contents(folder), originals = contents(outside);
    auto plan = s.run("project.media.collect", Value::object(), at);
    INFO(json::writeCompact(plan));
    REQUIRE(plan.find("plan_hash"));
    CHECK(plan["plan_hash"].asString().starts_with("sha256:"));
    CHECK(plan["scope"] == "active_branch");
    CHECK(s.version() == version);
    CHECK(contents(folder) == project);
    CHECK(contents(outside) == originals);
    return plan;
}
Value approve(const Value& plan) {
    return Value::object({{"dry_run", false}, {"expect_hash", *plan.find("plan_hash")}});
}
const Value* row(const Value& plan, const std::string& path) {
    for (const auto& r : plan.find("rows")->asArray())
        if (*r.find("path") == path) return &r;
    return nullptr;
}
std::string status(const Value& plan, const std::string& path) {
    const auto* r = row(plan, path);
    return r ? r->find("status")->asString() : "absent";
}
bool remains(const Value& plan, const std::string& path, const std::string& status) {
    for (const auto& u : plan.find("remaining")->asArray())
        if (*u.find("key") == path && *u.find("status") == status) return true;
    return false;
}
}  // namespace

TEST_CASE("project media collect: an approved plan copies and relinks the active branch") {
    Studio s;
    Folder outside;
    const auto folder = s.root.path / "project";

    auto unsaved = requireError(s.call("project.media.collect"));
    CHECK(unsaved.code == "project.media");
    CHECK(unsaved.path == "/args/project");

    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    const auto media = s.app->mediaDir();
    fs::create_directories(media);
    // In the folder already: a file named like an outside one, with other bytes.
    REQUIRE(writeFileAtomic(media / "vocal.wav", "older vocal"));
    REQUIRE(writeFileAtomic(media / "inside.wav", "inside bytes"));
    REQUIRE(writeFileAtomic(outside.path / "vocal.wav", "vocal take"));
    REQUIRE(writeFileAtomic(outside.path / "legacy.wav", "legacy take"));
    REQUIRE(writeFileAtomic(outside.path / "edited.wav", "edited since"));
    REQUIRE(writeFileAtomic(outside.path / "branch.wav", "branch take"));
    const auto vocal = (outside.path / "vocal.wav").string();
    const auto legacy = (outside.path / "legacy.wav").string();
    const auto edited = (outside.path / "edited.wav").string();
    const auto gone = (outside.path / "gone.wav").string();
    const auto other = (outside.path / "branch.wav").string();
    const auto vocalHash = requireValue(sha256File(vocal));

    const auto vocalId = addMedia(s, vocal, vocalHash);
    const auto legacyId = addMedia(s, legacy, {});  // saved before digests existed
    addMedia(s, edited, requireValue(sha256File(vocal)));
    addMedia(s, gone, {});
    addMedia(s, "inside.wav", requireValue(sha256File(media / "inside.wav")));
    s.run("branch.create", Value::object({{"name", "alt"}}));
    const auto otherId = addMedia(s, other, {});
    s.run("branch.switch", Value::object({{"name", "main"}}));

    auto plan = check(s, folder, outside.path);
    INFO(json::writeCompact(plan));
    CHECK(plan["operation"] == "project.media.collect");
    CHECK(plan["branch"] == "main");
    CHECK(plan["ready"] == true);
    CHECK(plan["portable_media"] == false);
    CHECK(status(plan, vocal) == "collect");
    CHECK(status(plan, legacy) == "collect");
    CHECK(status(plan, edited) == "changed");
    CHECK(status(plan, gone) == "missing");
    CHECK(status(plan, "inside.wav") == "present");
    CHECK(status(plan, other) == "absent");  // not the active branch's
    // The name the import path would choose: vocal.wav holds other bytes.
    CHECK(*row(plan, vocal)->find("to") == "vocal-2.wav");
    CHECK(*row(plan, vocal)->find("reuse") == false);
    CHECK(*row(plan, legacy)->find("fills_hash") == true);
    CHECK(plan["create"]["copies"] == 2);
    CHECK(plan["create"]["relinks"] == 2);
    // Everything still outside after the write is listed, with its branches.
    CHECK(remains(plan, edited, "changed"));
    CHECK(remains(plan, gone, "missing"));
    CHECK(remains(plan, other, "external"));
    // The alternate branch inherited this source before main relinked it.
    REQUIRE(remains(plan, vocal, "external"));
    for (const auto& entry : plan["remaining"].asArray()) {
        if (*entry.find("key") != vocal) continue;
        const auto& branches = entry.find("branches")->asArray();
        REQUIRE(branches.size() == 1);
        CHECK(branches.front() == "alt");
    }

    // A write needs the hash of this very check.
    auto blind = requireError(s.call("project.media.collect", Value::object({{"dry_run", false}})));
    CHECK(blind.code == "project.media");
    CHECK(blind.path == "/args/expect_hash");
    auto wrong = approve(plan);
    wrong["expect_hash"] = "sha256:" + std::string(64, '0');
    CHECK(requireError(s.call("project.media.collect", wrong)).code == "project.stale");
    // An original touched since the check (same bytes, new identity) is stale too.
    REQUIRE(writeFileAtomic(outside.path / "legacy.wav", "legacy take"));
    CHECK(requireError(s.call("project.media.collect", approve(plan))).code == "project.stale");
    CHECK(!fs::exists(media / "vocal-2.wav"));
    CHECK(!fs::exists(media / "legacy.wav"));

    plan = check(s, folder, outside.path);
    const auto before = s.version();
    const auto originals = contents(outside.path);
    auto made = s.run("project.media.collect", approve(plan));
    INFO(json::writeCompact(made));
    CHECK(made["written"]["copies"] == 2);
    CHECK(made["written"]["relinked"] == 2);
    CHECK(made["version"].asInt() > static_cast<std::int64_t>(before));
    CHECK(contents(outside.path) == originals);  // originals untouched
    CHECK(requireValue(sha256File(media / "vocal-2.wav")) == vocalHash);
    CHECK(requireValue(readTextFile(media / "vocal.wav", 64)) == "older vocal");
    CHECK(requireValue(readTextFile(media / "legacy.wav", 64)) == "legacy take");
    const auto& song = s.app->head();
    CHECK(pathOf(song, vocalId) == "vocal-2.wav");
    CHECK(pathOf(song, legacyId) == "legacy.wav");
    CHECK(song.media.find(legacyId)->hash == requireValue(sha256File(legacy)));
    // The other branch keeps its own source.
    CHECK(pathOf(*s.app->versions().head("alt"), otherId) == other);

    // project.collect now finds them in the folder.
    auto collect = s.run("project.collect");
    for (const auto& r : collect["media"]["rows"].asArray())
        if (*r.find("path") == "vocal-2.wav" || *r.find("path") == "legacy.wav")
            CHECK(*r.find("status") == "present");

    // A second check has nothing left to copy on this branch.
    auto again = check(s, folder, outside.path);
    CHECK(again["create"]["relinks"] == 0);
    CHECK(remains(again, other, "external"));

    // One undo step: the sources name the originals again; the copies stay.
    s.run("history.undo");
    CHECK(s.version() == before);
    CHECK(pathOf(s.app->head(), vocalId) == vocal);
    CHECK(fs::exists(media / "vocal-2.wav"));
    // Checked again, the copies already there are reused, not duplicated.
    auto redo = check(s, folder, outside.path);
    CHECK(*row(redo, vocal)->find("to") == "vocal-2.wav");
    CHECK(*row(redo, vocal)->find("reuse") == true);
    CHECK(redo["create"]["copies"] == 0);
    auto relinked = s.run("project.media.collect", approve(redo));
    CHECK(relinked["written"]["copies"] == 0);
    CHECK(relinked["written"]["reused"] == 2);
    CHECK(pathOf(s.app->head(), vocalId) == "vocal-2.wav");
}

TEST_CASE("project media collect: a job reads and copies away from the project") {
    Studio s;
    Folder outside;
    const auto folder = s.root.path / "project";
    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    REQUIRE(writeFileAtomic(outside.path / "vocal.wav", "vocal take"));
    const auto vocal = (outside.path / "vocal.wav").string();
    const auto id = addMedia(s, vocal, {});
    const auto plan = check(s, folder, outside.path);

    auto checked = s.endJob(s.startJob());
    REQUIRE(checked["status"] == "done");
    CHECK(checked["result"] == plan);

    const auto approved = s.startJob(approve(plan));
    const fs::path copy = s.app->mediaDir() / "vocal.wav";
    CHECK_FALSE(fs::exists(copy));  // where nobody finds it before the project has it
    CHECK(fs::exists(s.app->mediaDir() / ".pending"));
    CHECK(pathOf(s.app->head(), id) == vocal);
    SUBCASE("the model thread relinks what the worker copied") {
        auto done = s.endJob(approved);
        INFO(json::writeCompact(done));
        REQUIRE(done["status"] == "done");
        CHECK(done["result"]["written"] ==
              Value::object({{"copies", 1}, {"reused", 0}, {"relinked", 1}}));
        CHECK(pathOf(s.app->head(), id) == "vocal.wav");
        REQUIRE(s.app->history().undo());
        CHECK(pathOf(s.app->head(), id) == vocal);
        CHECK(fs::exists(copy));
    }
    SUBCASE("a source that changed meanwhile leaves the project and its folder alone") {
        auto tx = requireValue(s.app->beginTransaction(kOrigin, "Another file"));
        s.app->txn().modify<model::MediaSource>(id,
                                                [](auto& source) { source.path = "other.wav"; });
        REQUIRE(s.app->commitTransaction(tx));
        auto failed = s.endJob(approved);
        CHECK(failed["status"] == "failed");
        CHECK(failed["error"]["code"] == "project.stale");
        CHECK(pathOf(s.app->head(), id) == "other.wav");
        CHECK_FALSE(fs::exists(copy));
    }
    SUBCASE("a cancelled job takes its copies away") {
        REQUIRE(s.bus->jobs().cancel(approved));
        CHECK(s.endJob(approved)["status"] == "cancelled");
        CHECK(pathOf(s.app->head(), id) == vocal);
        s.app->tick();
        CHECK_FALSE(fs::exists(copy));
    }
    CHECK_FALSE(fs::exists(s.app->mediaDir() / ".pending"));
}

TEST_CASE("project media collect: a job never takes a file that another edit uses") {
    Studio s;
    Folder outside;
    audio::AudioData wave;
    wave.sampleRate = 48000;
    wave.channels = {{.25f, -.25f}};
    REQUIRE(audio::writeWav(outside.path / "vocal.wav", wave));
    s.run("track.add", Value::object({{"name", "Vocal"}}));
    const auto import = Value::object({{"track", "tr_1"},
                                       {"position", 0},
                                       {"audio_file", (outside.path / "vocal.wav").string()}});
    s.run("project.save",
          Value::object({{"path", (s.root.path / "project" / "song.json").string()}}));
    const auto before = s.version();
    s.run("item.add", import);
    s.app->setCopyImportedMedia(true);
    const auto approved = s.startJob(approve(s.run("project.media.collect")));
    // The import is undone, or not on this branch, and made again: now it copies the file. Without
    // the command bus up to there, for the job would end with the first command.
    bool cancelled = false;
    SUBCASE("undone, and the job goes on") { REQUIRE(s.app->history().undo()); }
    SUBCASE("undone, and the job is cancelled") {
        REQUIRE(s.app->history().undo());
        REQUIRE(s.bus->jobs().cancel(approved));
        cancelled = true;
    }
    SUBCASE("on another branch") {
        REQUIRE(s.app->history().store().createBranchAt("other", before));
        REQUIRE(s.app->history().switchBranch("other"));
    }
    s.run("item.add", import);
    const auto media = s.app->head().media;
    REQUIRE(media.size() == 1);
    CHECK(media.begin()->value->path == "vocal.wav");
    auto ended = s.endJob(approved);
    INFO(json::writeCompact(ended));
    CHECK(ended["status"] == (cancelled ? "cancelled" : "failed"));
    s.app->tick();
    CHECK(requireValue(sha256File(s.app->mediaDir() / "vocal.wav")) == media.begin()->value->hash);
}

TEST_CASE("project media collect: unsafe destinations and stale relinks are refused") {
    Studio s;
    Folder outside;
    const auto folder = s.root.path / "project";
    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    const auto media = s.app->mediaDir();
    fs::create_directories(media);
    REQUIRE(writeFileAtomic(outside.path / "take.wav", "take bytes"));
    const auto take = (outside.path / "take.wav").string();
    const auto hash = requireValue(sha256File(take));
    const auto id = addMedia(s, take, hash);

    SUBCASE("a link where the copy would go blocks the row") {
        std::error_code ec;
        fs::create_symlink(outside.path / "take.wav", media / "take.wav", ec);
        if (ec) return;  // no symlinks here (an unprivileged Windows account)
        auto plan = check(s, folder, outside.path);
        CHECK(status(plan, take) == "blocked");
        CHECK(plan["ready"] == false);
        CHECK(remains(plan, take, "blocked"));
        auto refused = requireError(s.call("project.media.collect", approve(plan)));
        CHECK(refused.code == "project.media");
        CHECK(refused.path == "/args/rows/0");
        CHECK(pathOf(s.app->head(), id) == take);
    }
    SUBCASE("the relink checks the source and the copy itself") {
        REQUIRE(writeFileAtomic(media / "take.wav", "take bytes"));
        auto link = Value::object(
            {{"source", id.str()}, {"from", take}, {"to", "take.wav"}, {"hash", hash}});
        auto commit = [&](Value l) {
            Value links = Value::array();
            links.push_back(std::move(l));
            return s.call("project.media.collect.commit", Value::object({{"links", links}}));
        };
        auto moved = link;
        moved["from"] = "elsewhere.wav";
        CHECK(requireError(commit(moved)).code == "project.media_stale");
        auto escape = link;
        escape["to"] = "../take.wav";
        CHECK(requireError(commit(escape)).code == "project.media");
        auto other = link;
        other["hash"] = "sha256:" + std::string(64, '1');
        CHECK(requireError(commit(other)).code == "project.media_stale");
        CHECK(pathOf(s.app->head(), id) == take);
        requireValue(commit(link));
        CHECK(pathOf(s.app->head(), id) == "take.wav");
    }
}

TEST_CASE("project media collect: a rooted spelling inside the project is relinked apart") {
    Studio s;
    Folder outside;
    const auto folder = s.root.path / "project";
    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    const auto media = s.app->mediaDir();
    fs::create_directories(media);
    fs::create_directories(folder / "stems");
    REQUIRE(writeFileAtomic(media / "inside.wav", "inside bytes"));
    REQUIRE(writeFileAtomic(folder / "stems" / "stem.wav", "stem bytes"));
    const auto inside = (media / "inside.wav").string();
    const auto stem = (folder / "stems" / "stem.wav").string();
    const auto insideHash = requireValue(sha256File(inside));
    // The same file, once relative (travels) and once rooted (does not).
    const auto relativeId = addMedia(s, "inside.wav", insideHash);
    const auto rootedId = addMedia(s, inside, insideHash);
    const auto stemId = addMedia(s, stem, {});

    auto plan = check(s, folder, outside.path);
    INFO(json::writeCompact(plan));
    CHECK(status(plan, "inside.wav") == "present");
    CHECK(status(plan, inside) == "collect");
    CHECK(*row(plan, inside)->find("rooted") == true);
    // The file itself holds the bytes: reused, never copied onto itself.
    CHECK(*row(plan, inside)->find("to") == "inside.wav");
    CHECK(*row(plan, inside)->find("reuse") == true);
    CHECK(status(plan, stem) == "collect");
    CHECK(*row(plan, stem)->find("to") == "stem.wav");
    CHECK(plan["create"]["copies"] == 1);
    CHECK(plan["create"]["relinks"] == 2);
    CHECK(plan["ready"] == true);
    CHECK(plan["portable_media"] == true);

    auto made = s.run("project.media.collect", approve(plan));
    CHECK(made["written"]["copies"] == 1);
    CHECK(made["written"]["reused"] == 1);
    CHECK(made["written"]["relinked"] == 2);
    const auto& song = s.app->head();
    CHECK(pathOf(song, relativeId) == "inside.wav");
    CHECK(pathOf(song, rootedId) == "inside.wav");
    CHECK(pathOf(song, stemId) == "stem.wav");
    CHECK(requireValue(readTextFile(media / "inside.wav", 64)) == "inside bytes");
    CHECK(requireValue(readTextFile(media / "stem.wav", 64)) == "stem bytes");
    CHECK(fs::exists(folder / "stems" / "stem.wav"));
    auto again = check(s, folder, outside.path);
    CHECK(again["create"]["relinks"] == 0);
    CHECK(again["portable_media"] == true);
}

TEST_CASE("project media collect: copy names are portable and unique ignoring case") {
    Studio s;
    Folder outside;
    const auto folder = s.root.path / "project";
    s.run("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    const auto media = s.app->mediaDir();
    fs::create_directories(media);
    for (const char* dir : {"a", "b", "c", "d"}) fs::create_directories(outside.path / dir);
    // Names a case-insensitive volume takes for one file, with other bytes.
    REQUIRE(writeFileAtomic(outside.path / "a" / "Take.wav", "first take"));
    REQUIRE(writeFileAtomic(outside.path / "b" / "take.wav", "second take"));
    REQUIRE(writeFileAtomic(outside.path / "c" / "TAKE.wav", "first take"));
    // In the folder already, another case of the source's name.
    REQUIRE(writeFileAtomic(media / "VOCAL.wav", "older vocal"));
    REQUIRE(writeFileAtomic(outside.path / "d" / "vocal.wav", "new vocal"));
    REQUIRE(writeFileAtomic(outside.path / "d" / "Song.wav", "song bytes"));
    REQUIRE(writeFileAtomic(media / "song.wav", "song bytes"));
    const auto a = (outside.path / "a" / "Take.wav").string();
    const auto b = (outside.path / "b" / "take.wav").string();
    const auto c = (outside.path / "c" / "TAKE.wav").string();
    const auto vocal = (outside.path / "d" / "vocal.wav").string();
    const auto song = (outside.path / "d" / "Song.wav").string();
    for (const auto& path : {a, b, c, vocal, song}) addMedia(s, path, {});
#if !defined(_WIN32)
    // Names Windows refuses.
    REQUIRE(writeFileAtomic(outside.path / "d" / "mix: final?.wav", "mix bytes"));
    REQUIRE(writeFileAtomic(outside.path / "d" / "con.wav", "device bytes"));
    const auto mix = (outside.path / "d" / "mix: final?.wav").string();
    const auto device = (outside.path / "d" / "con.wav").string();
    addMedia(s, mix, {});
    addMedia(s, device, {});
#endif

    auto plan = check(s, folder, outside.path);
    INFO(json::writeCompact(plan));
    CHECK(*row(plan, a)->find("to") == "Take.wav");
    CHECK(*row(plan, b)->find("to") == "take-2.wav");
    CHECK(*row(plan, c)->find("to") == "Take.wav");  // the same bytes as a's copy
    CHECK(*row(plan, c)->find("reuse") == true);
    CHECK(*row(plan, vocal)->find("to") == "vocal-2.wav");
    // An entry with the bytes is reused under its own spelling.
    CHECK(*row(plan, song)->find("to") == "song.wav");
    CHECK(*row(plan, song)->find("reuse") == true);
#if !defined(_WIN32)
    CHECK(*row(plan, mix)->find("to") == "mix- final-.wav");
    CHECK(*row(plan, device)->find("to") == "con_.wav");
    CHECK(plan["create"]["copies"] == 5);
#else
    CHECK(plan["create"]["copies"] == 3);
#endif

    auto made = s.run("project.media.collect", approve(plan));
    INFO(json::writeCompact(made));
    CHECK(made["written"]["copies"] == plan["create"]["copies"]);
    CHECK(requireValue(readTextFile(media / "Take.wav", 64)) == "first take");
    CHECK(requireValue(readTextFile(media / "take-2.wav", 64)) == "second take");
    CHECK(requireValue(readTextFile(media / "vocal-2.wav", 64)) == "new vocal");
    CHECK(requireValue(readTextFile(media / "VOCAL.wav", 64)) == "older vocal");
    auto again = check(s, folder, outside.path);
    CHECK(again["create"]["relinks"] == 0);
}

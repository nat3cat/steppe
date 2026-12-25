// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The first save of an unsaved project: its recordings move beside the file.
#include <doctest/doctest.h>
#if !defined(_WIN32)
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#endif
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#include "../../../../tests/file_platform.h"
#include "app_rig.h"
#include "disk/source_audio.h"
#include "supple/engine/media_cache.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE("an unsaved project records into its scratch folder; the first save moves the files") {
    Root root;
    EngineRegistry registry;
    auto open = [&](const fs::path& scratch) {
        AppOptions o;
        o.workdir = root.path / "work";
        o.scratchDir = scratch;
        o.chainDir = root.path / "chains";
        o.templateDir = root.path / "templates";
        o.projectTemplateDir = root.path / "project-templates";
        o.pluginPath = {kFixture};
        return createApp(o, model::Project::linear());
    };
    // Saved: the recording moves beside the project, under the same relative path.
    {
        const fs::path scratch = root.path / "unsaved-1";
        auto app = open(scratch);
        cmd::Dispatcher d(registry, *app);
        setupFixture(*app, d, "recording_interrupted");  // rec/Vocal-1.wav in the scratch media
        CHECK(app->recordDir() == scratch / "media" / "rec");
        REQUIRE(d.execute({"project.recover", j("{}"), kTest}));
        const auto& media = app->head().media;
        REQUIRE(media.size() == 1);
        CHECK(media.begin()->value->path == "rec/Vocal-1.wav");  // relative to the media folder
        REQUIRE(app->save(root.path / "song" / "song.json"));
        CHECK(fs::exists(root.path / "song" / "media" / "rec" / "Vocal-1.wav"));
        std::string left;  // what kept the scratch folder, if anything did
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(scratch, ec); !ec && it != fs::end(it);
             it.increment(ec))
            left += it->path().lexically_relative(scratch).generic_string() + " ";
        CHECK_MESSAGE(!fs::exists(scratch), left);
        auto mix = requireValue(
            d.execute({"render.mix", j(R"({"name": "after-save", "end_beat": 5})"), kTest}));
        CHECK(mix["peak_dbfs"].asDouble() > -20.0);  // the moved file still plays
        app->clearScratch();  // quitting a saved project deletes nothing of it
        CHECK(fs::exists(root.path / "song" / "media" / "rec" / "Vocal-1.wav"));
    }
    // Discarded: quitting, or starting a new project, deletes the recordings.
    {
        const fs::path scratch = root.path / "unsaved-2";
        auto app = open(scratch);
        cmd::Dispatcher d(registry, *app);
        setupFixture(*app, d, "recording_interrupted");
        REQUIRE(fs::exists(scratch / "media" / "rec" / "Vocal-1.wav"));
        REQUIRE(app->newProject(model::Project{}));
        CHECK_FALSE(fs::exists(scratch / "media"));
        CHECK(fs::exists(scratch / "session.lock"));  // the new project's
        setupFixture(*app, d, "recording_interrupted");
        REQUIRE(fs::exists(scratch / "media" / "rec" / "Vocal-1.wav"));
        app->clearScratch();
        CHECK_FALSE(fs::exists(scratch));
        CHECK(fs::exists(root.path / "work"));
    }
}

namespace {
// The files this process holds open whose name ends with `name`: Linux only (/proc), where a
// removed file that is still open is listed too.
std::vector<std::string> openFilesNamed([[maybe_unused]] const std::string& name) {
    std::vector<std::string> out;
#if defined(__linux__)
    std::error_code ec;
    for (fs::directory_iterator it("/proc/self/fd", ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code link;
        const fs::path target = fs::read_symlink(it->path(), link);
        std::string text = target.string();
        constexpr std::string_view gone = " (deleted)";
        if (text.ends_with(gone)) text.resize(text.size() - gone.size());
        if (!link && text.ends_with(name)) out.push_back(target.string());
    }
#endif
    return out;
}
}  // namespace

namespace {
// Where the hash worker is when the save comes: held at its entry, before it opens the file;
// or held between two chunks, part-way through it (the save closes the stream, the worker opens
// the copy and hashes it again from the start).
void firstSaveWithHeldHashWorker(bool midRead) {
    Root root;
    EngineRegistry registry;
    std::atomic<bool> armed{false}, entered{false}, release{false};
    std::atomic<int> completed{0}, chunkCalls{0};
    AppOptions o;
    o.workdir = root.path / "work";
    o.scratchDir = root.path / "unsaved-hash";
    o.chainDir = root.path / "chains";
    o.templateDir = root.path / "templates";
    o.projectTemplateDir = root.path / "project-templates";
    o.pluginPath = {kFixture};
    // The first job after `armed` (the recovered recording's hash worker) waits at its entry:
    // the first save then comes while that worker has the file, and before it reads a byte.
    o.jobStartedHook = [&] {
        if (!midRead && armed.load() && !entered.exchange(true)) {
            entered.notify_all();
            release.wait(false);
        }
    };
    // Or, in 4 KiB chunks, after the first one: the save comes with the file half read.
    if (midRead) {
        o.hashChunkBytes = 4096;
        o.hashChunkHook = [&] {
            if (armed.load() && chunkCalls.fetch_add(1) == 0 && !entered.exchange(true)) {
                entered.notify_all();
                release.wait(false);
            }
        };
    }
    o.jobFinishedHook = [&] {
        completed.fetch_add(1);
        completed.notify_all();
    };
    auto app = createApp(o, model::Project::linear());
    cmd::Dispatcher d(registry, *app);
    struct Release {
        std::atomic<bool>& flag;
        ~Release() {
            flag.store(true);
            flag.notify_all();
        }
    } unblock{release};
    auto waitCompleted = [&](int count) {
        for (int value = completed.load(); value < count; value = completed.load())
            completed.wait(value);
    };
    setupFixture(*app, d, "recording_interrupted");  // rec/Vocal-1.wav in the scratch media
    const fs::path scratchFile = o.scratchDir / "media" / "rec" / "Vocal-1.wav";
    const int base = completed.load();
    armed.store(true);
    REQUIRE(d.execute({"project.recover", j("{}"), kTest}));
    entered.wait(false);
    REQUIRE(fs::exists(scratchFile));
    std::vector<schema::Warning> warnings;
    REQUIRE(app->save(root.path / "song" / "song.json", &warnings));
    const fs::path moved = root.path / "song" / "media" / "rec" / "Vocal-1.wav";
    CHECK(fs::exists(moved));
    // A reader still open on the file would keep it on Windows; on Linux it is the open
    // descriptor that shows it.
    CHECK(openFilesNamed("unsaved-hash/media/rec/Vocal-1.wav").empty());
    CHECK_FALSE(fs::exists(o.scratchDir));
    CHECK(warnings.empty());
    // The hash is still computed, from the file where it is now.
    release.store(true);
    release.notify_all();
    waitCompleted(base + 1);
    d.flushJobEvents();
    waitCompleted(base + 2);
    d.flushJobEvents();
    REQUIRE(app->head().media.size() == 1);
    const auto digest = requireValue(sha256File(moved));
    CHECK(app->head().media.begin()->value->hash == digest);
    CHECK(openFilesNamed("Vocal-1.wav").empty());
    // Part-way through, the worker read the whole copy again: one chunk of the scratch file,
    // then every chunk of the moved one.
    if (midRead) CHECK(chunkCalls.load() >= static_cast<int>(fs::file_size(moved) / 4096));
}
}  // namespace

TEST_CASE("the first save closes the recording's hash reader before it removes the scratch file") {
    SUBCASE("the worker has not read yet") { firstSaveWithHeldHashWorker(false); }
    SUBCASE("the worker is part-way through the file") { firstSaveWithHeldHashWorker(true); }
}

namespace {
// Something that makes `file` impossible to remove while it lives, as a first save meets it: on
// Windows the file is open with no delete sharing (what a reader's stream has, and the one way
// to keep a file there); elsewhere a removal cannot be held off by a handle, so the file's folder
// is made read-only (a user who is not root; `usable()` says whether it can be done).
class HoldFile {
  public:
    explicit HoldFile(const fs::path& file) {
#if defined(_WIN32)
        _wsopen_s(&fd_, file.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYNO, _S_IREAD);
        usable_ = fd_ >= 0;
#else
        folder_ = file.parent_path();
        usable_ = ::geteuid() != 0;  // root removes a file whatever its folder allows
        if (usable_)
            fs::permissions(folder_, fs::perms::owner_read | fs::perms::owner_exec,
                            fs::perm_options::replace);
#endif
    }
    ~HoldFile() { release(); }
    HoldFile(const HoldFile&) = delete;
    HoldFile& operator=(const HoldFile&) = delete;
    bool usable() const { return usable_; }
    void release() {
#if defined(_WIN32)
        if (fd_ >= 0) _close(fd_);
        fd_ = -1;
#else
        std::error_code ec;
        fs::permissions(folder_, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif
    }

  private:
    bool usable_ = false;
#if defined(_WIN32)
    int fd_ = -1;
#else
    fs::path folder_;
#endif
};
}  // namespace

TEST_CASE("a first save that cannot remove a scratch file says so and points at the moved copy") {
    Root root;
    EngineRegistry registry;
    AppOptions o;
    o.workdir = root.path / "work";
    o.scratchDir = root.path / "unsaved-left";
    o.chainDir = root.path / "chains";
    o.templateDir = root.path / "templates";
    o.projectTemplateDir = root.path / "project-templates";
    o.pluginPath = {kFixture};
    auto app = createApp(o, model::Project::linear());
    cmd::Dispatcher d(registry, *app);
    setupFixture(*app, d, "recording_interrupted");
    REQUIRE(d.execute({"project.recover", j("{}"), kTest}));
    const fs::path rec = o.scratchDir / "media" / "rec";
    const fs::path scratchFile = rec / "Vocal-1.wav";
    // The recording cannot be removed (held open on Windows, its folder read-only elsewhere).
    HoldFile hold(scratchFile);
    if (!hold.usable()) return;
    std::vector<schema::Warning> warnings;
    const auto saved = app->save(root.path / "song" / "song.json", &warnings);
    REQUIRE(saved);
    const fs::path moved = root.path / "song" / "media" / "rec" / "Vocal-1.wav";
    CHECK(fs::exists(moved));
    CHECK(fs::exists(scratchFile));  // the leftover
    // Every file that stays is named: the recording and the sidecar beside it.
    std::set<std::string> named;
    for (const auto& w : warnings)
        if (w.code == "project.media_leftover") {
            named.insert(w.path);
            CHECK_FALSE(w.message.empty());
            CHECK(fs::exists(w.path));
        }
    CHECK(named.contains(scratchFile.string()));
    std::size_t left = 0;
    for (const auto& entry : fs::directory_iterator(rec)) left += entry.is_regular_file() ? 1 : 0;
    CHECK(named.size() == left);
    // The project points at the moved copy: it plays from there.
    REQUIRE(app->head().media.size() == 1);
    CHECK(app->head().media.begin()->value->path == "rec/Vocal-1.wav");
    CHECK(app->mediaDir() == root.path / "song" / "media");
}

TEST_CASE("audio that plays from the disk plays on from where a first save moved it") {
    Root root;
    AppOptions o;
    o.workdir = root.path / "work";
    o.scratchDir = root.path / "unsaved-playing";
    o.pluginPath = {kFixture};
    auto app = createApp(o, model::Project::linear());
    const fs::path file = app->mediaDir() / "long.wav";
    audio::AudioData sound;
    sound.sampleRate = 48000;
    sound.channels.assign(1, std::vector<float>(200000, .25f));
    REQUIRE(audio::writeWav(file, sound));
    engine::detail::DiskOptions disk;
    disk.pageFrames = 1024;
    MediaCache media({.streamAbove = 0,
                      .reader = std::make_shared<engine::detail::DiskReader>(std::move(disk))});
    app->addScratchReader(
        [&](const fs::path& from, const fs::path& to) { return media.letGo(from, to); });
    const auto audio = requireValue(media.open(file, 0));
    REQUIRE(audio->stream());
    float sample = 0;
    float* const out[] = {&sample};
    REQUIRE(audio->read(0, 1, out));
    std::vector<schema::Warning> warnings;
    REQUIRE(app->save(root.path / "song" / "song.json", &warnings));
    CHECK(warnings.empty());
    CHECK_FALSE(fs::exists(file));
    CHECK(openFilesNamed("long.wav").empty());
    REQUIRE(audio->read(150000, 1, out));
    CHECK(sample == .25f);
}

// A reader outside the engine (the GUI's waveform worker) that has a scratch file open is asked
// to let go of the folder's files after they are copied and before they are removed, and is told
// when the save is done with them.
TEST_CASE("a first save asks the readers outside the engine to let go of the scratch files") {
    Root root;
    EngineRegistry registry;
    AppOptions o;
    o.workdir = root.path / "work";
    o.scratchDir = root.path / "unsaved-outside";
    o.chainDir = root.path / "chains";
    o.templateDir = root.path / "templates";
    o.projectTemplateDir = root.path / "project-templates";
    o.pluginPath = {kFixture};
    auto app = createApp(o, model::Project::linear());
    cmd::Dispatcher d(registry, *app);
    setupFixture(*app, d, "recording_interrupted");
    REQUIRE(d.execute({"project.recover", j("{}"), kTest}));
    const fs::path scratchFile = o.scratchDir / "media" / "rec" / "Vocal-1.wav";
    const fs::path moved = root.path / "song" / "media" / "rec" / "Vocal-1.wav";
    // The outside reader keeps the recording from being removed (open on Windows, its folder
    // read-only elsewhere) until it is asked to let go.
    HoldFile hold(scratchFile);
    if (!hold.usable()) return;
    fs::path asked;
    bool copiedFirst = false, resumed = false, goneAtResume = false;
    app->addScratchReader([&](const fs::path& folder, const fs::path&) -> std::function<void()> {
        asked = folder;
        copiedFirst = fs::exists(moved) && fs::exists(scratchFile);
        hold.release();
        return [&] {
            resumed = true;
            goneAtResume = !fs::exists(scratchFile);
        };
    });
    std::vector<schema::Warning> warnings;
    const auto saved = app->save(root.path / "song" / "song.json", &warnings);
    REQUIRE(saved);
    CHECK(asked.lexically_normal() == (o.scratchDir / "media").lexically_normal());
    CHECK(copiedFirst);
    CHECK(resumed);
    CHECK(goneAtResume);
    for (const auto& w : warnings) CHECK_MESSAGE(w.code != "project.media_leftover", w.message);
    CHECK(fs::exists(moved));
    CHECK_FALSE(fs::exists(o.scratchDir));
}

namespace {
// A first save that left a file behind (the folder cannot be written), then another unsaved
// project in the same scratch folder: its first save does not carry the file into its media.
void nextProjectAfterLeftover(bool namesStray) {
    Root root;
    EngineRegistry registry;
    AppOptions o;
    o.workdir = root.path / "work";
    o.scratchDir = root.path / "unsaved-next";
    o.chainDir = root.path / "chains";
    o.templateDir = root.path / "templates";
    o.projectTemplateDir = root.path / "project-templates";
    o.pluginPath = {kFixture};
    auto app = createApp(o, model::Project::linear());
    cmd::Dispatcher d(registry, *app);
    const fs::path rec = o.scratchDir / "media" / "rec";
    // Project A: a recording and a file of its own that the save cannot remove.
    setupFixture(*app, d, "recording_interrupted");
    REQUIRE(d.execute({"project.recover", j("{}"), kTest}));
    const fs::path stray = rec / "Stray.wav";
    {
        audio::AudioData wav;
        wav.sampleRate = 48000;
        wav.channels.assign(2, std::vector<float>(480, 0.25f));
        REQUIRE(audio::writeWav(stray, wav));
    }
    // The stray file cannot be removed by project A's first save (a folder that cannot be
    // written takes the recording's files with it; on Windows only the file that is held).
    HoldFile hold(stray);
    if (!hold.usable()) return;
    std::vector<schema::Warning> warnings;
    REQUIRE(app->save(root.path / "a" / "a.json", &warnings));
    REQUIRE(fs::exists(stray));  // the leftover
    hold.release();
    // The recording's own leftovers go (project B's fixture writes the same names anew).
    for (const auto& entry : std::vector<fs::directory_entry>(fs::directory_iterator(rec), {}))
        if (entry.path() != stray) fs::remove(entry.path());
    // Project B, unsaved, in the same scratch folder.
    REQUIRE(app->newProject(model::Project{}));
    setupFixture(*app, d, "recording_interrupted");
    REQUIRE(d.execute({"project.recover", j("{}"), kTest}));
    if (namesStray) {  // B uses the very file: imported in place, unchanged
        REQUIRE(d.execute({"track.add", j(R"({"name":"Uses it"})"), kTest}));
        auto add = *json::parse(R"({"track":"tr_2","position":0})");
        add["audio_file"] = stray.string();
        REQUIRE(d.execute({"item.add", add, kTest}));
    }
    REQUIRE(app->save(root.path / "b" / "b.json"));
    CHECK(fs::exists(root.path / "b" / "media" / "rec" / "Vocal-1.wav"));
    // A file B's project names goes with it; one it does not, does not.
    CHECK(fs::exists(root.path / "b" / "media" / "rec" / "Stray.wav") == namesStray);
    if (!namesStray) {
        // The leftover could be removed this time, so it was, and the scratch folder is gone.
        CHECK_FALSE(fs::exists(stray));
        CHECK_FALSE(fs::exists(o.scratchDir));
    }
}
}  // namespace

TEST_CASE("a scratch file the first save could not remove does not go with the next project") {
    SUBCASE("B does not use it") { nextProjectAfterLeftover(false); }
    SUBCASE("B names that very file: it is copied") { nextProjectAfterLeftover(true); }
}

TEST_CASE("first save rolls back staged media when project publication fails") {
    Root root;
    AppOptions options;
    options.workdir = root.path / "work";
    options.scratchDir = root.path / "scratch";
    auto app = createApp(options, model::Project::linear());
    REQUIRE(writeFileAtomic(app->mediaDir() / "a.wav", "audio bytes"));
    const auto project = root.path / "saved" / "project.json";
    fs::create_directories(project);  // rename over a directory must fail
    REQUIRE_FALSE(app->save(project));
    CHECK(app->projectPath().empty());
    CHECK(fs::exists(app->mediaDir() / "a.wav"));
    CHECK_FALSE(fs::exists(project.parent_path() / "media" / "a.wav"));
    fs::remove(project);
    REQUIRE(app->save(project));
    CHECK(app->projectPath() == project);
    CHECK(fs::exists(project.parent_path() / "media" / "a.wav"));
    CHECK_FALSE(fs::exists(options.scratchDir / "media" / "a.wav"));
}

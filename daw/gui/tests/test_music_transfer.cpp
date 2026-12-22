// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The Project instruments page: collecting for sharing and installing.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

// The project's instruments on disk, seen through the sheet that carries them.
// Which row is which, and the words on it, are the sheet's own business.
struct Transfer : VoiceStudio {
    using Files = std::map<std::string, std::string>;
    using VoiceStudio::VoiceStudio;
    void save(const std::filesystem::path& folder) {
        exec("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    }
    std::filesystem::path packDir() const { return app->mediaDir() / "instruments"; }
    static Files digests(const std::filesystem::path& root) {
        Files out;
        if (!std::filesystem::exists(root)) return out;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
            if (entry.is_regular_file())
                out[entry.path().lexically_relative(root).generic_string()] =
                    requireValue(sha256File(entry.path()));
        return out;
    }
    Files packed() const { return digests(packDir()); }
    // What music code installs, without anything else the library may keep.
    Files installed() const {
        auto out = digests(app->scriptDir());
        std::erase_if(out, [](const auto& entry) {
            const std::filesystem::path path = entry.first;
            return !entry.first.starts_with("music_") ||
                   (path.extension() != ".cpp" && path.extension() != ".wav" &&
                    path.filename() != "voice.lua");
        });
        return out;
    }
    void show(const char* action = "ui.music.instruments") {
        actions->invoke(action);
        REQUIRE(panel->isOpen());
        settle();
        INFO(diagnostic("music.transfer.notice"));
        REQUIRE(node("music.transfer.page").visibleInTree());
    }
    ui::List& rows() { return dynamic_cast<ui::List&>(node("music.transfer.list")); }
    void toggle(std::size_t row) {
        auto& list = rows();
        REQUIRE(row < list.count());
        const auto b = list.bounds();
        const ui::Point p{b.x + 18,
                          b.y + (static_cast<float>(row) + .5f) * list.rowHeight - list.scroll()};
        REQUIRE(b.contains(p));
        r().pointer({ui::PointerEvent::Type::Down, p, 1});
        r().pointer({ui::PointerEvent::Type::Up, p, 1});
        settle();
    }
    void press(const char* id) {
        click(id);
        settle();
    }
    bool ready() { return node("music.transfer.write").enabled; }
    bool asks() { return node("music.transfer.recordings").visibleInTree(); }
    bool permitted() { return dynamic_cast<ui::Toggle&>(node("music.transfer.recordings")).on(); }
    void permit() {
        REQUIRE(asks());
        REQUIRE_FALSE(permitted());
        CHECK_FALSE(ready());
        press("music.transfer.recordings");
        REQUIRE(permitted());
    }
    void write() {
        INFO(diagnostic("music.transfer.notice"));
        REQUIRE(ready());
        press("music.transfer.write");
    }
    std::string material(const Value& fx) const {
        const auto* player = app->head().fx.find(*model::Id::parse(fx.asString()));
        REQUIRE(player);
        REQUIRE(player->patch);
        const auto* properties = player->patch->find("properties");
        REQUIRE(properties);
        REQUIRE(properties->find("material"));
        return properties->find("material")->asString();
    }
};

TEST_CASE("music transfer: collecting asks before each recording and leaves the draft alone") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.addVoice();
    f.addVoice(true);
    f.save(song.path);
    f.create();
    const auto first = f.code().text();
    const std::string mine = "note(0,79,.1)";
    f.type(mine);
    f.settle();
    const auto draft = f.music->draftKey();
    REQUIRE_FALSE(draft.empty());
    const auto version = f.app->head().version;
    const auto library = f.installed();

    // Every player is here, so the sheet offers to collect.
    f.show();
    REQUIRE(f.rows().count() == 2);
    CHECK(f.asks());
    CHECK_FALSE(f.permitted());
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.r().click("music.transfer.write"));
    f.permit();
    CHECK(f.ready());

    gui::test::snapshot(f.r(), "music-transfer-collect.png");
    // Permission covers only the selection and the check it was given for.
    SUBCASE("switch to Bring and back") {
        f.press("music.transfer.bring");
        CHECK_FALSE(f.asks());
        f.press("music.transfer.collect");
    }
    SUBCASE("refresh") { f.press("music.transfer.refresh"); }
    SUBCASE("change the selection and restore it") {
        f.toggle(0);
        if (f.asks()) CHECK_FALSE(f.permitted());
        f.toggle(0);
    }
    REQUIRE(f.asks());
    CHECK_FALSE(f.permitted());
    CHECK_FALSE(f.ready());
    CHECK(f.packed().empty());
    CHECK(f.music->draftKey() == draft);

    f.permit();
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    CHECK(f.packed().size() == 2);
    CHECK_FALSE(f.text("music.transfer.notice").empty());
    CHECK(f.installed() == library);
    CHECK(f.app->head().version == version);
    CHECK(f.music->draftKey() == draft);

    f.press("music.transfer.back");
    REQUIRE(f.panel->isOpen());
    CHECK_FALSE(f.node("music.transfer.page").visibleInTree());
    CHECK(f.code().text() == mine);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == first);
    CHECK(f.app->head().version == version);
}

TEST_CASE("music transfer: only the checked rows are written, by mouse or keyboard") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f(true);
    if (!f.music) return;
    f.addVoice();
    f.addVoice(true);
    f.save(song.path);
    f.show("ui.music.collect");
    REQUIRE(f.rows().count() == 2);
    gui::test::snapshot(f.r(), "music-transfer-small.png");
    f.press("music.transfer.clear");
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.asks());
    f.press("music.transfer.all");
    CHECK(f.asks());

    // Either row can be the sampler. Excluding it also withdraws the question.
    f.r().focus(&f.rows());
    f.r().key(SDLK_HOME);
    f.r().key(SDLK_RETURN);
    f.settle();
    const bool sampler = f.asks();
    f.toggle(0);
    f.toggle(1);
    CHECK(f.asks() != sampler);
    f.toggle(1);
    f.toggle(0);
    REQUIRE(f.asks() == sampler);
    if (sampler) f.permit();
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    const auto one = f.packed();
    REQUIRE(one.size() == 1);
    // A sampler's file is also named for its recording.
    CHECK((one.begin()->first.find('-') != std::string::npos) == sampler);

    f.press("music.transfer.refresh");
    f.press("music.transfer.all");
    // The recording in a file that is already there needs no second permission.
    REQUIRE(f.asks() != sampler);
    if (!sampler) f.permit();
    f.write();
    const auto both = f.packed();
    CHECK(both.size() == 2);
    REQUIRE(both.contains(one.begin()->first));
    CHECK(both.at(one.begin()->first) == one.begin()->second);
    f.press("music.transfer.refresh");
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.asks());
    CHECK(f.text("music.transfer.summary").find("2 s") != std::string::npos);
    gui::test::snapshot(f.r(), "music-transfer-packed.png");
}

TEST_CASE("music transfer: a blocked instrument stays put while the others are collected") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.addVoice();
    f.addVoice(true);
    f.save(song.path);
    std::filesystem::path synth, sampler;
    const auto plan = f.exec("music.collect");
    for (const auto& row : plan.find("instruments")->asArray())
        (row.find("material_hash") ? sampler : synth) = row.find("path")->asString();
    REQUIRE_FALSE(synth.empty());
    REQUIRE_FALSE(sampler.empty());
    const std::string other = "-- someone else's file";
    std::filesystem::create_directories(synth.parent_path());
    REQUIRE(writeFileAtomic(synth, other));

    f.show("ui.music.collect");
    REQUIRE(f.rows().count() == 2);
    gui::test::snapshot(f.r(), "music-transfer-blocked.png");
    f.permit();
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    CHECK(requireValue(readTextFile(synth)) == other);
    REQUIRE(std::filesystem::exists(sampler));
    const auto recording = requireValue(sha256File(sampler));

    REQUIRE(std::filesystem::remove(synth));
    f.press("music.transfer.refresh");
    f.press("music.transfer.all");
    CHECK_FALSE(f.asks());
    f.write();
    REQUIRE(std::filesystem::exists(synth));
    CHECK(requireValue(readTextFile(synth)) != other);
    CHECK(requireValue(sha256File(sampler)) == recording);
}

TEST_CASE("music transfer: an edit after the check needs a refresh before anything is written") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    const auto track = f.addVoice()["track"];
    f.save(song.path);
    const auto folder = f.packDir();
    f.show();
    REQUIRE(f.rows().count() == 1);
    CHECK_FALSE(f.asks());
    REQUIRE(f.ready());
    bool replaced = false;
    SUBCASE("the press arrives before the next display refresh") {
        f.exec("track.set", Value::object({{"track", track}, {"name", "Left bell"}}));
        f.r().click("music.transfer.write");
    }
    SUBCASE("the sheet has already noticed") {
        f.exec("track.set", Value::object({{"track", track}, {"name", "Left bell"}}));
        f.settle();
        CHECK_FALSE(f.r().click("music.transfer.write"));
    }
    SUBCASE("another branch") {
        f.exec("branch.create", Value::object({{"name", "other"}}));
        f.r().click("music.transfer.write");
    }
    SUBCASE("another project") {
        f.exec("project.new");
        f.r().click("music.transfer.write");
        replaced = true;
    }
    f.settle();
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.text("music.transfer.notice").empty());
    CHECK(Transfer::digests(folder).empty());
    f.press("music.transfer.refresh");
    if (replaced) {
        // The new project has no file yet, and so no folder to collect in.
        CHECK_FALSE(f.ready());
        CHECK_FALSE(f.text("music.transfer.notice").empty());
    } else {
        f.write();
        CHECK(f.packed().size() == 1);
    }
}

TEST_CASE("music transfer: a song with no file or no instruments says so and writes nothing") {
    gui::test::ScratchDir song("music-transfer");
    Studio f(false, true);
    if (!f.music) return;
    const char* action = "ui.music.instruments";
    SUBCASE("File menu") {}
    SUBCASE("Collect") { action = "ui.music.collect"; }
    SUBCASE("Bring") { action = "ui.music.bring"; }
    f.actions->invoke(action);
    REQUIRE(f.panel->isOpen());
    f.settle();
    const auto idle = [&] {
        CHECK_FALSE(f.text("music.transfer.notice").empty());
        CHECK_FALSE(f.node("music.transfer.write").enabled);
        CHECK_FALSE(f.node("music.transfer.recordings").visibleInTree());
        CHECK_FALSE(f.r().click("music.transfer.write"));
        CHECK(f.music->jobId().empty());
    };
    idle();
    f.exec("project.save", Value::object({{"path", (song.path / "song.json").string()}}));
    const auto version = f.app->head().version;
    f.settle();
    f.click("music.transfer.refresh");
    f.settle();
    CHECK(dynamic_cast<ui::List&>(f.node("music.transfer.list")).count() == 0);
    CHECK(f.node("music.transfer.empty").visibleInTree());
    CHECK_FALSE(f.text("music.transfer.empty").empty());
    gui::test::snapshot(f.r(), "music-transfer-empty.png");
    idle();
    CHECK_FALSE(std::filesystem::exists(f.app->mediaDir() / "instruments"));
    CHECK(f.app->head().version == version);
    // There was never a draft to go back to.
    f.click("music.transfer.back");
    f.frame();
    CHECK_FALSE(f.panel->isOpen());
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music transfer: closing stops a check, and only Cancel stops a write") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.addVoice();
    f.save(song.path);
    f.create();
    const std::string mine = "note(0,62,.25)";
    f.type(mine);
    f.settle();
    const auto draft = f.music->draftKey();
    const auto version = f.app->head().version;
    bool written = false;
    SUBCASE("close during the check") {
        f.actions->invoke("ui.music.instruments");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.panel->close();
        CHECK(f.music->jobId().empty());
        f.settle();
    }
    SUBCASE("cancel the write") {
        f.show();
        REQUIRE(f.ready());
        f.holdJobs = true;
        f.click("music.transfer.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        // Lay out the Cancel button without polling the job.
        f.r().frame(false);
        f.click("music.transfer.cancel");
        f.settle();
        CHECK_FALSE(f.text("music.transfer.notice").empty());
    }
    SUBCASE("finish the write hidden") {
        f.show();
        f.holdJobs = true;
        f.click("music.transfer.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.panel->close();
        CHECK_FALSE(f.music->jobId().empty());
        f.settle();
        written = true;
    }
    SUBCASE("reopen during the write and try to start something else") {
        f.show();
        f.holdJobs = true;
        f.click("music.transfer.write");
        const auto job = f.music->jobId();
        REQUIRE_FALSE(job.empty());
        f.panel->close();
        f.actions->invoke("ui.music.instruments");
        REQUIRE(f.panel->isOpen());
        f.r().frame(false);
        CHECK(f.music->jobId() == job);
        for (const char* id : {"music.transfer.refresh", "music.transfer.bring",
                               "music.transfer.clear", "music.transfer.write"}) {
            CAPTURE(id);
            f.r().click(id);
            CHECK(f.music->jobId() == job);
        }
        f.actions->invoke("ui.music.new");
        CHECK(f.music->jobId() == job);
        f.settle();
        written = true;
    }
    CHECK(f.packed().size() == (written ? 1u : 0u));
    CHECK(f.app->head().version == version);
    CHECK(f.music->draftKey() == draft);

    // The sheet is usable again, and the draft is still behind it.
    f.show("ui.music.collect");
    f.press("music.transfer.refresh");
    REQUIRE(f.rows().count() == 1);
    if (!written) f.write();
    CHECK(f.packed().size() == 1);
    f.press("music.transfer.back");
    CHECK(f.code().text() == mine);
    CHECK(f.music->draftKey() == draft);
}

TEST_CASE(
    "music transfer: another studio brings the players and recordings without editing the song") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Value glass, tape, notes, item;
    std::string binding, recording;
    Transfer::Files definitions;
    std::filesystem::path donorScripts;
    {
        Transfer donor;
        if (!donor.music) return;
        glass = donor.addVoice();
        donor.setRing(glass["fx"], .42);
        tape = donor.addVoice(true);
        item = donor.exec("music.write", Value::object({{"track", tape["track"]},
                                                        {"source", "note(.5,69,1,90)"}}))["item"];
        notes = donor.exec("midi.notes", Value::object({{"item", item}}))["notes"];
        REQUIRE(notes.size() == 1);
        donor.save(song.path);
        donor.show();
        donor.permit();
        donor.write();
        INFO(donor.diagnostic("music.transfer.notice"));
        REQUIRE(donor.packed().size() == 2);
        definitions = donor.installed();
        donorScripts = donor.app->scriptDir();
        binding = donor.material(tape["fx"]);
        REQUIRE(binding == tape["sample_input"].asString());
        recording = requireValue(
            sha256File(std::filesystem::path(tape["properties"]["material"].asString())));
    }
    REQUIRE_FALSE(std::filesystem::exists(donorScripts));

    Transfer f;
    if (!f.music) return;
    f.exec("project.open", Value::object({{"path", (song.path / "song.json").string()}}));
    REQUIRE(f.material(tape["fx"]) == binding);
    const auto glassId = *model::Id::parse(glass["fx"].asString());
    const auto tapeId = *model::Id::parse(tape["fx"].asString());
    REQUIRE_FALSE(f.app->instanceOf(glassId));
    REQUIRE_FALSE(f.app->instanceOf(tapeId));
    f.create();
    const std::string mine = "note(0,64,.5)";
    f.type(mine);
    f.settle();
    const auto draft = f.music->draftKey();
    const auto version = f.app->head().version;
    const auto files = f.packed();

    // The players are missing, so the sheet offers to bring them. A look at
    // it installs nothing.
    f.show();
    REQUIRE(f.rows().count() == 2);
    CHECK_FALSE(f.asks());
    CHECK(f.installed().empty());
    gui::test::snapshot(f.r(), "music-transfer-bring.png");
    CHECK(f.app->head().version == version);
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    CHECK(f.installed() == definitions);
    CHECK(f.packed() == files);
    CHECK(f.app->head().version == version);
    CHECK(f.material(tape["fx"]) == binding);
    const auto here = f.app->scriptDir() / ("music_" + binding.substr(7, 32)) /
                      ("material-" + binding.substr(40) + ".wav");
    REQUIRE(std::filesystem::is_regular_file(here));
    CHECK(std::filesystem::equivalent(here.parent_path().parent_path(), f.app->scriptDir()));
    CHECK(requireValue(sha256File(here)) == recording);
    CHECK(f.app->instanceOf(glassId));
    CHECK(f.app->instanceOf(tapeId));
    CHECK(f.read(glass["fx"])["controls"].at(0).find("value")->asDouble() == doctest::Approx(.42));
    CHECK(f.exec("midi.notes", Value::object({{"item", item}}))["notes"] == notes);
    CHECK(f.music->draftKey() == draft);

    f.press("music.transfer.refresh");
    CHECK_FALSE(f.ready());
    CHECK(f.app->head().version == version);
    CHECK(f.material(tape["fx"]) == binding);
    CHECK(f.installed() == definitions);
    f.press("music.transfer.back");
    CHECK(f.code().text() == mine);
    CHECK(f.music->draftKey() == draft);
}

TEST_CASE("music transfer: the studio can reload a recording restored by another window") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f(true);
    if (!f.music) return;
    auto tape = f.addVoice(true);
    const auto id = *model::Id::parse(tape["fx"].asString());
    f.save(song.path);
    const auto file = std::filesystem::path(tape["properties"]["material"].asString());
    const auto parked = f.dir / "backup.wav";
    const auto settleAudio = [&] {
        do {
            f.manualBackend->run(2);
            f.app->tick();
            std::this_thread::yield();
        } while (f.app->preparingAudio());
    };
    settleAudio();
    REQUIRE(f.app->instanceOf(id));
    f.show("ui.music.collect");
    f.permit();
    f.write();
    const auto version = f.app->head().version;
    std::filesystem::rename(file, parked);
    f.exec("fx.restart", Value::object({{"fx", tape["fx"]}}));
    settleAudio();
    REQUIRE_FALSE(f.app->instanceOf(id));
    std::filesystem::rename(parked, file);
    const auto before = f.installed();
    f.show();
    REQUIRE(f.ready());
    CHECK(f.text("music.transfer.write").find("Reload") != std::string::npos);
    gui::test::snapshot(f.r(), "music-transfer-reload.png");
    f.write();
    settleAudio();
    CHECK(f.app->instanceOf(id));
    CHECK(f.installed() == before);
    CHECK(f.app->head().version == version);
    CHECK(f.material(tape["fx"]) == tape["sample_input"].asString());
    f.press("music.transfer.refresh");
    CHECK_FALSE(f.ready());
}

TEST_CASE("music transfer: a project missing its voice opens on the receiving side") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    {
        Transfer donor;
        if (!donor.music) return;
        donor.addVoice();
        donor.save(song.path);
    }
    Transfer f;
    if (!f.music) return;
    f.exec("project.open", Value::object({{"path", (song.path / "song.json").string()}}));
    f.show();
    CHECK_FALSE(f.ready());
    CHECK(f.text("music.transfer.detail").find("sending studio") != std::string::npos);
    CHECK(f.text("music.transfer.summary").find("This studio") != std::string::npos);
}

TEST_CASE("music transfer: saving clears the reminder and keeps the checked recordings") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.save(song.path);
    f.addVoice(true);
    f.show("ui.music.collect");
    f.permit();
    REQUIRE(f.ready());
    CHECK(f.text("music.transfer.folder").find("Save the latest") != std::string::npos);
    f.exec("project.save");
    f.settle();
    CHECK(f.text("music.transfer.folder").find("Save the latest") == std::string::npos);
    CHECK(f.permitted());
    CHECK(f.ready());
}

TEST_CASE("music transfer: a disabled player is explained before choosing what to install") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    auto glass = f.addVoice();
    f.save(song.path);
    auto mode = Value::object({{"plugin", glass["plugin"]}, {"mode", "disable"}});
    f.exec("plugin.override", mode);
    f.show();
    CHECK(f.text("music.transfer.detail").find("disabled") != std::string::npos);
    CHECK(f.text("music.transfer.detail").find("FX window") != std::string::npos);
    CHECK_FALSE(f.ready());
    f.press("music.transfer.collect");
    CHECK(f.ready());
    f.write();
    CHECK(f.packed().size() == 1);
    mode["mode"] = "normal";
    f.exec("plugin.override", mode);
    f.show();
    CHECK(f.text("music.transfer.summary").find("Project media") != std::string::npos);
}
}  // namespace

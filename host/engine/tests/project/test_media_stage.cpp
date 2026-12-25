// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The media a save puts into another folder: made there first, then put in place.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "app_test_support.h"
#include "project/media_stage.h"
#include "project/pending_folder.h"

using namespace app_test;
using Originals = MediaStage::Originals;
using Files = std::vector<fs::path>;

namespace {

struct Rig {
    Root root;
    const fs::path from = root.path / "old/media", to = root.path / "song/media";
    std::optional<MediaStage> stage;

    void begin(Originals originals) { stage.emplace(from, to, originals); }
    void write(const fs::path& file, const std::string& text) const {
        REQUIRE(writeFileAtomic(file, text));
    }
    static std::string text(const fs::path& file) {
        const auto read = readTextFile(file);
        return read ? *read : "(" + read.error().code + ")";
    }
    // Every file under the new project's folder, the pending ones by their number.
    std::vector<std::string> there() const {
        std::vector<std::string> out;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(root.path / "song", ec), end; !ec && it != end;
             it.increment(ec))
            if (it->is_regular_file())
                out.push_back(it->path().lexically_relative(to).generic_string());
        std::sort(out.begin(), out.end());
        return out;
    }
    // Whether the disk of the temporary folder can give a file a second name.
    bool links() const {
        const fs::path a = root.path / "a", b = root.path / "b";
        write(a, "x");
        const bool linked = linkFile(a, b).ok();
        std::error_code ec;
        fs::remove(a, ec);
        fs::remove(b, ec);
        return linked;
    }
};

struct NoLinks {
    explicit NoLinks(bool on = true) { setPlainRenamesForTesting(on); }
    ~NoLinks() { setPlainRenamesForTesting(false); }
};

}  // namespace

TEST_CASE_FIXTURE(Rig, "media whose originals go are not copied within a disk") {
    write(from / "rec/Vocal-1.wav", "a long recording");
    const Files files{"rec/Vocal-1.wav"};
    const auto before = fileIdentity(from / files[0]);
    REQUIRE(before);
    begin(Originals::Go);
    SUBCASE("a second name does") {
        if (!links()) return;
        REQUIRE(stage->make(files));
        REQUIRE(stage->place(files));
        CHECK(fileIdentity(to / files[0]) == before);
    }
    SUBCASE("a disk without them gets a copy, and the rest is the same") {
        const NoLinks refused;
        REQUIRE(stage->make(files));
        REQUIRE(stage->place(files));
        CHECK(fileIdentity(to / files[0]) != before);
    }
    SUBCASE("a file that has a second name already gets a copy") {
        // It may be the media of another project, which must not change with this one's.
        if (!links()) return;
        REQUIRE(linkFile(from / files[0], root.path / "another project's.wav"));
        REQUIRE(stage->make(files));
        REQUIRE(stage->place(files));
        CHECK(fileIdentity(to / files[0]) != before);
    }
    CHECK(text(to / files[0]) == "a long recording");
    CHECK(text(from / files[0]) == "a long recording");
    stage->keep();
    stage.reset();
    CHECK(there() == std::vector<std::string>{"rec/Vocal-1.wav"});
}

TEST_CASE_FIXTURE(Rig,
                  "media whose originals stay are copied: neither project changes with the other") {
    write(from / "loop.wav", "loop");
    begin(Originals::Stay);
    REQUIRE(stage->make({"loop.wav"}));
    REQUIRE(stage->place({"loop.wav"}));
    CHECK(text(to / "loop.wav") == "loop");
    CHECK(fileIdentity(to / "loop.wav") != fileIdentity(from / "loop.wav"));
}

TEST_CASE_FIXTURE(
    Rig, "nothing has its place before all files are made, and nothing stays of a save that ends") {
    write(from / "a.wav", "a");
    write(from / "rec/b.wav", "b");
    const Files files{"a.wav", "rec/b.wav"};
    Originals originals = Originals::Go;
    SUBCASE("linked") {}
    SUBCASE("copied") { originals = Originals::Stay; }
    begin(originals);
    REQUIRE(stage->make(files));
    CHECK(stage->made(files));
    for (const auto& file : there()) CHECK_MESSAGE(file.starts_with(".pending/"), file);
    CHECK_FALSE(there().empty());
    CHECK(stage->placed().empty());
    SUBCASE("before they got their places") {}
    SUBCASE("after") {
        REQUIRE(stage->place(files));
        CHECK(stage->placed() == Files{to / "a.wav", to / "rec/b.wav"});
        if (originals == Originals::Stay) return;  // what a save as copied, it finds again
    }
    stage.reset();
    CHECK_FALSE(fs::exists(root.path / "song"));
    CHECK(text(from / "a.wav") == "a");
    CHECK(text(from / "rec/b.wav") == "b");
}

TEST_CASE_FIXTURE(Rig, "what came or changed since is made again, and nothing else") {
    Originals originals = Originals::Go;
    bool links = true;
    SUBCASE("linked") {}
    SUBCASE("copied, as the originals go") { links = false; }
    SUBCASE("copied") { originals = Originals::Stay; }
    const NoLinks refused(!links);
    write(from / "a.wav", "first a");
    write(from / "b.wav", "b");
    write(from / "gone.wav", "undone meanwhile");
    begin(originals);
    REQUIRE(stage->make({"a.wav", "b.wav", "gone.wav"}));
    write(from / "a.wav", "second a");  // as a sidecar is written anew
    write(from / "c.wav", "c");
    const Files files{"a.wav", "b.wav", "c.wav"};
    CHECK_FALSE(stage->made(files));
    CHECK(stage->made({"b.wav"}));
    CHECK_FALSE(stage->place(files));  // never the old one
    std::vector<fs::path> again;
    REQUIRE(stage->make(files, {.stop = {}, .progress = [&](double, const fs::path& file) {
                                    if (again.empty() || again.back() != file)
                                        again.push_back(file);
                                }}));
    CHECK(again == Files{"a.wav", "c.wav"});
    CHECK(stage->made(files));
    REQUIRE(stage->place(files));
    stage->keep();
    CHECK(there() == std::vector<std::string>{"a.wav", "b.wav", "c.wav"});
    CHECK(text(to / "a.wav") == "second a");
    CHECK(text(to / "b.wav") == "b");
    CHECK(text(to / "c.wav") == "c");
}

TEST_CASE_FIXTURE(Rig, "a file that is gone by the time it is made is left out") {
    Originals originals = Originals::Go;
    SUBCASE("the originals go") {}
    SUBCASE("the originals stay") { originals = Originals::Stay; }
    write(from / "a.wav", "a");
    begin(originals);
    REQUIRE(stage->make({"a.wav", "gone.jsonl"}));
    CHECK_FALSE(stage->made({"a.wav", "gone.jsonl"}));
    CHECK_FALSE(stage->place({"a.wav", "gone.jsonl"}));  // the project may need it after all
    REQUIRE(stage->place({"a.wav"}));
    stage->keep();
    CHECK(there() == std::vector<std::string>{"a.wav"});
}

TEST_CASE_FIXTURE(Rig, "a file that has its place already") {
    write(from / "a.wav", "same");
    write(to / "a.wav", "same");
    const Files files{"a.wav"};
    SUBCASE("is refused with other bytes when the originals go: it is another project's") {
        write(to / "a.wav", "also");
        begin(Originals::Go);
        CHECK(requireError(stage->make(files)).code == "project.media_exists");
        CHECK(text(to / "a.wav") == "also");
    }
    SUBCASE("is refused when it is only a way to the original, which goes") {
        std::error_code ec;
        fs::remove_all(to);
        SUBCASE("itself") {
            fs::create_directories(to);
            fs::create_symlink(from / "a.wav", to / "a.wav", ec);
        }
        SUBCASE("its folder") { fs::create_directory_symlink(from, to, ec); }
        if (ec) return;  // Windows lets only some users make one
        begin(Originals::Go);
        CHECK(requireError(stage->make(files)).code == "project.media_exists");
    }
    SUBCASE("is used when it has the same bytes") {
        Originals originals = Originals::Stay;
        SUBCASE("while the originals stay") {}
        SUBCASE("when they go") { originals = Originals::Go; }
        SUBCASE("when they go, as a second name of the original") {
            originals = Originals::Go;
            fs::remove(to / "a.wav");
            if (!linkFile(from / "a.wav", to / "a.wav")) return;
        }
        begin(originals);
        const auto before = fileIdentity(to / "a.wav");
        REQUIRE(stage->make(files));
        SUBCASE("as long as it has them") {
            REQUIRE(stage->place(files));
            CHECK(fileIdentity(to / "a.wav") == before);
            CHECK(stage->placed().empty());
        }
        SUBCASE("and not once it has others") {
            write(to / "a.wav", "other");
            CHECK_FALSE(stage->made(files));
            CHECK_FALSE(stage->place(files));
        }
    }
    SUBCASE("is a conflict when it has other bytes") {
        write(to / "a.wav", "also");
        begin(Originals::Stay);
        CHECK(requireError(stage->make(files)).code == "media.conflict");
        CHECK(text(to / "a.wav") == "also");
    }
    SUBCASE("is never replaced when it came after the copy was made") {
        begin(Originals::Stay);
        write(from / "b.wav", "mine");
        REQUIRE(stage->make({"b.wav"}));
        write(to / "b.wav", "theirs");
        CHECK_FALSE(stage->place({"b.wav"}));
        CHECK(text(to / "b.wav") == "theirs");
    }
    stage.reset();
    CHECK(fs::exists(to / "a.wav"));
    CHECK(fs::exists(from / "a.wav"));
    CHECK_FALSE(fs::exists(to / ".pending"));
}

TEST_CASE_FIXTURE(Rig, "copying says how far it is and can be stopped within a file") {
    const NoLinks refused;
    write(from / "big.wav", std::string(5u << 20, 'x'));
    write(from / "small.wav", "y");
    const Files files{"big.wav", "small.wav"};
    begin(Originals::Go);
    std::vector<double> heard;
    const auto listen = [&](double fraction, const fs::path&) { heard.push_back(fraction); };
    SUBCASE("to the end") {
        REQUIRE(stage->make(files, {.stop = {}, .progress = listen}));
        CHECK(std::is_sorted(heard.begin(), heard.end()));
        CHECK(heard.size() > 4);
        CHECK(heard.front() == 0.0);
        CHECK(heard.back() == 1.0);
    }
    SUBCASE("stopped") {
        const auto half = [&] { return !heard.empty() && heard.back() > 0.3; };
        CHECK(requireError(stage->make(files, {.stop = half, .progress = listen})).code ==
              "save.stopped");
        CHECK(heard.back() < 0.9);
        SUBCASE("for good") {
            stage.reset();
            CHECK_FALSE(fs::exists(root.path / "song"));
        }
        SUBCASE("and gone on with") {
            REQUIRE(stage->make(files));
            REQUIRE(stage->place(files));
            CHECK(fs::file_size(to / "big.wav") == 5u << 20);
        }
    }
    CHECK(fs::file_size(from / "big.wav") == 5u << 20);
}

TEST_CASE_FIXTURE(Rig, "a file that went since it was listed does not stop the others") {
    write(from / "a.wav", "a");
    const Files listed{"a.wav", "a.rec.json.tmp"};
    for (const Originals originals : {Originals::Go, Originals::Stay}) {
        begin(originals);
        REQUIRE(stage->make(listed));
        CHECK_FALSE(stage->made(listed));
        CHECK_FALSE(stage->place(listed));
        CHECK(stage->made({"a.wav"}));
        REQUIRE(stage->place({"a.wav"}));
        stage.reset();
        fs::remove_all(root.path / "song");
    }
}

TEST_CASE_FIXTURE(Rig, "what a crashed save left in the folder goes with the next one") {
    // Its process is gone, so nobody holds the lock.
    write(to / ".pending/1-1/session.lock", "");
    write(to / ".pending/1-1/1.wav", "half a rec");
    write(from / "a.wav", "a");
    begin(Originals::Stay);
    REQUIRE(stage->make({"a.wav"}));
    REQUIRE(stage->place({"a.wav"}));
    stage->keep();
    CHECK(there() == std::vector<std::string>{"a.wav"});
}

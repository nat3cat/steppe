// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A merge runs a branch's imports again. By then another file may lie where the first was, or none.
#include <algorithm>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "edits/branched_host.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/midi/midi.h"
#include "supple/test/smf_files.h"

using namespace warp_test;

namespace {

enum class Now { Same, Others, Gone };
enum class History { Kept, Read, ReadOfNames };  // from a file that has only the files' names

// For age(): takes out of the history what an older build did not record of the files.
void withoutFiles(json::Value& value) {
    if (value.isArray())
        for (json::Value& one : value.asArray()) withoutFiles(one);
    if (!value.isObject()) return;
    for (const char* recorded : {"media", "midi_data"})
        if (value.find("command")) value["args"].asObject().erase(recorded);
    for (auto& entry : value.asObject()) withoutFiles(entry.value);
}

struct Imports : Branched {
    std::filesystem::path in = root / "in";

    Imports() {
        std::filesystem::create_directories(in);
        for (int scene = 0; scene < 3; ++scene) run("scene.add");
        run("track.add");
        write(1);
    }
    // The files as somebody bounces them for the `take`th time.
    void write(unsigned take) {
        const std::size_t frames = 24000 + 960 * take;
        sound("vox.wav", take, 1, frames);
        sound("hit.wav", 10 + take, 1, frames);
        sound("near.wav", 20 + take, 1, 4 * frames);  // two microphones of one recording
        sound("room.wav", 20 + take, .5, 4 * frames);
        const int pitch = 40 + static_cast<int>(take);
        midi("song.mid", smf_files::file({smf_files::Track("Bass").note(0, 2, pitch).note(2, 2, 43),
                                          smf_files::Track("Drums").note(0, 10, pitch)}));
        midi("riff.mid", smf_files::file({smf_files::Track("Riff").note(1, 1, pitch)}));
    }
    void lies(Now now) {
        if (now == Now::Others) write(2);
        if (now == Now::Gone) std::filesystem::remove_all(in);
    }
    void sound(const char* name, unsigned seed, float level, std::size_t frames) const {
        std::minstd_rand random(seed);
        std::uniform_real_distribution<float> any(-1, 1);
        audio::AudioData audio;
        audio.sampleRate = 48000;
        audio.channels.assign(1, {});
        float slow = 0;
        for (std::size_t n = 0; n < frames; ++n)
            audio.channels[0].push_back(level * (slow += .1F * (any(random) - slow)));
        REQUIRE(audio::writeWav(in / name, audio));
    }
    void midi(const char* name, const smf_files::Bytes& bytes) const {
        REQUIRE(writeFileAtomic(in / name, bytes));
    }
    // All that a branch can import with, one step each but for the batch.
    void import() {
        run("item.add", R"({"track":"tr_1","position":8,"audio_file":"in/vox.wav"})");
        run("item.add", R"({"track":"tr_1","position":16,"midi_file":"in/song.mid"})");
        run("item.add",
            R"({"track":"tr_2","position":16,"midi_file":"in/song.mid","midi_channel":10})");
        run("clip.add", R"({"track":"tr_1","scene":"sc_1","audio_file":"in/hit.wav"})");
        run("clip.add", R"({"track":"tr_2","scene":"sc_1","midi_file":"in/song.mid",
                            "midi_track":0,"context_at":{"bar":1}})");
        const auto job = [&](const char* command, const char* args) {
            finish(command, *json::parse(args));
        };
        job("item.import", R"({"files":["in/near.wav","in/room.wav","in/song.mid"],
                               "midi_parts":true})");
        job("clip.import",
            R"({"files":["in/vox.wav","in/riff.mid"],"track":"tr_2","scene":"sc_2"})");
    }
    // Main goes on, and the project may be opened again.
    void goesOn(History history) {
        if (history == History::Kept) {
            run("branch.switch", R"({"name":"main"})");
            run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        } else {
            age([&](json::Value& song) {
                thisBuild(song);
                if (history == History::ReadOfNames) withoutFiles(song);
            });
        }
    }
    void onMain(const std::function<void()>& edit) {
        run("branch.switch", R"({"name":"main"})");
        edit();
        run("branch.switch", R"({"name":"idea"})");
    }

    // Every item and clip of a branch with what it plays.
    std::multiset<std::string> contents(const char* branch = "main") const {
        const model::Session& s = *app->versions().head(branch);
        std::multiset<std::string> out;
        const auto add = [&](const auto& object, json::Value where) {
            const model::Take& take = *s.takes.find(object.takes.front());
            where["length"] = object.length;
            if (const auto* sound = s.media.find(*take.source))
                where["sound"] = model::toJson(*sound);
            else
                where["notes"] = model::toJson(*s.midi.find(*take.source));
            out.insert(json::writeCompact(where));
        };
        for (const auto& e : s.items)
            add(*e.value, json::Value::object({{"at", e.value->position}}));
        for (const auto& e : s.clips) add(*e.value, json::Value::object({{"clip", e.value->name}}));
        return out;
    }
};

}  // namespace

TEST_CASE("a merge brings the files that a branch imported, whatever lies there by now") {
    for (const Now now : {Now::Same, Now::Others, Now::Gone})
        for (const bool copies : {true, false})
            for (const History history : {History::Kept, History::Read, History::ReadOfNames}) {
                CAPTURE(int(now));
                CAPTURE(copies);
                CAPTURE(int(history));
                Imports h;
                h.run("project.save", R"({"path":"song.json"})");
                h.app->setCopyImportedMedia(copies);
                h.branch();
                h.import();
                const auto branch = h.contents("idea");
                REQUIRE(branch.size() == 12);
                REQUIRE(std::ranges::count_if(h.app->head().media, [](const auto& e) {
                            return !e.value->recording.empty();
                        }) == 2);
                h.lies(now);
                h.goesOn(history);
                h.merge();
                CHECK(h.contents() == branch);
                CHECK(model::checkInvariants(h.app->head()));
            }
}

TEST_CASE("a merge brings a file that main has imported too, once") {
    for (const Now now : {Now::Same, Now::Gone})
        for (const History history : {History::Kept, History::Read, History::ReadOfNames}) {
            CAPTURE(int(now));
            CAPTURE(int(history));
            Imports h;
            h.branch();
            h.run("item.add", R"({"track":"tr_1","position":8,"audio_file":"in/vox.wav"})");
            h.run("item.set", R"({"item":"it_2","mute":true})");
            h.finish("item.import",
                     *json::parse(R"({"files":["in/near.wav","in/room.wav"],"position":4})"));
            h.run("audio.recording.detach", R"({"items":["it_3"]})");
            h.onMain([&] {
                h.run("item.add", R"({"track":"tr_2","position":2,"audio_file":"in/hit.wav"})");
                h.run("item.add", R"({"track":"tr_2","position":4,"audio_file":"in/room.wav"})");
                h.run("item.add", R"({"track":"tr_2","position":6,"audio_file":"in/vox.wav"})");
            });
            h.lies(now);
            h.goesOn(history);
            h.merge();
            const model::Session& s = h.app->head();
            CHECK(s.items.size() == 7);
            CHECK(s.media.size() == 5);  // the song's own, and four files
            const auto source = [&](unsigned item) {
                const auto& takes = s.items.find({Kind::Item, item})->takes;
                return s.takes.find(takes.front())->source;
            };
            CHECK(source(5) == source(4));  // vox
            CHECK(s.items.find({Kind::Item, 5})->mute);
            CHECK(source(7) == source(3));  // room
            CHECK(model::checkInvariants(s));
        }
}

TEST_CASE("a file that both branches imported stays one, whichever is merged next") {
    for (const bool mainFirst : {true, false})
        for (const bool saved : {true, false}) {
            CAPTURE(mainFirst);
            CAPTURE(saved);
            Imports h;
            // Whether it took the other's line over.
            const auto merge = [&](const std::string& from, const std::string& into) {
                h.run("branch.switch", R"({"name":")" + into + R"("})");
                const auto merged =
                    h.run("branch.merge", R"({"from":")" + from + R"(","into":")" + into + R"("})");
                if (saved) {
                    h.run("project.save", R"({"path":"song.json"})");
                    h.run("project.open", R"({"path":"song.json"})");
                }
                return merged.find("fast_forward")->asBool();
            };
            const std::string one = mainFirst ? "main" : "idea",
                              other = mainFirst ? "idea" : "main";
            h.branch();
            h.run("item.add", R"({"track":"tr_1","position":8,"audio_file":"in/vox.wav"})");
            h.onMain([&] {
                h.run("item.add", R"({"track":"tr_2","position":6,"audio_file":"in/vox.wav"})");
            });
            CHECK_FALSE(merge(one, other));  // finds the file there
            h.run("item.add", R"({"track":"tr_2","position":12,"audio_file":"in/vox.wav"})");
            h.run("branch.switch", R"({"name":")" + one + R"("})");
            h.run("track.set", R"({"track":"tr_1","name":"Went on"})");
            CHECK_FALSE(merge(other, one));  // knows what both have
            h.run("item.add", R"({"track":"tr_2","position":14,"audio_file":"in/vox.wav"})");
            h.run("branch.switch", R"({"name":")" + other + R"("})");
            h.run("track.set", R"({"track":"tr_2","name":"Went on too"})");
            CHECK_FALSE(merge(one, other));
            CHECK(merge(other, one));               // nothing of its own since
            CHECK(h.contents("main").size() == 5);  // the song's own item, and four
            CHECK(h.contents("main") == h.contents("idea"));
            for (const char* branch : {"main", "idea"}) {
                const model::Session& s = *h.app->versions().head(branch);
                CHECK(s.media.size() == 2);
                CHECK(s.tracks.find({Kind::Track, 1})->name == "Went on");
                CHECK(s.tracks.find({Kind::Track, 2})->name == "Went on too");
                CHECK(model::checkInvariants(s));
            }
        }
}

TEST_CASE("notes that a batch imported and changed are merged as they became") {
    for (const Now now : {Now::Same, Now::Others, Now::Gone})
        for (const History history : {History::Kept, History::Read, History::ReadOfNames}) {
            if (now != Now::Same && history == History::ReadOfNames) continue;  // can't be known
            CAPTURE(int(now));
            CAPTURE(int(history));
            Imports h;
            h.branch();
            h.run("batch", R"({"steps":[
                {"command":"item.add","args":{"track":"tr_1","position":8,
                                              "midi_file":"in/riff.mid"}},
                {"command":"midi.edit","args":{"item":"it_2",
                    "ops":[{"op":"move","notes":[0],"semitones":12}]}}]})");
            const auto branch = h.contents("idea");
            h.lies(now);
            h.goesOn(history);
            h.merge();
            CHECK(h.contents() == branch);
        }
}

TEST_CASE("files that a merge brought are merged further, when their own branch is gone too") {
    for (const bool copies : {true, false}) {
        CAPTURE(copies);
        Imports h;
        h.run("project.save", R"({"path":"song.json"})");
        h.app->setCopyImportedMedia(copies);
        h.run("branch.create", R"({"name":"other"})");
        h.branch();
        h.import();
        const auto branch = h.contents("idea");
        h.run("branch.switch", R"({"name":"main"})");
        h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        h.lies(Now::Gone);
        h.merge();
        h.run("branch.delete", R"({"name":"idea"})");
        h.run("project.save", R"({"path":"song.json"})");
        h.run("project.open", R"({"path":"song.json"})");
        h.run("branch.switch", R"({"name":"other"})");
        h.run("track.set", R"({"track":"tr_2","name":"And so did the other"})");
        h.run("branch.merge", R"({"from":"main","into":"other"})");
        CHECK(h.contents("other") == branch);
    }
}

TEST_CASE("what a file held is taken only for that file") {
    Imports h;
    const auto refused = [&](const char* command, const std::string& args) {
        const Error e = requireError(h.call(command, args));
        return e.code + " " + e.path;
    };
    const std::string where = R"({"track":"tr_1","position":8,)",
                      cell = R"({"track":"tr_1","scene":"sc_1",)";
    const std::string sum(64, '0');
    const std::string sound = R"("media":{"path":")" + (h.in / "vox.wav").generic_string() +
                              R"(","hash":"sha256:)" + sum +
                              R"(","format":"wav","sample_rate":48000,"channels":1,"frames":9})",
                      notes = R"("midi_data":"sha256:)" + sum + "\"";
    for (const auto& [command, at] : {std::pair{"item.add", where}, {"clip.add", cell}}) {
        CAPTURE(std::string(command));
        const std::string source = std::string(command).substr(0, 4) + ".source ";
        CHECK(refused(command, at + sound + "}") == source + "/args/media");
        CHECK(refused(command, at + notes + "}") == source + "/args/midi_data");
        CHECK(refused(command, at + R"("audio_file":"in/vox.wav",)" + sound + "}") ==
              "media.changed /args/audio_file");
        CHECK(refused(command, at + R"("midi_file":"in/riff.mid",)" + notes + "}") ==
              "media.changed /args/midi_file");
    }
}

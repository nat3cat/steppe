// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Words of an instrument: tried on a key or a note, and kept on a track.
#include "music/music_keys.h"

namespace {
using namespace music_keys;

const std::string kSpeaking = R"lua(local lip=knob("Lip",.2,0,1)
local v=instrument("Pane",sine(pitch)*lip*adsr(0,0,1,.04),{
    gain=.25, words={strike={}, mm={Lip=.25}, cry={Lip=.9}}})
play(v,phrase([[
1: C4:q(strike) D4:q(mm) [C4 E4]:h(cry)
]]), {gain=.25})
)lua";

TEST_CASE("music words: ask the instrument, then try any word on a key or inside a note") {
    Keys k(false);
    const auto version = k.app->head().version;
    auto check = k.run("music.check",
                       Value::object({{"source", kSpeaking}, {"outline", true}, {"at", 1.25}}));
    auto words = check["instrument_words"]["Pane"];
    CHECK(words["strike"] == Value::object());
    CHECK(words["mm"]["Lip"]["amount"] == .25);
    CHECK(words["mm"]["Lip"]["value"] == .45);
    CHECK(words["cry"]["Lip"]["clamped"] == true);
    CHECK(check["outline"].size() == 4);
    CHECK(check["outline"].asArray().at(1).find("word")->asString() == "mm");
    CHECK(check["active"].asArray().at(0).find("word")->asString() == "mm");
    CHECK(check["turns"]["events"] == 3);
    CHECK(check["turns"]["clamped"] == 2);

    auto trace = k.run("music.trace", Value::object({{"source", kSpeaking}, {"event", 3}}));
    CHECK(trace["solo"]["word"] == "cry");
    CHECK(trace["solo"]["turn"] == words["cry"]);

    auto say = Value::object({{"source", kSpeaking}, {"key", 69}, {"word", "mm"}});
    auto path = k.run("music.trace", say);
    CHECK(path["word"] == "mm");
    CHECK(path["turn"] == words["mm"]);
    CHECK(path["peak"].asDouble() == doctest::Approx(.45 * .25).epsilon(1e-4));
    bool saw = false;
    for (const auto& stage : path["stages"].asArray())
        if (const auto* t = stage.find("turn")) {
            CHECK(*t == words["mm"]["Lip"]);
            saw = true;
        }
    CHECK(saw);

    say["preview"] = false;
    say["include_audio"] = false;
    const auto heard = k.run("music.preview", say);
    CHECK(*heard.find("turn") == words["mm"]);
    CHECK(heard.find("peak")->asDouble() == doctest::Approx(.45 * .25).epsilon(1e-4));
    say["word"] = "hush";
    const auto bad = requireError(k.call("music.preview", say));
    CHECK(bad.code == "music.word");
    CHECK(bad.path == "/args/word");
    CHECK(bad.hint.find("mm") != std::string::npos);
    auto noKey = Value::object({{"source", kSpeaking}, {"word", "mm"}});
    CHECK(requireError(k.call("music.preview", noKey)).code == "music.key");

    auto file = (k.dir.path / "Pane.instrument").string();
    auto saved = k.run("music.instrument",
                       Value::object({{"source", kSpeaking}, {"target", "file"}, {"path", file}}));
    auto opened = Value::object({{"voice_file", file}, {"voice_hash", saved["voice_hash"]}});
    CHECK(k.run("music.check", opened)["instrument_words"]["Pane"] == words);
    opened["key"] = 69;
    opened["word"] = "mm";
    opened["preview"] = false;
    opened["include_audio"] = false;
    CHECK(k.run("music.preview", opened)["path"] == *heard.find("path"));
    CHECK(k.app->head().version == version);
}

TEST_CASE("music words: try another word inside a scheduled note and leave the song alone") {
    Keys k(false);
    const auto item =
        k.run("music.write", Value::object({{"source", kSpeaking}, {"new_track", true}}))["item"];
    const auto version = k.app->head().version;
    const auto saved = k.run("music.get", Value::object({{"item", item}}));
    auto q = Value::object({{"item", item}, {"event", 3}, {"word", "mm"}});
    const auto trace = k.run("music.trace", q);
    auto solo = *trace.find("solo");
    CHECK(solo["word"] == "mm");
    CHECK(solo["turn"]["Lip"]["amount"] == .25);
    CHECK(solo["length"] == 2);
    CHECK(solo["pitch"] == 60);
    CHECK(solo["velocity"].asDouble() == doctest::Approx(96. / 127));
    auto hear = [&](Value args) {
        args["preview"] = false;
        args["include_audio"] = false;
        return k.run("music.preview", std::move(args));
    };
    const auto heard = hear(q);
    REQUIRE(heard.find("solo"));
    CHECK(*heard.find("solo") == solo);
    auto text = kSpeaking;
    text.replace(text.find("(cry)"), 5, "(mm)");
    const auto expect = hear(Value::object({{"source", text}, {"event", 3}}));
    CHECK(*heard.find("path") == *expect.find("path"));
    auto stage =
        std::find_if(trace.find("stages")->asArray().begin(), trace.find("stages")->asArray().end(),
                     [](const auto& row) { return row.find("listen")->asBool(); });
    REQUIRE(stage != trace.find("stages")->asArray().end());
    auto tap = q;
    tap["tap"] = *stage->find("id");
    CHECK(hear(tap)["solo"] == solo);
    q["word"] = "";
    const auto plain = hear(q);
    CHECK_FALSE(plain.find("solo")->find("word"));
    CHECK_FALSE(plain.find("solo")->find("turn"));
    CHECK(*plain.find("path") != *heard.find("path"));
    q.asObject().erase("word");
    const auto original = hear(q);
    CHECK(original.find("solo")->find("word")->asString() == "cry");
    CHECK(*original.find("path") != *heard.find("path"));
    for (const char* command : {"music.preview", "music.trace"}) {
        for (const auto& args :
             {Value::object({{"item", item}, {"event", 3}, {"word", "gone"}}),
              Value::object({{"source", "note(0,60,1)"}, {"event", 1}, {"word", "mm"}}),
              Value::object(
                  {{"source", "play(sine(pitch),0,60,1)"}, {"event", 1}, {"word", "mm"}})}) {
            const auto error = requireError(k.call(command, args));
            CHECK(error.code == "music.word");
            CHECK(error.path == "/args/word");
            CHECK_FALSE(error.hint.empty());
        }
        q["event"] = 5;
        q["word"] = "mm";
        CHECK(requireError(k.call(command, q)).code == "music.event");
        q["event"] = 3;
        q["velocity"] = .3;
        CHECK(requireError(k.call(command, q)).code == "music.key");
        q.asObject().erase("velocity");
    }
    CHECK(k.app->head().version == version);
    CHECK(k.run("music.get", Value::object({{"item", item}})) == saved);
}

TEST_CASE("music words: a live track keeps the vocabulary and the notes keep their turns") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto make = Value::object({{"source", kSpeaking}, {"target", "track"}, {"copy_notes", true}});
    auto made = k.run("music.instrument", make);
    const auto& notes = k.app->head().midi.begin()->value->sequence.notes;
    REQUIRE(notes.size() == 4);
    CHECK(notes[0].turns.empty());
    REQUIRE(notes[1].turns.size() == 1);
    CHECK(notes[1].turns.front().amount == .25);
    for (int i = 2; i <= 3; ++i) {
        REQUIRE(notes[i].turns.size() == 1);
        CHECK(notes[i].turns.front().amount == .9);
    }
    const auto a = Value::object({{"fx", made["fx"]}});
    auto check = k.run("music.check", a);
    CHECK(check["instrument_words"]["Pane"]["cry"]["Lip"]["amount"] == .9);
    auto change = kSpeaking;
    change.replace(change.find("Lip=.25"), 7, "Lip=.35");
    make["source"] = change;
    auto second = k.run("music.instrument", make);
    CHECK(second["plugin"] != made["plugin"]);
    auto changed = k.run("music.check", Value::object({{"fx", second["fx"]}}));
    CHECK(changed["instrument_words"]["Pane"]["mm"]["Lip"]["amount"] == .35);
    CHECK(k.run("music.check", a)["instrument_words"] == check["instrument_words"]);
}
}  // namespace

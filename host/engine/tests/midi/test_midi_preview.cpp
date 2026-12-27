// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// midi.preview plays a selection of notes through their own track, after its
// fader, with every layer, effect, route and automated control. A word is
// tried in private: what the preview plays must be exactly what midi.edit's
// word op would make, heard again through midi.preview, and the song itself
// must not change.
#include <supple/json/write.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <tuple>
#include <vector>

#include "app_rig.h"
#include "music/music_fixture.h"
#include "music/music_jobs.h"
#include "supple/audio/audio_file.h"

namespace {
using namespace app_test;
using json::Value;
namespace fs = std::filesystem;
using Channels = std::vector<std::vector<float>>;
using Turns = std::vector<std::string>;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

// Lip and Air are in the vocabulary; mm leaves Air out. Hand is in no word.
// The first note was played with hand turns on Air and Hand.
std::string voice(const std::string& name, const std::string& words) {
    return "local lip,air,hand=knob('Lip',.2,0,1),knob('Air',0,0,1),knob('Hand',.3,0,1)\n"
           "local v=instrument('" +
           name +
           "',(sine(pitch)*lip+triangle(pitch*2)*air*.1+sine(pitch*3)*hand*.1)"
           "*adsr(0,0,1,.04),{gain=.25,words={" +
           words +
           "}})\n"
           "play(v,0,'C4',.5,{turn={Air=.3,Hand=.4}})\nplay(v,1,'E4',.5)\n";
}
const std::string kPane = voice("Pane", "mm={Lip=.25},cry={Lip=.6,Air=.5}");
const std::string kGlass = voice("Glass", "mm={Lip=-.1},cry={Air=.3}");

double peakOf(const Channels& sound) {
    double out = 0;
    for (const auto& channel : sound)
        for (const float x : channel) out = std::max(out, std::abs(static_cast<double>(x)));
    return out;
}
double furthest(const Channels& a, const Channels& b, std::size_t frames) {
    REQUIRE(a.size() == b.size());
    double error = 0;
    for (std::size_t c = 0; c < a.size(); ++c) {
        REQUIRE(a[c].size() >= frames);
        REQUIRE(b[c].size() >= frames);
        for (std::size_t i = 0; i < frames; ++i)
            error = std::max(error, std::abs(double(a[c][i]) - double(b[c][i])));
    }
    return error;
}

struct PreviewRig : AppRig {
    Value made, item;
    explicit PreviewRig(const std::string& source = kPane, const std::string& name = "Pane")
        : AppRig(true) {
        if (!fs::exists(kPlayer)) return;
        made = make(source, name);
        item = made["item"];
    }
    Value make(const std::string& source, const std::string& name) {
        return run("music.instrument", Value::object({{"source", source},
                                                      {"target", "track"},
                                                      {"length", 2},
                                                      {"instrument", name},
                                                      {"copy_notes", true}}));
    }
    static Value select(const Value& owner, json::Array notes, const std::string& word = {},
                        Value extra = Value::object()) {
        auto args = Value::object({{"item", owner},
                                   {"notes", std::move(notes)},
                                   {"preview", false},
                                   {"tail_seconds", .5}});
        if (!word.empty()) args["word"] = word;
        for (const auto& [key, value] : extra.asObject()) args[key] = value;
        return args;
    }
    Value notes(const Value& owner) {
        return run("midi.notes", Value::object({{"item", owner}}))["notes"];
    }
    // Hears a selection and checks the answer describes its own file, and that
    // the song, its notes and its history are as they were.
    Channels hear(Value args) {
        const auto owner = args["item"];
        const auto version = app->head().version;
        const auto before = notes(owner);
        auto heard = run("midi.preview", std::move(args));
        CHECK(app->head().version == version);
        CHECK(notes(owner) == before);
        const auto data = requireValue(audio::readAudio(heard["path"].asString()));
        const auto frames = static_cast<std::size_t>(heard["frames"].asInt());
        CHECK(data.frames() == frames);
        CHECK(heard["seconds"].asDouble() ==
              doctest::Approx(double(frames) / data.sampleRate).epsilon(1e-6));
        CHECK(heard["peak"].asDouble() == doctest::Approx(peakOf(data.channels)).epsilon(1e-5));
        return data.channels;
    }
    // The word applied for real, then the same notes heard plainly; undone.
    Channels spoken(const Value& owner, json::Array selected, const std::string& word,
                    Value extra = Value::object()) {
        auto op = Value::object({{"op", "word"}, {"word", word}, {"notes", selected}});
        for (const auto& [key, value] : extra.asObject()) op[key] = value;
        run("midi.edit", Value::object({{"item", owner}, {"ops", json::Array{op}}}));
        auto sound = hear(select(owner, selected));
        run("history.undo");
        return sound;
    }
    std::string knobKey(const std::string& name, const std::string& fx = {}) {
        auto args = Value::object({{"item", item}});
        if (!fx.empty()) args["fx"] = fx;
        const auto vocabulary = run("midi.words", args);
        for (const auto& k : vocabulary.find("knobs")->asArray())
            if (k.find("name")->asString() == name) return k.find("key")->asString();
        FAIL("no knob " << name);
        return {};
    }
    Turns turns(const Value& owner) {
        Turns out;
        const auto sequence = notes(owner);
        for (const auto& note : sequence.asArray()) {
            std::vector<std::string> parts;
            if (const auto* list = note.find("turns"))
                for (const auto& t : list->asArray())
                    parts.push_back(t.find("knob")->find("name")->asString() + " " +
                                    json::formatDouble(t.find("amount")->asDouble()));
            std::sort(parts.begin(), parts.end());
            std::string text;
            for (const auto& p : parts) text += (text.empty() ? "" : ", ") + p;
            out.push_back(std::move(text));
        }
        return out;
    }
    void refuses(const Value& args, const std::string& code) {
        const auto version = app->head().version;
        const auto before = notes(*args.find("item"));
        const auto failure = refusal("midi.preview", args);
        CAPTURE(failure.message);
        CHECK(failure.code == code);
        CHECK_FALSE(failure.hint.empty());
        CHECK(app->head().version == version);
        CHECK(notes(*args.find("item")) == before);
    }
};

TEST_CASE_FIXTURE(PreviewRig, "midi preview: a tried word sounds exactly like the word applied") {
    if (!fs::exists(kPlayer)) return;
    REQUIRE(turns(item) == Turns{"Air 0.3, Hand 0.4", ""});
    const auto plain = hear(select(item, {0}));
    CHECK(peakOf(plain) > .01);
    // Previews are deterministic.
    CHECK(hear(select(item, {0})) == plain);

    // A real velocity route on Air and a real ramp on Lip both reach the preview.
    run("fx.patch.merge",
        Value::object(
            {{"fx", made["fx"]},
             {"patch",
              Value::object({{"routes", Value::object({{"velocity>" + knobKey("Air"),
                                                        Value::object({{"amount", .4}})}})}})}}));
    const auto routed = hear(select(item, {0}));
    CHECK(routed != plain);
    run("env.add",
        Value::object({{"fx", made["fx"]},
                       {"param", knobKey("Lip")},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .1}}),
                                              Value::object({{"beat", 1}, {"value", .9}})}}}));
    const auto automated = hear(select(item, {0}));
    CHECK(automated != routed);

    const auto replaced = hear(select(item, {0}, "mm"));
    const auto kept = hear(select(item, {0}, "mm", Value::object({{"keep_others", true}})));
    CHECK(replaced == hear(select(item, {0}, "mm", Value::object({{"keep_others", false}}))));
    CHECK(replaced != automated);
    // Air is in the vocabulary but not in mm: only keep_others leaves its turn.
    CHECK(kept != replaced);
    CHECK(kept != automated);
    CHECK(hear(select(item, {0}, "cry")) != replaced);
    CHECK(turns(item) == Turns{"Air 0.3, Hand 0.4", ""});

    // Hand is outside the vocabulary, so it stays whichever way.
    run("midi.edit",
        Value::object(
            {{"item", item},
             {"ops", json::Array{Value::object(
                         {{"op", "word"}, {"word", "mm"}, {"notes", json::Array{0}}})}}}));
    CHECK(turns(item) == Turns{"Hand 0.4, Lip 0.25", ""});
    run("history.undo");
    CHECK(spoken(item, {0}, "mm") == replaced);
    CHECK(spoken(item, {0}, "mm", Value::object({{"keep_others", true}})) == kept);
    CHECK(turns(item) == Turns{"Air 0.3, Hand 0.4", ""});
    // After all of that the song still plays the automated hand turns.
    CHECK(hear(select(item, {0})) == automated);
}

TEST_CASE("midi preview: one note from beat zero is the track's own offline audio") {
    if (!fs::exists(kPlayer)) return;
    PreviewRig f(
        "local tone=knob('Tone',.5,0,1)\n"
        "local v=instrument('Bell',sine(pitch)*tone*adsr(.002,0,1,.02),{gain=.3,"
        "words={ah={Tone=.3}}})\n"
        "play(v,0,'A4',.5,{turn={Tone=.2}})\n",
        "Bell");
    // After the fader: a quieter track gives a quieter preview.
    const auto loud = f.hear(PreviewRig::select(f.item, {0}));
    f.run("track.set", Value::object({{"track", f.made["track"]}, {"volume_db", -6}}));
    auto args = PreviewRig::select(f.item, {0});
    args["tail_seconds"] = 0;
    auto heard = f.run("midi.preview", args);
    const auto quiet = f.hear(args);
    CHECK(peakOf(quiet) / peakOf(loud) == doctest::Approx(std::pow(10., -6. / 20)).epsilon(.01));

    const auto frames = static_cast<std::size_t>(heard["frames"].asInt());
    REQUIRE(frames >= 12000);  // the half-beat note at 120 BPM and 48 kHz
    const auto song = requireValue(
        f.app->renderSession(f.app->head(), {.endSeconds = heard["seconds"].asDouble()}));
    CHECK(furthest(quiet, song.audio.channels, frames) < 1e-6);

    // The word, tried and then applied, against the track's offline audio.
    const auto tried =
        f.hear(PreviewRig::select(f.item, {0}, "ah", Value::object({{"tail_seconds", 0}})));
    CHECK(tried != quiet);
    f.run("midi.edit",
          Value::object(
              {{"item", f.item},
               {"ops", json::Array{Value::object(
                           {{"op", "word"}, {"word", "ah"}, {"notes", json::Array{0}}})}}}));
    const auto edited = requireValue(
        f.app->renderSession(f.app->head(), {.endSeconds = heard["seconds"].asDouble()}));
    CHECK(furthest(tried, edited.audio.channels, frames) < 1e-6);
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: other notes are silent and each layer has its words") {
    if (!fs::exists(kPlayer)) return;
    auto glass = make(kGlass, "Glass");
    const auto layer = run(
        "fx.add",
        Value::object({{"track", made["track"]}, {"index", 1}, {"plugin", glass["plugin"]}}))["fx"];
    const auto glassFx = layer.asString();
    // The second note never sounds in a preview of the first.
    const auto first = hear(select(item, {0}, {}, Value::object({{"tail_seconds", 2}})));
    const auto both = hear(select(item, {0, 1}, {}, Value::object({{"tail_seconds", 2}})));
    CHECK(first != both);
    CHECK(peakOf(first) > .01);

    const auto pane = hear(select(item, {0}, "mm"));
    const auto glassy = hear(select(item, {0}, "mm", Value::object({{"fx", glassFx}})));
    CHECK(pane == hear(select(item, {0}, "mm", Value::object({{"fx", made["fx"]}}))));
    CHECK(pane != glassy);
    CHECK(spoken(item, {0}, "mm") == pane);
    CHECK(spoken(item, {0}, "mm", Value::object({{"fx", glassFx}})) == glassy);
    // Glass's cry clears Lip, the other knob of its own vocabulary.
    CHECK(spoken(item, {0, 1}, "cry", Value::object({{"fx", glassFx}})) ==
          hear(select(item, {0, 1}, "cry", Value::object({{"fx", glassFx}}))));
    CHECK(turns(item) == Turns{"Air 0.3, Hand 0.4", ""});
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: finger pressure changes one note in a held chord") {
    if (!fs::exists(kPlayer)) return;
    const auto lead =
        run("music.write",
            Value::object({{"track", made["track"]}, {"position", 4}, {"length", 4}, {"source", R"(
note(0,62,3,90)
note(0,66,3,90)
midi_control({kind="poly",beat=1,number=66,value=127})
midi_control({kind="poly",beat=2,number=66,value=0})
)"}}))["item"];
    run("scene.add", Value::object({{"name", "Held"}}));
    const auto clip = run("clip.add", Value::object({{"track", made["track"]},
                                                     {"scene", "sc_1"},
                                                     {"item", lead},
                                                     {"pooled", true}}))["clip"];
    for (auto owner : {lead, clip}) {
        const auto lower = hear(select(owner, {0}));
        const auto upper = hear(select(owner, {1}));
        CHECK(peakOf(lower) > .02);
        CHECK(peakOf(upper) > .02);
        run("fx.patch.merge",
            Value::object(
                {{"fx", made["fx"]},
                 {"patch",
                  Value::object(
                      {{"routes",
                        Value::object({{"pressure>lip", Value::object({{"amount", .7}})}})}})}}));
        CHECK(lower == hear(select(owner, {0})));
        const auto raised = hear(select(owner, {1}));
        REQUIRE(raised.front().size() == upper.front().size());
        REQUIRE(raised.front().size() >= 72000);
        double delta[3] = {};
        for (std::size_t i = 0; i < 72000; ++i)
            delta[i / 24000] = std::max(
                delta[i / 24000], std::abs(double(raised.front()[i]) - double(upper.front()[i])));
        CHECK(delta[0] < 1e-6);
        CHECK(delta[1] > .05);
        CHECK(delta[2] < 1e-6);
        run("history.undo");
    }
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: a pooled launcher clip tries its item's words") {
    if (!fs::exists(kPlayer)) return;
    run("scene.add", Value::object({{"name", "Verse"}}));
    const auto clip = run("clip.add", Value::object({{"track", made["track"]},
                                                     {"scene", "sc_1"},
                                                     {"item", item},
                                                     {"pooled", true}}))["clip"];
    const auto plain = hear(select(clip, {0}));
    CHECK(peakOf(plain) > .01);
    const auto tried = hear(select(clip, {0}, "cry"));
    CHECK(tried != plain);
    CHECK(hear(select(clip, {0}, "cry")) == tried);
    // Applied through the item, heard through the clip: the pool is shared.
    run("midi.edit",
        Value::object(
            {{"item", item},
             {"ops", json::Array{Value::object(
                         {{"op", "word"}, {"word", "cry"}, {"notes", json::Array{0}}})}}}));
    CHECK(hear(select(clip, {0})) == tried);
    run("history.undo");
    CHECK(spoken(clip, {0}, "cry") == tried);
    CHECK(turns(clip) == Turns{"Air 0.3, Hand 0.4", ""});
}

TEST_CASE("midi preview: refuses a word that merges unisons or meets a stale knob") {
    if (!fs::exists(kPlayer)) return;
    SUBCASE("unisons") {
        PreviewRig f(
            "local lip,air=knob('Lip',.2,0,1),knob('Air',0,0,1)\n"
            "local v=instrument('Pane',(sine(pitch)*lip+triangle(pitch*2)*air*.1)"
            "*adsr(0,0,1,.04),{gain=.25,words={mm={Lip=.25},cry={Lip=.6,Air=.5}}})\n"
            "play(v,0,'C4',1,{turn={Air=.2}})\nplay(v,0,'C4',1)\n",
            "Pane");
        REQUIRE(f.notes(f.item).size() == 2);
        // A word must not merge the edited note with its unheard twin.
        auto quiet = f.notes(f.item).at(1).find("turns") ? 0 : 1;
        f.run(
            "midi.edit",
            Value::object(
                {{"item", f.item},
                 {"ops", json::Array{Value::object(
                             {{"op", "word"}, {"word", "cry"}, {"notes", json::Array{quiet}}})}}}));
        f.refuses(PreviewRig::select(f.item, {0}, "cry"), "midi.word_merge");
        f.run("history.undo");
        // The same edit is refused by midi.edit too.
        f.refuses(PreviewRig::select(f.item, {0, 1}, "cry"), "midi.word_merge");
        CHECK(f.refusal("midi.edit",
                        Value::object(
                            {{"item", f.item},
                             {"ops", json::Array{Value::object({{"op", "word"},
                                                                {"word", "cry"},
                                                                {"notes", json::Array{0, 1}}})}}}))
                  .code == "midi.word_merge");
        // Without a word the unisons are heard as they are.
        CHECK(peakOf(f.hear(PreviewRig::select(f.item, {0, 1}))) > .01);
    }
    SUBCASE("a stale descriptor") {
        PreviewRig f;
        const auto lip = f.knobKey("Lip");
        f.run("midi.edit",
              Value::object(
                  {{"item", f.item},
                   {"ops",
                    json::Array{Value::object(
                        {{"op", "set_turns"},
                         {"notes", json::Array{1}},
                         {"settings",
                          json::Array{Value::object(
                              {{"knob",
                                Value::object(
                                    {{"key", lip}, {"name", "Old Lip"}, {"min", 0}, {"max", 1}})},
                               {"amount", .1}})}}})}}}));
        REQUIRE(f.turns(f.item) == Turns{"Air 0.3, Hand 0.4", "Old Lip 0.1"});
        f.refuses(PreviewRig::select(f.item, {1}, "mm"), "midi.turn");
        f.refuses(PreviewRig::select(f.item, {1}, "mm", Value::object({{"keep_others", true}})),
                  "midi.turn");
        // The note can still be heard as it is, and the other note can try the word.
        CHECK(peakOf(f.hear(PreviewRig::select(f.item, {1}))) > .01);
        CHECK(f.hear(PreviewRig::select(f.item, {0}, "mm")) !=
              f.hear(PreviewRig::select(f.item, {0})));
    }
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: choose a visible pass and isolate it from the rest of the track") {
    if (!fs::exists(kPlayer)) return;
    auto a = select(item, {0, 1}, "cry");
    a["tail_seconds"] = 0;
    auto solo = hear(a);
    run("item.duplicate", Value::object({{"item", item}, {"to", 0}}));
    CHECK(hear(a) == solo);
    run("track.set", Value::object({{"track", made["track"]}, {"mute", true}}));
    run("item.set", Value::object({{"item", item}, {"mute", true}}));
    CHECK(hear(a) == solo);
    run("item.set",
        Value::object({{"item", item}, {"position", 5}, {"length", 6}, {"loop", true}}));
    // The item starts after the first note ends. Only note 1 is heard
    // in the first pass. The next entire pass fits at twice the speed.
    run("take.set",
        Value::object({{"take", made["take"]}, {"start_offset", .75}, {"playrate", 2}}));
    auto each = run("midi.preview", a);
    CHECK(each["pass"] == 1);
    CHECK(each["start_beat"].asDouble() == doctest::Approx(5.625));
    CHECK(each["frames"] == 18000);
    a["pass"] = 0;
    refuses(a, "midi.preview");
    a["notes"] = json::Array{1};
    auto right = run("midi.preview", a);
    CHECK(right["start_beat"].asDouble() == doctest::Approx(5.125));
    CHECK(right["frames"] == 6000);
    CHECK(right["peak"].asDouble() > .015);
    a["pass"] = 2;
    a["tail_seconds"] = 4;
    auto later = run("midi.preview", a);
    CHECK(later["pass"] == 2);
    CHECK(later["start_beat"].asDouble() == doctest::Approx(7.125));
    CHECK(later["frames"] == 24000);  // stop before the next attack
    a["pass"] = 9;
    refuses(a, "midi.preview");
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: the lead-in carries bends and follows the master rate") {
    if (!fs::exists(kPlayer)) return;
    auto channel = made["track"];
    // Try a note from a second item a few bars in. Leave the first item
    // unmuted, so the preview would leak it if isolation failed.
    auto write = [&](const std::string& controllers) {
        return run("music.write",
                   Value::object({{"track", channel},
                                  {"position", 8},
                                  {"length", 2},
                                  {"source", "note(1,69,.5,110)\n" + controllers}}))["item"];
    };
    auto direct = write("");
    auto bent = write(R"lua(midi_control({{kind="bend", beat=.3, value=8191}}))lua");
    auto a = select(direct, {0});
    a["tail_seconds"] = 0;
    const auto plain = hear(a);
    a["item"] = bent;
    const auto sharp = hear(a);
    const auto cycles = [](const Channels& c) {
        const auto& l = c.front();
        int count = 0;
        for (std::size_t i = 1; i < l.size(); ++i)
            if (l[i - 1] <= 0 && l[i] > 0) ++count;
        return count;
    };
    CHECK(plain.front().size() == 12000);
    CHECK(sharp.front().size() == 12000);
    CHECK(std::abs(cycles(plain) - 110) <= 1);
    CHECK(std::abs(cycles(sharp) - 123) <= 1);
    run("transport.playrate.set", R"({"rate":2,"preserve_pitch":false})");
    auto fast = run("midi.preview", a);
    CHECK(fast["start_beat"] == 9.);
    CHECK(std::abs(fast["frames"].asInt() - 6000) <= 1);
    auto fastSound = hear(a);
    REQUIRE(fastSound.front().size() > 200);
    CHECK(*std::max_element(fastSound.front().begin(), fastSound.front().begin() + 200) > .01f);
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: reject bad requests without touching a note") {
    if (!fs::exists(kPlayer)) return;
    refuses(select(item, {2}), "midi.note_index");
    refuses(select(item, {0}, "missing"), "midi.word");
    refuses(select(item, {0}, "", Value::object({{"fx", made["fx"]}})), "midi.word");
    refuses(select(item, {0}, "", Value::object({{"keep_others", true}})), "midi.word");
    refuses(select(item, {0}, "", Value::object({{"play", true}})), "engine.stopped");
    refuses(select(item, {0}, "", Value::object({{"job", true}, {"include_audio", true}})),
            "midi.preview");
    run("item.set", Value::object({{"item", item}, {"length", .65}}));
    refuses(select(item, {1}), "midi.preview");
    auto repeated = run("midi.preview", select(item, {0, 0}, "mm"));
    CHECK(repeated["notes"] == 1);
    CHECK(repeated["changed"] == 1);
    run("track.freeze", Value::object({{"track", made["track"]}}));
    refuses(select(item, {0}), "track.frozen");
}

TEST_CASE("midi preview: a gain envelope leaves no ghost gain when it is turned off") {
    bool remove = false;
    SUBCASE("disable") {}
    SUBCASE("remove") { remove = true; }
    for (const bool plain : {false, true}) {
        CAPTURE(plain);
        engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
        music_fixture::Rig r;
        r.run("fx.add", R"({"track":"tr_1","plugin":"Test Sine"})");
        r.run("music.write", R"lua({"track":"tr_1","source":"note(0,69,1)","length":2})lua");
        if (plain)
            r.run("fx.add", R"({"track":"tr_1","plugin":"Test Raw Gain","index":1})");
        else
            r.run(
                "fx.add",
                R"({"track":"tr_1","plugin":"Test Gain","index":1,"patch":{"params":{"gain":-3}}})");
        auto sound = [&] {
            auto reply =
                r.run("midi.preview",
                      R"({"item":"it_1","notes":[0],"preview":false,"include_audio":false})");
            return requireValue(audio::readAudio(reply["path"].asString())).channels;
        };
        auto before = sound();
        REQUIRE(peakOf(before) > .01);
        if (plain)
            r.run("env.add", R"({"fx":"fx_2","param":"0","points":[{"beat":0,"value":0.5}]})");
        else
            r.run("env.add", R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-24}]})");
        REQUIRE(r.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false}));
        r.run("transport.play");
        backend.run(10);
        r.run("transport.stop");
        backend.run(1);
        CHECK(peakOf(sound()) < peakOf(before) * .3);
        if (remove)
            r.run("env.remove", R"({"env":"en_1"})");
        else
            r.run("env.set", R"({"env":"en_1","active":false})");
        auto now = sound();
        CHECK(peakOf(now) == doctest::Approx(peakOf(before)));
        CHECK(furthest(now, before, before.front().size()) == 0);
        r.app->stopEngine();
    }
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: the player's mutes stay in the song, not the audition") {
    if (!fs::exists(kPlayer)) return;
    auto args = select(item, {0}, "mm");
    run("group.add", Value::object({{"name", "Voices"}, {"members", json::Array{made["track"]}}}));
    run("group.add", R"({"name":"Band"})");
    run("vca.add", R"({"group":"gr_1","volume_db":-5})");
    run("vca.add", R"({"group":"gr_2","volume_db":-2,"followers":["gr_1"]})");
    auto before = hear(args);
    REQUIRE(peakOf(before) > .01);
    SUBCASE("the group's mute") { run("vca.set", R"({"group":"gr_1","mute":true})"); }
    SUBCASE("its parent's mute") { run("vca.set", R"({"group":"gr_2","mute":true})"); }
    SUBCASE("the take's mute lane") {
        run("fx.add", Value::object({{"take", made["take"]}, {"plugin", "Test Sine"}}));
        args = select(item, {0});
        auto heard = hear(args);
        auto lane = j(R"({"param":"mute","points":[{"beat":0,"value":1}]})");
        lane["take"] = made["take"];
        run("env.add", lane);
        REQUIRE(peakOf(heard) > .01);
        CHECK(furthest(hear(args), heard, heard.front().size()) == 0);
        return;
    }
    SUBCASE("the channel's mute lane") {
        auto lane = j(R"({"param":"mute","points":[{"beat":0,"value":1}]})");
        lane["track"] = made["track"];
        run("env.add", lane);
    }
    SUBCASE("the group's mute lane") {
        run("env.add", R"({"group":"gr_1","param":"mute","points":[{"beat":0,"value":1}]})");
    }
    CHECK(furthest(hear(args), before, before.front().size()) == 0);
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: an effect sounds as its editor left it, bypass or not") {
    if (!fs::exists(kPlayer)) return;
    const auto fx = run("fx.add", Value::object({{"track", made["track"]},
                                                 {"plugin", "com.suppleaudio.test.gain"}}))["fx"];
    SUBCASE("switched on") {}
    SUBCASE("switched to bypass, but its envelope plays it") {
        run("fx.set", Value::object({{"fx", fx}, {"bypass", true}}));
        run("env.add", Value::object({{"fx", fx},
                                      {"param", "host.bypass"},
                                      {"points", j(R"([{"beat":0,"value":false}])")}}));
    }
    const auto args = select(item, {0});
    const auto before = hear(args);
    REQUIRE(peakOf(before) > .01);
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    auto* running = app->instanceOf(*model::Id::parse(fx.asString()));
    REQUIRE(running);
    REQUIRE(running->setParam(0, 48. / 72));  // -12 dB, of -60 to 12
    backend.run(4);
    CHECK(peakOf(hear(args)) == doctest::Approx(peakOf(before) * std::pow(10, -12. / 20)));
    app->stopEngine();
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: an incoming MIDI send cannot add a second singer") {
    if (!fs::exists(kPlayer)) return;
    const auto args = select(item, {0});
    const auto before = hear(args);
    const auto other = run("track.add", R"({"name":"Countermelody"})")["track"];
    run("music.write",
        Value::object({{"track", other}, {"source", "note(0,81,1)"}, {"length", 2}}));
    run("route.add",
        Value::object({{"from", other}, {"to", made["track"]}, {"midi", Value::object()}}));
    CHECK(furthest(hear(args), before, before.front().size()) == 0);
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: a note from the preceding cycle is heard at the item edge") {
    if (!fs::exists(kPlayer)) return;
    const auto id = *model::Id::parse(made["take"].asString());
    const auto midi = *app->head().takes.find(id)->source;
    auto change = requireValue(app->beginTransaction(kTest, "Ring over a loop"));
    app->txn().modify<model::MidiSource>(midi, [](auto& src) {
        auto& seq = src.sequence;
        seq.notes.resize(1);
        seq.notes[0].start = 3 * seq.ppq;
        seq.notes[0].length = 2 * seq.ppq;
        seq.length = 4 * seq.ppq;
    });
    REQUIRE(app->commitTransaction(change));
    run("item.set", Value::object({{"item", item}, {"loop", true}, {"length", 2}}));
    auto args = select(item, {0}, "mm");
    args["tail_seconds"] = 0;
    auto answer = run("midi.preview", args);
    CHECK(answer["pass"] == -1);
    CHECK(answer["start_beat"].asDouble() == 0);
    CHECK(answer["frames"] == 24000);
    CHECK(answer["peak"].asDouble() > .01);
    args["pass"] = -1;
    CHECK(hear(args) == hear(select(item, {0}, "mm", j(R"({"tail_seconds":0})"))));
    args["pass"] = 0;
    refuses(args, "midi.preview");

    // When the item includes its own strike, favour it over a 25 ms
    // tail. Explicitly requesting the preceding cycle still hears the tail.
    change = requireValue(app->beginTransaction(kTest, "Shorten the overhang"));
    app->txn().modify<model::MidiSource>(midi, [](auto& src) {
        auto& seq = src.sequence;
        seq.notes[0].length = seq.ppq + seq.ppq / 20;
    });
    REQUIRE(app->commitTransaction(change));
    run("item.set", Value::object({{"item", item}, {"length", 8}}));
    auto automatic = select(item, {0}, "mm");
    automatic["tail_seconds"] = 0;
    auto complete = run("midi.preview", automatic);
    CHECK(complete["pass"] == 0);
    CHECK(complete["start_beat"].asDouble() == 3);
    CHECK(complete["frames"] == 25200);
    CHECK((hear(automatic) == hear(args)));
    args["pass"] = -1;
    auto edge = run("midi.preview", args);
    CHECK(edge["pass"] == -1);
    CHECK(edge["start_beat"].asDouble() == 0);
    CHECK(edge["frames"] == 1200);
}

TEST_CASE("midi preview: only the current audition can start after rendering") {
    for (const std::string change : {"unchanged", "stop", "another preview", "cancel", "edit",
                                     "switch", "project", "override"}) {
        CAPTURE(change);
        engine::DummyBackend backend(
            {.mode = engine::DummyBackend::Mode::Manual, .captureFrames = 4096});
        music_fixture::PendingJobs queued;
        music_fixture::Rig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        r.run("fx.add", R"({"track":"tr_1","plugin":"Test Sine"})");
        r.run("music.write", R"lua({"track":"tr_1","source":"note(0,69,1)","length":2})lua");
        REQUIRE(r.app->startEngine(backend, {.sampleRate = 44100, .blockSize = 256},
                                   {.anticipative = false}));
        const auto version = r.app->head().version;
        auto job =
            r.run("midi.preview", R"({"item":"it_1","notes":[0],"play":true,"job":true})")["job"]
                .asString();
        hold.finish();
        CHECK_FALSE(r.app->audition().status().playing);
        if (change == "stop") r.run("audition.stop");
        if (change == "another preview")
            r.run("music.preview", R"lua({"source":"emit(sine(400),0,0.5)","play":true})lua");
        if (change == "cancel") REQUIRE(r.bus->jobs().cancel(job));
        if (change == "edit") r.run("track.set", R"({"track":"tr_1","mute":true})");
        if (change == "override")
            r.run("plugin.override", R"({"plugin":"Test Sine","mode":"disable"})");
        if (change == "switch") r.run("branch.create", R"({"name":"agent/test/audition"})");
        if (change == "project") r.run("project.new");
        r.bus->flushJobEvents();
        auto state = requireValue(r.bus->jobs().status(job));
        INFO(json::writeCompact(state));
        const auto status = r.app->audition().status();
        if (change == "unchanged") {
            REQUIRE(state["status"] == "done");
            CHECK(state["result"]["audition"] == status.path);
            CHECK(status.path.starts_with("midi:"));
            CHECK_FALSE(state["result"].find("path"));
            CHECK(r.app->head().version == version);
            backend.run(6);
            r.app->tick();
            CHECK(r.app->audition().status().position > 0);
            CHECK(peakOf(backend.capture().channels) > .01);
        } else if (change == "cancel" || change == "project") {
            CHECK(state["status"] == "cancelled");
            CHECK_FALSE(status.playing);
        } else {
            CHECK(state["status"] == "failed");
            const bool superseded = change == "stop" || change == "another preview";
            CHECK(state["error"]["code"] == (superseded ? "midi.superseded" : "midi.stale"));
            if (change == "another preview")
                CHECK(status.path.starts_with("music:"));
            else
                CHECK_FALSE(status.playing);
        }
        CHECK_FALSE(fs::exists(r.app->rendersDir() / "auditions"));
        r.app->stopEngine();
    }
}

}  // namespace

namespace {
void checkExcerpt(const Channels& whole, const Channels& part, std::size_t begin, std::size_t end) {
    REQUIRE(part.size() == whole.size());
    for (std::size_t ch = 0; ch < whole.size(); ++ch) {
        REQUIRE(begin < end);
        REQUIRE(end <= whole[ch].size());
        REQUIRE(part[ch].size() == end - begin);
        CHECK(std::equal(part[ch].begin(), part[ch].end(),
                         whole[ch].begin() + static_cast<std::ptrdiff_t>(begin)));
    }
}
}  // namespace

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: hear the middle of a pressed note without another attack") {
    if (!fs::exists(kPlayer)) return;
    // The only change of pressure happens before the window. A restart
    // here would have the instrument at rest and put the hammer back.
    auto song =
        run("music.write",
            Value::object({{"track", made["track"]}, {"position", 5}, {"length", 4}, {"source", R"(
note(.5,62,3,79)
midi_control({kind="poly",beat=.81,number=62,value=99})
midi_control({kind="poly",beat=2.63,number=62,value=0})
)"}}))["item"];
    auto a = select(song, {0}, "mm");
    const auto quiet = hear(a);
    run("fx.patch.merge", R"({"fx":"fx_1","patch":{"routes":{"pressure>lip":{"amount":0.7}}}})");
    const auto whole = hear(a);
    a["from"] = 1.083;
    a["to"] = 1.873;
    auto clip = hear(a);
    checkExcerpt(whole, clip, 13992, 32952);
    CHECK(peakOf(clip) > 1.3 * peakOf(quiet));
    auto heard = run("midi.preview", a);
    CHECK(heard["start_beat"].asDouble() == doctest::Approx(6.083));
    CHECK(heard["pass"] == 0);
    CHECK(heard["word"] == "mm");
    CHECK(heard["changed"] == 1);
    a.asObject().erase("to");
    checkExcerpt(whole, hear(a), 13992, whole.front().size());
    a.asObject().erase("from");
    a["to"] = 1.873;
    checkExcerpt(whole, hear(a), 0, 32952);
    a["from"] = -20;
    a["to"] = 400;
    CHECK(whole == hear(a));
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: window follows a pressure point through an offset and pass") {
    if (!fs::exists(kPlayer)) return;
    run("item.set",
        Value::object({{"item", item}, {"position", 5}, {"length", 6}, {"loop", true}}));
    // E starts at -1.875 in midi.notes, .125 in the roll and 7.125 in
    // the song on pass 2. Its word and timing should survive the cut.
    // So they should in an item that begins three passes earlier, before
    // its source.
    for (const double before : {0.0, 3.0}) {
        CAPTURE(before);
        run("take.set",
            Value::object(
                {{"take", made["take"]}, {"start_offset", 4.75 - 2 * before}, {"playrate", 2}}));
        auto roll = notes(item);
        REQUIRE(roll.at(1).find("start")->asDouble() == doctest::Approx(-1.875 + before));
        auto a = select(item, {1}, "cry");
        a["pass"] = 2;
        const auto full = hear(a);
        a["from"] = -1.8 + before;
        a["to"] = -1.65 + before;
        auto r = run("midi.preview", a);
        CHECK(r["start_beat"].asDouble() == doctest::Approx(7.2));
        CHECK(r["pass"] == 2);
        checkExcerpt(full, hear(a), 1800, 5400);
    }
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: a clip window uses the roll's beats before launch") {
    if (!fs::exists(kPlayer)) return;
    run("scene.add", Value::object({{"name", "Held"}}));
    const auto clip = run("clip.add", Value::object({{"track", made["track"]},
                                                     {"scene", "sc_1"},
                                                     {"item", item},
                                                     {"pooled", true}}))["clip"];
    run("clip.set", R"({"clip":"cl_1","loop":{"on":true,"start":0.75,"length":1}})");
    auto a = select(clip, {1}, "mm");
    auto full = hear(a);
    a["from"] = 1.125;
    a["to"] = 1.375;
    auto r = run("midi.preview", a);
    CHECK(r["start_beat"].asDouble() == doctest::Approx(.375));
    CHECK_FALSE(r.find("pass"));
    checkExcerpt(full, hear(a), 3000, 9000);
    // A window that begins inside the note strikes it there.
    run("clip.set", R"({"clip":"cl_1","loop":{"on":true,"start":1.25,"length":1}})");
    a = select(clip, {1}, "mm");
    r = run("midi.preview", a);
    CHECK(r["start_beat"].asDouble() == 0);
    CHECK(peakOf(hear(a)) > .01);
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: trim either way under a moving clock") {
    if (!fs::exists(kPlayer)) return;
    run("tempo.set", R"({"points":[{"beat":0,"bpm":91,"ramp":true},{"beat":2,"bpm":143}]})");
    run("env.add",
        R"({"track":"tr_0","param":"playrate","points":[{"beat":0,"value":0.80},{"beat":1.37,"value":1.6},{"beat":2.5,"value":0.65}]})");
    auto a = select(item, {0, 1}, "cry");
    a["tail_seconds"] = 0;
    auto whole = hear(a);
    a["to"] = 1.354;
    auto first = hear(a);
    REQUIRE(first.front().size() < whole.front().size());
    a.asObject().erase("to");
    a["from"] = 1.354;
    checkExcerpt(whole, first, 0, first.front().size());
    checkExcerpt(whole, hear(a), first.front().size(), whole.front().size());
}

TEST_CASE_FIXTURE(PreviewRig,
                  "midi preview: refuse empty or reversed windows with a field to fix") {
    if (!fs::exists(kPlayer)) return;
    const auto v = app->head().version;
    for (const auto& [from, to, field] :
         std::vector<std::tuple<double, double, std::string>>{{0, .8, "to"},
                                                              {1.25, 1.25, "to"},
                                                              {1.3, 1.2, "to"},
                                                              {2, 3, "from"},
                                                              {1.2, 1.2 + 1e-9, "to"}}) {
        auto a = select(item, {1});
        a["tail_seconds"] = 0;
        a["from"] = from;
        a["to"] = to;
        CAPTURE(from);
        CAPTURE(to);
        const auto error = refusal("midi.preview", a);
        CHECK(error.code == "midi.preview");
        CHECK(error.path == "/args/" + field);
        CHECK_FALSE(error.hint.empty());
    }
    CHECK(app->head().version == v);
}

TEST_CASE_FIXTURE(PreviewRig, "midi preview: both sides of a cut use the same output frame") {
    if (!fs::exists(kPlayer)) return;
    run("transport.playrate.set", R"({"rate":0.99999999999,"preserve_pitch":false})");
    auto a = select(item, {0, 1}, "cry");
    const auto full = hear(a);
    a["to"] = 1;
    const auto left = hear(a);
    a.asObject().erase("to");
    a["from"] = 1;
    checkExcerpt(full, left, 0, left.front().size());
    checkExcerpt(full, hear(a), left.front().size(), full.front().size());
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// track.*, route.matrix, item.paste and midi.edit over the bus.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <filesystem>
#include <set>

#include "app_rig.h"
#include "automation/cycle_refusals.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig,
                  "midi.notes / midi.edit: ops by original index, one undo step, selection kept") {
    setupFixture(*app, d, "song_with_item");
    REQUIRE(
        d.execute({"midi.write",
                   j(R"({"item":"it_1","notation":"voice v; 1: C4:q D4:q E4:q F4:q"})"), kTest}));
    auto notes = [&] {
        auto r = requireValue(d.execute({"midi.notes", j(R"({"item":"it_1"})"), kTest}));
        return *r.find("notes");
    };
    auto n0 = notes();
    REQUIRE(n0.size() == 4);
    CHECK(n0.at(0).find("pitch")->asInt() == 60);
    CHECK(n0.at(1).find("start")->asDouble() == doctest::Approx(1.0));
    CHECK(n0.at(1).find("length")->asDouble() == doctest::Approx(1.0));
    const auto before = app->head().version;

    // Remove D (1), move E (2) up an octave and later, add a note at 0.5: all
    // indices refer to the list before the command.
    auto edit = d.execute({"midi.edit", j(R"({"item":"it_1","ops":[
        {"op":"remove","notes":[1]},
        {"op":"move","notes":[2],"semitones":12,"beats":0.25},
        {"op":"add","pitch":67,"start":0.5,"length":0.5,"velocity":80},
        {"op":"velocity","notes":[0],"velocity_delta":-127}]})"),
                           kTest});
    INFO((edit ? std::string() : edit.error().toString()));
    REQUIRE(edit);
    auto n1 = notes();
    REQUIRE(n1.size() == 4);  // C, G (added), E' (moved), F
    CHECK(n1.at(0).find("pitch")->asInt() == 60);
    CHECK(n1.at(0).find("velocity")->asInt() == 1);  // clamped
    CHECK(n1.at(1).find("pitch")->asInt() == 67);
    CHECK(n1.at(2).find("pitch")->asInt() == 76);
    CHECK(n1.at(2).find("start")->asDouble() == doctest::Approx(2.25));
    // The touched notes' new indices: C (velocity), G (added), E' (moved).
    const auto& sel = *edit->find("notes");
    REQUIRE(sel.size() == 3);
    CHECK(sel.at(0).asInt() == 0);
    CHECK(sel.at(1).asInt() == 1);
    CHECK(sel.at(2).asInt() == 2);
    CHECK(app->head().version == before + 1);  // one undo step

    // Quantize to the beat: E' at 2.25 snaps to 2.
    REQUIRE(
        d.execute({"midi.edit",
                   j(R"({"item":"it_1","ops":[{"op":"quantize","notes":[2],"grid":1}]})"), kTest}));
    CHECK(notes().at(2).find("start")->asDouble() == doctest::Approx(2.0));
    // Resize the end and the start.
    REQUIRE(d.execute(
        {"midi.edit",
         j(R"({"item":"it_1","ops":[{"op":"resize","notes":[3],"length_delta":1},{"op":"resize","notes":[0],"start_delta":0.5}]})"),
         kTest}));
    auto n2 = notes();
    CHECK(n2.at(3).find("length")->asDouble() == doctest::Approx(2.0));
    // CC points in and out.
    REQUIRE(d.execute(
        {"midi.edit",
         j(R"({"item":"it_1","ops":[{"op":"cc.set","number":1,"points":[{"beat":0,"value":10},{"beat":2,"value":100}]}]})"),
         kTest}));
    auto r = d.execute({"midi.notes", j(R"({"item":"it_1"})"), kTest});
    REQUIRE(r->find("cc")->size() == 2);
    REQUIRE(
        d.execute({"midi.edit",
                   j(R"({"item":"it_1","ops":[{"op":"cc.clear","number":1,"from":1}]})"), kTest}));
    r = d.execute({"midi.notes", j(R"({"item":"it_1"})"), kTest});
    CHECK(r->find("cc")->size() == 1);

    // Errors are structured and change nothing.
    const auto v = app->head().version;
    const auto bad =
        refusal("midi.edit", R"({"item":"it_1","ops":[{"op":"move","notes":[9],"beats":1}]})");
    CHECK(bad.code == "midi.note_index");
    CHECK(bad.path == "/args/ops/0/notes");
    CHECK(app->head().version == v);
    REQUIRE(d.execute({"history.undo", json::Value::object(), kTest}));  // the cc.clear
    r = d.execute({"midi.notes", j(R"({"item":"it_1"})"), kTest});
    CHECK(r->find("cc")->size() == 2);
}

TEST_CASE_FIXTURE(AppRig, "midi.edit quantize counts the grid from each bar") {
    setupFixture(*app, d, "song_with_item");
    run("timesig.set", R"({"bar":1,"meter":"7/8"})");
    run("item.set", R"({"item":"it_1","position":0})");
    // The downbeat of bar 2 is at 3.5; the note at 2.9 is a little early.
    run("midi.write",
        R"({"item":"it_1","notation":"meter 7/8; voice v; 1: C4:q D4:q E4:q F4:e | 2: G4:q r:*"})");
    run("midi.edit", R"({"item":"it_1","ops":[{"op":"resize","notes":[3],"start_delta":-0.1}]})");
    const model::Session start = app->head();
    const auto starts = [&](const model::Session& s) {
        std::vector<double> out;
        const auto& take = *s.takes.find(*s.items.find({model::Kind::Item, 1})->activeTake);
        const midi::Sequence& sequence = s.midi.find(*take.source)->sequence;
        for (const midi::Note& n : sequence.notes)
            out.push_back(static_cast<double>(n.start) / static_cast<double>(sequence.ppq));
        return out;
    };
    using Starts = std::vector<double>;
    REQUIRE(starts(start) == Starts{0, 1, 2, 2.9, 3.5});
    run("midi.edit", R"({"item":"it_1","ops":[{"op":"quantize","grid":1}]})");
    CHECK(starts(app->head()) == Starts{0, 1, 2, 3, 3.5});
    // A step recorded before the grid counted from the bars does what it did.
    const auto* made = app->versions().version(app->head().version);
    auto steps = made->txn.invocations;
    REQUIRE(steps.size() == 1);
    json::Value& op = steps[0].args["ops"].asArray()[0];
    REQUIRE(op.find("grid_from"));
    CHECK(op.find("grid_from")->asString() == "bar");
    op.asObject().erase("grid_from");
    const auto old = [&] {
        return requireValue(app->history().replay(registry, start, steps, made->id + 1)).session;
    };
    CHECK(starts(old()) == Starts{0, 1, 2, 3, 4});
    REQUIRE(app->history().undo());
    run("midi.edit", R"({"item":"it_1","ops":[{"op":"quantize","grid":1,"grid_from":"song"}]})");
    CHECK(starts(app->head()) == Starts{0, 1, 2, 3, 4});
}

TEST_CASE_FIXTURE(AppRig, "track.add: numbered names by type and the app's default monitoring") {
    auto add = [&](const char* args) {
        auto r = requireValue(d.execute({"track.add", j(args), kTest}));
        return *model::Id::parse(r.find("track")->asString());
    };
    const model::Id ch1 = add("{}"), ch2 = add("{}"), buss = add(R"({"type":"buss"})");
    const model::Id master = add(R"({"type":"master"})"), named = add(R"({"name":"Vox"})");
    const model::Session& s = app->head();
    CHECK(s.tracks.find(ch1)->name == "ch_1");
    CHECK(s.tracks.find(ch2)->name == "ch_2");
    CHECK(s.tracks.find(buss)->name == "buss_1");
    CHECK(s.tracks.find(master)->name == "mstr_1");
    CHECK(s.tracks.find(named)->name == "Vox");
    CHECK(model::trackLabel(s, model::kMaster) == "Master");
    // A new channel monitors (once armed) by default; the preference changes it.
    CHECK(s.tracks.find(ch1)->record.monitor == model::Monitor::On);
    CHECK(s.tracks.find(buss)->record.monitor == model::Monitor::Off);
    app->setDefaultMonitor(model::Monitor::Auto);
    const model::Id ch3 = add("{}");
    CHECK(app->head().tracks.find(ch3)->record.monitor == model::Monitor::Auto);
    CHECK(app->head().tracks.find(ch3)->name == "ch_3");
    // An unnamed track shows a label by type; a freed number is used again.
    run("track.set", R"({"track":")" + ch2.str() + R"(","name":""})");
    CHECK(model::trackLabel(app->head(), ch2) == "ch_2");
    run("track.remove", R"({"track":")" + ch1.str() + R"("})");
    const model::Id again = add(R"({"type":"buss"})");
    CHECK(app->head().tracks.find(again)->name == "buss_2");
    run("track.remove", R"({"track":")" + buss.str() + R"("})");
    const model::Id reused = add(R"({"type":"buss"})");
    CHECK(app->head().tracks.find(reused)->name == "buss_1");
}

TEST_CASE_FIXTURE(AppRig, "route.matrix: type rules, cycles and existing sends") {
    auto a = run("track.add", R"({"type":"buss","name":"A"})")["track"].asString();
    auto b = run("track.add", R"({"type":"buss","name":"B"})")["track"].asString();
    auto ch = run("track.add", R"({"name":"Vox"})")["track"].asString();
    run("track.move", R"({"track":"tr_3","parent":"tr_1"})");
    run("route.add", R"({"from":"tr_1","to":"tr_2"})");
    const auto m = run("route.matrix");
    // Sources in the views' order (the master's tree, a parent's channels before
    // its busses, the masters last) with depth and the views' labels; the
    // master's rule; a channel's rule as a destination.
    const auto& sources = *m.find("sources");
    REQUIRE(sources.size() == 4);
    CHECK(sources.at(0).find("id")->asString() == a);
    CHECK(sources.at(1).find("id")->asString() == ch);
    CHECK(sources.at(2).find("id")->asString() == b);
    CHECK(sources.at(3).find("id")->asString() == "tr_0");
    CHECK(sources.at(3).find("name")->asString() == "Master");
    CHECK(sources.at(3).find("rule")->find("code")->asString() == "route.strip_type");
    CHECK(sources.at(1).find("depth")->asInt() == 1);
    CHECK(sources.at(1).find("parent")->asString() == a);
    for (const auto& dst : m.find("destinations")->asArray())
        if (dst.find("id")->asString() == ch) CHECK(dst.find("rule") != nullptr);
    // A -> B exists, so B -> A (and Vox -> B -> A is fine; B -> A feeds back) is listed.
    REQUIRE(m.find("sends")->size() == 1);
    CHECK(m.find("sends")->at(0).find("from")->asString() == a);
    const auto& cycles = *m.find("cycles");
    REQUIRE(cycles.size() == 1);
    CHECK(cycles.at(0).find("from")->asString() == b);
    CHECK(cycles.at(0).find("to")->asString() == a);
    run("route.add", R"({"from":"tr_3","to":"tr_2"})");
    CHECK(refusal("route.add", R"({"from":"tr_2","to":"tr_1"})").code == "route.cycle");

    // A reaches C via B and directly. The preview and refusal must describe
    // the same first path, even after looking up other rows in that column.
    run("track.add", R"({"type":"buss","name":"C"})");
    run("route.add", R"({"from":"tr_2","to":"tr_4"})");
    run("route.add", R"({"from":"tr_1","to":"tr_4"})");
    const auto multi = run("route.matrix");
    const auto& paths = *multi.find("cycles");
    REQUIRE(paths.size() == 3);
    CHECK(paths.at(1).find("path")->asString() == "tr_1 -> tr_2 -> tr_4 -> tr_1");
    const auto error = refusal("route.add", R"({"from":"tr_4","to":"tr_1"})");
    CHECK(error.message.find("A (tr_1) -> B (tr_2) -> C (tr_4) -> A (tr_1)") != std::string::npos);
}

TEST_CASE_FIXTURE(AppRig,
                  "route.matrix: a rack's In modules are destinations; its own feed is a cycle") {
    const std::string synth = run("track.add", R"({"name":"Synth"})").find("track")->asString();
    const std::string gtr = run("track.add", R"({"name":"Gtr"})").find("track")->asString();
    const std::string fx =
        run("track.add", R"({"type":"buss","name":"FX"})").find("track")->asString();
    const std::string rack =
        run("rack.add", R"({"track":")" + synth + R"("})").find("rack")->asString();
    const std::string in1 =
        run("module.add", R"({"rack":")" + rack + R"(","type":"in"})").find("module")->asString();
    const std::string in2 =
        run("module.add", R"({"rack":")" + rack + R"(","type":"in","label":"Side"})")
            .find("module")
            ->asString();
    // Synth feeds FX, so FX hears the rack too.
    run("route.add", R"({"from":")" + synth + R"(","to":")" + fx + R"("})");
    const std::string send = run("route.add", R"({"from":")" + gtr + R"(","to":")" + in1 + R"("})")
                                 .find("id")
                                 ->asString();
    const json::Value m = run("route.matrix", "{}");
    // The In modules follow their home channel, in id order, named after the
    // rack as the input menu names an Out.
    const auto& dst = m.find("destinations")->asArray();
    std::vector<std::string> ids;
    for (const auto& x : dst) ids.push_back(x.find("id")->asString());
    const auto home = std::find(ids.begin(), ids.end(), synth);
    REQUIRE(home != ids.end());
    REQUIRE(home + 2 < ids.end());
    CHECK(*(home + 1) == in1);
    CHECK(*(home + 2) == in2);
    const json::Value& first = dst.at(static_cast<std::size_t>(home - ids.begin()) + 1);
    CHECK(first.find("kind")->asString() == "module");
    CHECK(first.find("name")->asString() == "Synth \u00bb In 1");
    CHECK(first.find("rack")->asString() == rack);
    CHECK(first.find("track")->asString() == synth);
    CHECK(first.find("rule") == nullptr);
    CHECK(dst.at(static_cast<std::size_t>(home - ids.begin()) + 2).find("name")->asString() ==
          "Synth \u00bb Side");
    // The send into In 1 is listed; the rack's Out feeding its channel is not a send.
    bool listed = false;
    for (const auto& x : m.find("sends")->asArray()) {
        CHECK(x.find("from")->asString().starts_with("tr_"));
        if (x.find("id")->asString() == send) {
            listed = true;
            CHECK(x.find("from")->asString() == gtr);
            CHECK(x.find("to")->asString() == in1);
        }
    }
    CHECK(listed);
    // The rack's Outs reach Synth and, through it, FX: both are cycles; Gtr
    // is not; the master is left to its rule.
    auto cycleOf = [&](const std::string& from, const std::string& to) {
        for (const auto& c : m.find("cycles")->asArray())
            if (c.find("from")->asString() == from && c.find("to")->asString() == to) return true;
        return false;
    };
    CHECK(cycleOf(synth, in2));
    CHECK(cycleOf(fx, in2));
    CHECK_FALSE(cycleOf(gtr, in2));
    CHECK_FALSE(cycleOf("tr_0", in2));
    // The path by id and by name (the rack unnamed: its home's, marked).
    for (const auto& c : m.find("cycles")->asArray())
        if (c.find("from")->asString() == fx && c.find("to")->asString() == in2) {
            CHECK(c.find("path")->asString() ==
                  rack + " -> " + synth + " -> " + fx + " -> " + rack);
            CHECK(c.find("names")->asString() == "Synth (rack) -> Synth -> FX -> Synth (rack)");
        }
    // What the matrix allows, route.add accepts; what it blocks, route.add refuses,
    // naming the path with its ids.
    CHECK(d.execute({"route.add", j(R"({"from":")" + gtr + R"(","to":")" + in2 + R"("})"), kTest}));
    for (const std::string& from : {synth, fx}) {
        const auto refused =
            refusal("route.add", R"({"from":")" + from + R"(","to":")" + in2 + R"("})");
        CHECK(refused.code == "route.cycle");
        CHECK(refused.message.starts_with("route creates a cycle: Synth (" + rack + ") -> Synth (" +
                                          synth + ")"));
    }
    const auto master = refusal("route.add", R"({"from":"tr_0","to":")" + in2 + R"("})");
    CHECK(master.code == "route.strip_type");
}

TEST_CASE_FIXTURE(AppRig,
                  "track.remove: a rack another channel hears moves home there; others go") {
    auto add = [&](const char* name) {
        return run("track.add", std::string(R"({"name":")") + name + R"("})")
            .find("track")
            ->asString();
    };
    const std::string synth = add("Synth"), lead = add("Lead"), pad = add("Pad"), seq = add("Seq"),
                      bass = add("Bass");
    // Synth's rack also plays into Lead (Lead's input is its Out).
    const json::Value made = run("rack.add", R"({"track":")" + synth + R"("})");
    const std::string rack = made.find("rack")->asString(), out = made.find("out")->asString();
    run("track.set", R"({"track":")" + lead + R"(","record_rack":")" + out + R"("})");
    // Pad's rack plays only into Pad, its home.
    const std::string alone =
        run("rack.add", R"({"track":")" + pad + R"("})").find("rack")->asString();
    // Seq's rack plays only MIDI into Bass, through a Note Out.
    const std::string notes =
        run("rack.add", R"({"track":")" + seq + R"("})").find("rack")->asString();
    const std::string noteOut =
        run("module.add", R"({"rack":")" + notes + R"(","type":"notes_out"})")
            .find("module")
            ->asString();
    run("route.add",
        R"({"from":{"module":")" + noteOut + R"("},"to":{"track":")" + bass + R"("},"midi":{}})");
    const auto at = [](const std::string& id) { return *model::Id::parse(id); };

    run("track.remove", R"({"track":")" + synth + R"("})");
    const model::Rack* moved = app->head().racks.find(at(rack));
    REQUIRE(moved);
    CHECK(moved->track == at(lead));
    CHECK(moved->name == "Synth");  // the name it showed, not its new home's
    CHECK(app->head().modules.find(at(out)));
    const model::Track* l = app->head().tracks.find(at(lead));
    REQUIRE(l->record.input);
    CHECK(app->head().routes.find(*l->record.input)->from.module == at(out));
    // One undo step brings Synth and the rack's old home back.
    run("history.undo", "{}");
    CHECK(app->head().tracks.find(at(synth)));
    CHECK(app->head().racks.find(at(rack))->track == at(synth));
    CHECK(app->head().racks.find(at(rack))->name.empty());
    run("history.redo", "{}");

    run("track.remove", R"({"track":")" + seq + R"("})");
    REQUIRE(app->head().racks.find(at(notes)));
    CHECK(app->head().racks.find(at(notes))->track == at(bass));

    run("track.remove", R"({"track":")" + pad + R"("})");
    CHECK_FALSE(app->head().racks.find(at(alone)));
    // Removing the rack's last channel removes it.
    run("track.remove", R"({"track":")" + lead + R"("})");
    CHECK_FALSE(app->head().racks.find(at(rack)));
    CHECK_FALSE(app->head().modules.find(at(out)));
}

TEST_CASE_FIXTURE(AppRig, "track.set: null takes off hardware audio or a rack's Out, each alone") {
    const std::string mic = run("track.add", R"({"name":"Mic"})").find("track")->asString();
    const json::Value made = run("rack.add", R"({"name":"Synth"})");
    const std::string synth = made.find("track")->asString(), out = made.find("out")->asString();
    const auto track = [&](const std::string& id) {
        return *app->head().tracks.find(*model::Id::parse(id));
    };
    const auto routes = [&] { return app->head().routes.size(); };
    const auto set = [&](const std::string& id, const std::string& fields) {
        run("track.set", R"({"track":")" + id + R"(",)" + fields + "}");
    };

    set(mic, R"("record_input":[1,2])");
    const auto withMic = routes();
    // A rack's Out is not hardware audio: record_rack: null leaves Mic's input.
    set(mic, R"("record_rack":null)");
    CHECK(track(mic).record.input);
    set(mic, R"("record_input":null)");
    CHECK_FALSE(track(mic).record.input);
    CHECK_FALSE(track(mic).record.midiInput);
    CHECK(routes() == withMic - 1);
    set(mic, R"("record_input":null)");  // nothing to take off
    CHECK(routes() == withMic - 1);

    // A keyboard replaces Synth's rack Out; null for another kind leaves it.
    set(synth, R"("record_midi":"*")");
    REQUIRE(track(synth).record.midiInput);
    set(synth, R"("record_input":null)");
    REQUIRE(track(synth).record.input);
    CHECK(model::midiInputRoute(app->head(), *model::Id::parse(synth)));
    set(synth, R"("record_rack":null)");
    const model::Track after = track(synth);
    REQUIRE(after.record.midiInput);
    CHECK(app->head().routes.find(*after.record.midiInput)->from.midiDevice == "*");
    CHECK(after.record.input == after.record.midiInput);  // the MIDI-only alias
    // The rack stays, homed on Synth; then no MIDI input either: blank.
    CHECK(app->head().racks.find(*model::Id::parse(made.find("rack")->asString())));
    set(synth, R"("record_midi":null)");
    CHECK_FALSE(track(synth).record.input);
    CHECK_FALSE(track(synth).record.midiInput);
    // A value with a null is still one audio input at a time.
    const auto both = refusal("track.set", R"({"track":")" + synth + R"(","record_rack":")" + out +
                                               R"(","record_input":[1]})");
    CHECK(both.code == "track.record_input");
    set(synth, R"("record_rack":")" + out + R"(","record_input":null)");
    CHECK(app->head().routes.find(*track(synth).record.input)->from.module ==
          model::Id::parse(out));
}

TEST_CASE_FIXTURE(AppRig, "track.set parent_send: off, a loop it would close is refused, back on") {
    const std::string a = run("track.add", R"({"type":"buss","name":"A"})")["track"].asString();
    const std::string b = run("track.add", R"({"type":"buss","name":"B"})")["track"].asString();
    run("track.move", R"({"track":")" + b + R"(","parent":")" + a + R"("})");
    // With B -> A as the parent send, A -> B would loop.
    CHECK_FALSE(
        d.execute({"route.add", j(R"({"from":")" + a + R"(","to":")" + b + R"("})"), kTest}));
    run("track.set", R"({"track":")" + b + R"(","parent_send":false})");
    CHECK_FALSE(app->head().tracks.find(*model::Id::parse(b))->parentSend.enabled);
    const std::string send =
        run("route.add", R"({"from":")" + a + R"(","to":")" + b + R"("})")["id"].asString();
    auto loop = requireError(
        d.execute({"track.set", j(R"({"track":")" + b + R"(","parent_send":true})"), kTest}));
    CHECK(loop.code == "route.cycle");
    CHECK_FALSE(app->head().tracks.find(*model::Id::parse(b))->parentSend.enabled);  // unchanged
    run("route.remove", R"({"route":")" + send + R"("})");
    run("track.set", R"({"track":")" + b + R"(","parent_send":true})");
    CHECK(app->head().tracks.find(*model::Id::parse(b))->parentSend.enabled);
    const auto master = refusal("track.set", R"({"track":"tr_0","parent_send":false})");
    CHECK(master.code == "track.parent_send");
}

TEST_CASE_FIXTURE(AppRig, "item.paste copies items as they were in a version, even after a cut") {
    run("track.add", R"({"name": "Keys"})");
    run("track.add", R"({"name": "Bass"})");
    run("item.add", R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:q E4:q G4:h"})");
    run("item.set", R"({"item": "it_1", "fade_in": 0.05})");
    const std::uint64_t copied = app->head().version;  // "Ctrl+C" remembers this
    run("item.remove", R"({"item": "it_1"})");         // the cut
    REQUIRE_FALSE(app->head().items.find(*model::Id::parse("it_1")));
    auto pasted =
        run("item.paste", std::string(R"({"version": )") + std::to_string(copied) +
                              R"(, "items": [{"item": "it_1", "track": "tr_2", "position": 8}]})");
    REQUIRE(pasted["items"].size() == 1);
    const model::Session& s = app->head();
    const model::Item& item = *s.items.find(*model::Id::parse(pasted["items"].at(0).asString()));
    CHECK(item.track == *model::Id::parse("tr_2"));
    CHECK(item.position == doctest::Approx(8));
    CHECK(item.fadeIn.length == doctest::Approx(0.05));
    const model::Take& take = *s.takes.find(*item.activeTake);
    REQUIRE(take.source);
    CHECK(s.midi.find(*take.source)->sequence.notes.size() == 3);
    // Fades given for the place it lands in are in place of its own.
    auto faded = run("item.paste", std::string(R"({"version": )") + std::to_string(copied) +
                                       R"(, "items": [{"item": "it_1", "track": "tr_2",
                                           "position": 16, "fade_in": 0, "fade_out": 0.5}]})");
    const model::Item& there =
        *app->head().items.find(*model::Id::parse(faded["items"].at(0).asString()));
    CHECK(there.fadeIn.length == 0);
    CHECK(there.fadeOut.length == 0.5);
    // Errors: a version that does not exist, a buss, an item not in that version.
    CHECK_FALSE(d.execute({"item.paste", j(R"({"version": 999999, "items": []})"), kTest}));
    run("track.add", R"({"name": "Bus", "type": "buss"})");
    const auto onBus = refusal(
        "item.paste", std::string(R"({"version": )") + std::to_string(copied) +
                          R"(, "items": [{"item": "it_1", "track": "tr_3", "position": 0}]})");
    CHECK(onBus.code == "track.strip_type");
}

TEST_CASE_FIXTURE(AppRig, "automation that a pan mode leaves unheard is named where that happens") {
    // Which envelopes the command's warnings are about.
    const auto named = [&](const char* command, const char* args) {
        std::vector<std::string> out;
        const auto reply = run(command, args);
        const auto* warnings = reply.find("warnings");
        if (!warnings) return out;
        for (const auto& w : warnings->asArray()) {
            CHECK(w.find("code")->asString() == "automation.ignored");
            CHECK(w.find("message")->asString().find("does not play in") != std::string::npos);
            out.push_back(w.find("path")->asString());
        }
        return out;
    };
    using Names = std::vector<std::string>;
    run("track.add", R"({"name":"Lead"})");
    run("track.add", R"({"name":"Double"})");
    run("group.add", R"({"name":"Voices","members":["tr_1","tr_2"],"links":["pan"]})");
    CHECK(named("env.add", R"({"track":"tr_1","param":"pan","points":[{"beat":0,"value":-20}]})") ==
          Names{});
    CHECK(named("env.add", R"({"track":"tr_2","param":"pan","points":[{"beat":0,"value":20}]})") ==
          Names{});
    CHECK(
        named("env.add", R"({"track":"tr_1","param":"width","points":[{"beat":0,"value":50}]})") ==
        Names{"/envelopes/en_3"});
    // On the track and on the one linked to it.
    CHECK(named("track.set", R"({"track":"tr_1","pan_mode":"dual"})") ==
          Names{"/envelopes/en_1", "/envelopes/en_2"});
    CHECK(app->head().envelopes.size() == 3);  // kept for when the mode comes back
    CHECK(named("track.set", R"({"track":"tr_1","pan_mode":"dual"})") == Names{});
    CHECK(named("track.set", R"({"track":"tr_1","pan_mode":"width"})") == Names{});
    CHECK(named("track.set", R"({"track":"tr_1","pan_mode":"pan"})") == Names{"/envelopes/en_3"});
    // One that is off, or has nothing to say.
    run("env.set", R"({"env":"en_1","active":false})");
    run("env.points.set", R"({"env":"en_2","points":[]})");
    CHECK(named("track.set", R"({"track":"tr_1","pan_mode":"dual"})") == Names{});
}

TEST_CASE_FIXTURE(
    AppRig, "track templates: a strip's settings and chains saved, then added as a new strip") {
    run("track.add", R"({"name": "Lead Vox"})");
    run("track.set",
        R"({"track": "tr_1", "volume_db": -4.5, "pan": -20, "color": "#ff8800", "monitor": "auto"})");
    run("track.set",
        R"({"track": "tr_1", "pan_mode": "width", "width": 35, "pan_law": {"db": -4.5, "boost": true}})");
    run("fx.add",
        R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain", "patch": {"params": {"gain": -6}}})");
    run("fx.add",
        R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain", "chain": "input", "patch": {"params": {"gain": -3}}})");
    auto saved = run("track.template.save", R"({"track": "tr_1", "name": "Vocal"})");
    CHECK(saved["effects"].asInt() == 2);
    CHECK(run("track.template.list")["templates"].size() == 1);
    // Saving again without replace is refused.
    CHECK_FALSE(
        d.execute({"track.template.save", j(R"({"track": "tr_1", "name": "Vocal"})"), kTest}));
    const auto before = app->versions().history(1000).size();
    auto loaded = run("track.template.load", R"({"name": "Vocal"})");
    CHECK(app->versions().history(1000).size() == before + 1);  // one undo step
    const model::Session& s = app->head();
    const model::Track& strip = *s.tracks.find(*model::Id::parse(loaded["track"].asString()));
    CHECK(strip.name == "Lead Vox");
    CHECK(strip.volumeDb == doctest::Approx(-4.5));
    CHECK(strip.pan == doctest::Approx(-20));
    CHECK(strip.panMode == model::PanMode::Width);
    CHECK(strip.width == doctest::Approx(35));
    REQUIRE(strip.panLaw);
    CHECK(*strip.panLaw == model::PanLaw{-4.5, true});
    CHECK(strip.color == "#ff8800");
    CHECK(strip.record.monitor == model::Monitor::Auto);
    REQUIRE(strip.chain.size() == 1);
    REQUIRE(strip.inputChain.size() == 1);
    CHECK(loaded["effects"].size() == 2);
    auto gainOf = [&](model::Id fx) {
        auto patch = run("fx.patch.get", std::string(R"({"fx": ")") + fx.str() + R"("})");
        return patch["patch"]["params"]["gain"].asDouble();
    };
    CHECK(gainOf(strip.chain[0]) == doctest::Approx(-6));
    CHECK(gainOf(strip.inputChain[0]) == doctest::Approx(-3));
    // Errors: neither or both sources, an unknown name.
    CHECK_FALSE(d.execute({"track.template.load", j("{}"), kTest}));
    CHECK_FALSE(d.execute({"track.template.load", j(R"({"name": "Nope"})"), kTest}));
}

TEST_CASE("the cycle rows cover every edge the model's cycle check walks") {
    // The check adds every edge with its kind (model::CycleEdgeKind, so the
    // compiler holds the sites); a kind without a row fails here, so a new
    // kind cannot reach the walker unrefused and undeclared. What this
    // cannot see: a new edge of an existing kind reaching the check through
    // what feeds it (midiFollowers, a modulation target's node, a new kind
    // of route end).
    std::set<std::string> walked;
    for (const model::CycleEdgeKind kind : model::kCycleEdgeKinds) {
        CHECK_FALSE(model::cycleEdgeWord(kind).empty());
        walked.insert(std::string(model::cycleEdgeWord(kind)));
    }
    CHECK(walked.size() == model::kCycleEdgeKinds.size());
    std::set<std::string> rowKinds;
    for (const detail::CycleRow& r : detail::kCycleRows) {
        const std::string edge(model::cycleEdgeWord(r.edge));
        CHECK_MESSAGE((r.by == detail::CycleBy::Own || !r.hint.empty()), r.command);
        rowKinds.insert(edge);
    }
    CHECK(walked == rowKinds);
}

TEST_CASE("track.set: a parent send closing a plain and a modulation cycle answers the plain one") {
    // X, a buss under the buss P with its parent send off; a send P -> X; a
    // follower of P modulating a gain on X. X's parent send turned on closes
    // X -> P -> X (plain) and P -> the rack -> X -> P (modulation). Whichever
    // was made first, the answer is route.cycle: removing the modulation
    // would leave the plain cycle.
    for (const bool modulationFirst : {false, true}) {
        INFO("modulation first " << modulationFirst);
        AppRig rig;
        auto& app = rig.app;
        cmd::Dispatcher& d = rig.d;
        setupFixture(*app, d, "song");
        auto run = [&](std::string name, const json::Value& args) {
            return requireValue(d.execute({std::move(name), args, kTest}));
        };
        const std::string p =
            run("track.add", j(R"({"name": "P", "type": "buss"})"))["track"].asString();
        const std::string x =
            run("track.add", j(R"({"name": "X", "type": "buss"})"))["track"].asString();
        auto off = json::Value::object({{"track", x}, {"parent_send", false}});
        run("track.set", off);
        auto move = json::Value::object({{"track", x}, {"parent", p}});
        run("track.move", move);
        auto send = json::Value::object({{"from", p}, {"to", x}});
        const auto modulateX = [&] {
            json::Value fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
            fx["track"] = x;
            json::Value m = j(R"({"source": "follower", "depth": 0.2})");
            m["from"] = p;
            m["target"] = json::Value::object();
            m["target"]["fx"] = run("fx.add", fx)["fx"].asString();
            m["target"]["param"] = "gain";
            run("modulate", m);
        };
        if (modulationFirst) modulateX();
        run("route.add", send);
        if (!modulationFirst) modulateX();
        auto on = json::Value::object({{"track", x}, {"parent_send", true}});
        const auto r = requireError(d.execute({"track.set", on, kTest}));
        CHECK(r.code == "route.cycle");
        CHECK(r.path == "/args/parent_send");
    }
}

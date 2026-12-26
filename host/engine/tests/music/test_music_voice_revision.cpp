// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Revising a playing instrument: what is kept, what is refused, and merges.
#include "music/music_keys.h"

namespace {
using namespace music_keys;

TEST_CASE("music instruments: a revised voice keeps its settings, recording and undo") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    bool sampler = false;
    SUBCASE("synth") {}
    SUBCASE("sampler") { sampler = true; }
    CAPTURE(sampler);
    Keys k;
    const std::string signal = sampler ? "sample(t*pitch/440)" : "sine(pitch)";
    auto install = Value::object(
        {{"source", "local shape=knob('Shape',.1,.05,.5)\ninstrument('Carry'," + signal +
                        "*decay(shape)*velocity*adsr(.002,.04,.6,.05),"
                        "{gain=.35,voices=12,dynamics='both',articulation=.7})"},
         {"target", "track"}});
    std::string input;
    if (sampler) install["input"] = input = recordSlices(k);
    const auto made = k.run("music.instrument", install);
    const auto fx = *made.find("fx");
    // The installed WAV is the only recording the revision can read.
    if (sampler) k.run("item.remove", Value::object({{"item", input}}));
    auto adjusted = Value::object({{"shape", .28},
                                   {"output_gain", .5},
                                   {"voice_limit", 2},
                                   {"key_dynamics", "level"},
                                   {"articulation", .45}});
    k.run("fx.patch.merge",
          Value::object({{"fx", fx}, {"patch", Value::object({{"params", adjusted}})}}));
    auto phrase = k.run(
        "music.write",
        Value::object({{"track", *made.find("track")},
                       {"source", "note(.25,60,.8,80) note(.5,69,.8,110) note(.75,64,.8,50)"}}));
    const auto before = k.mix("before");
    REQUIRE(loudest(before.at(0), 6000, 48000) > .01);

    // The original voice played an octave higher says what the revision must
    // sound like, with the same settings, without using the new command.
    auto up = Value::object({{"op", "move"}, {"notes", json::Array{0, 1, 2}}, {"semitones", 12}});
    k.run("midi.edit",
          Value::object({{"item", phrase["item"]}, {"ops", json::Array{std::move(up)}}}));
    const auto octave = k.mix("octave");
    REQUIRE(furthest(octave, 0, before, 48000) > .01);
    k.run("history.undo");

    auto original = readVoice(k, fx);
    auto args = revision(
        k, fx,
        {sampler ? replaceText("/ 440", "/ 220") : replaceText("sine(pitch)", "sine(pitch * 2)")});
    const auto version = k.app->head().version;
    const auto next = k.app->versions().nextVersion();  // the comparison used and undid a version
    auto result = k.run("music.instrument", args);
    CHECK(k.app->head().version == next);
    CHECK(result["fx"] == fx);
    CHECK(result["track"] == *made.find("track"));
    CHECK(result["plugin"] != *made.find("plugin"));
    CHECK(storedFx(k, fx).plugin.id == result["plugin"].asString());
    CHECK(result["previous_fx_hash"] == original["fx_hash"]);
    CHECK(result["fx_hash"] != original["fx_hash"]);
    auto revisedVoice = readVoice(k, fx);
    CHECK(result["fx_hash"] == revisedVoice["fx_hash"]);

    auto patch = currentSettings(k, fx);
    for (const auto& expected : adjusted.asObject()) {
        CAPTURE(expected.key);
        const auto* value = patch["params"].find(expected.key);
        REQUIRE(value);
        if (expected.value.isNumber())
            CHECK(value->asDouble() == doctest::Approx(expected.value.asDouble()));
        else
            CHECK(*value == expected.value);
    }
    if (sampler) {
        CHECK(patch["properties"]["material"] == result["sample_input"]);
        const fs::path material = result["properties"]["material"].asString();
        REQUIRE(fs::is_regular_file(material));
        CHECK(requireValue(sha256File(material)) == original["input"]["hash"].asString());
        CHECK(revisedVoice["input"]["hash"] == original["input"]["hash"]);
    }
    const auto revised = k.mix("revised");
    CHECK(furthest(revised, 0, octave, 48000) < 1e-4);

    const auto stale = requireError(k.call("music.instrument", args));
    CHECK(stale.code == "music.stale");
    CHECK(stale.path == "/args/fx_hash");
    CHECK(k.app->head().version == next);

    k.run("history.undo");
    CHECK(k.app->head().version == version);
    CHECK(readVoice(k, fx)["fx_hash"] == original["fx_hash"]);
    CHECK(k.mix("undone") == before);
    k.run("history.redo");
    CHECK(k.mix("redone") == revised);
    const auto project = Value::object({{"path", (k.dir.path / "revised.json").string()}});
    k.run("project.save", project);
    k.run("project.open", project);
    CHECK(readVoice(k, fx)["fx_hash"] == result["fx_hash"]);
    CHECK(k.mix("reopened") == revised);
}

TEST_CASE("music instruments: a running engine plays the revision at the same effect ID") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto before = k.mix("before");
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    // The old instance is loaded and processing when the voice changes.
    k.backend.run(2);
    k.run("music.instrument", revision(k, made["fx"], {replaceText("2.71", "3.5")}));
    k.backend.run(2);
    k.run("transport.play");
    k.backend.run(418);
    const auto offset = 4 * 128 + k.app->engine()->outputLatency();
    k.app->stopEngine();
    const auto revised = k.mix("revised");
    REQUIRE(furthest(revised, 0, before, 48000) > .01);
    for (int c = 0; c < 2; ++c) {
        const auto& live = k.backend.capture().channels[c];
        REQUIRE(live.size() >= offset + 48000);
        CHECK(std::equal(revised[c].begin(), revised[c].begin() + 48000, live.begin() + offset));
    }
}

TEST_CASE("music instruments: a revision is one edit to one effect") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto add = [&](const Value& track, int index) {
        return k.run(
            "fx.add",
            Value::object({{"track", track}, {"plugin", made["plugin"]}, {"index", index}}))["fx"];
    };
    // The same voice before and after it in the chain, and on another channel.
    add(made["track"], 0);
    add(made["track"], 2);
    const auto other = add(k.run("track.add")["track"], 0);
    k.run("fx.set",
          Value::object({{"fx", fx}, {"wet", 60}, {"label", "Lead bell"}, {"bypass", true}}));
    k.run("fx.param.set", Value::object({{"fx", fx}, {"values", Value::object({{"ring", .38}})}}));
    k.run(
        "fx.learn.set",
        Value::object({{"fx", fx},
                       {"param", "ring"},
                       {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", 21}})}}));
    k.run("env.add",
          Value::object({{"fx", fx},
                         {"param", "output_gain"},
                         {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}}),
                                                Value::object({{"beat", 2}, {"value", .7}})}}}));
    k.run("modulate", Value::object({{"target", Value::object({{"fx", fx}, {"param", "ring"}})},
                                     {"source", "macro"}}));
    const auto otherVoice = readVoice(k, other);
    const auto args = revision(k, fx, {replaceText("2.71", "3.5")});
    const model::Session before = k.app->head();
    const auto old = storedFx(k, fx);

    auto result = k.run("music.instrument", args);
    CHECK(result["track"] == made["track"]);
    const model::Session after = k.app->head();
    CHECK(after.version == before.version + 1);
    const auto changes = model::diff(before, after);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].op == model::Change::Op::Update);
    CHECK(changes[0].id.str() == fx.asString());
    for (const auto& field : changes[0].fields) {
        CAPTURE(field);
        CHECK((field == "plugin" || field == "patch"));
    }
    const auto now = storedFx(k, fx);
    CHECK(now.plugin.id == result["plugin"].asString());
    auto expected = old;
    expected.plugin = now.plugin;
    expected.patch = now.patch;
    CHECK(now == expected);
    CHECK(currentSettings(k, fx)["params"]["ring"].asDouble() == doctest::Approx(.38));
    CHECK(readVoice(k, other) == otherVoice);

    const auto history = k.app->versions().history(1);
    REQUIRE(history.size() == 1);
    REQUIRE(history[0]->txn.invocations.size() == 1);
    CHECK(history[0]->txn.invocations[0].command == "music.instrument.commit");
    k.run("history.undo");
    CHECK(model::diff(before, k.app->head()).empty());
}

TEST_CASE("music instruments: a full source brings its own settings to a master or buss") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto install = k.keys("library");
    const auto plugin = k.run("music.instrument", install)["plugin"];
    Value strip = "tr_0";
    SUBCASE("master") {}
    SUBCASE("buss") {
        strip = k.run("track.add", Value::object({{"name", "Bus"}, {"type", "buss"}}))["track"];
    }
    CAPTURE(strip.asString());
    const auto fx = k.run("fx.add", Value::object({{"track", strip}, {"plugin", plugin}}))["fx"];
    k.run("fx.param.set",
          Value::object(
              {{"fx", fx}, {"values", Value::object({{"ring", .5}, {"output_gain", .9}})}}));
    const auto hash = readVoice(k, fx)["fx_hash"];
    const auto before = k.app->head().version;
    auto result =
        k.run("music.instrument", Value::object({{"target", "fx"},
                                                 {"fx", fx},
                                                 {"fx_hash", hash},
                                                 {"source", R"lua(
                           local ring=knob("Ring",.15,.05,.8)
                           local tone=knob("Tone",.3,0,1)
                           instrument("Dull",sine(pitch)*decay(.1))
                           local bright=instrument("Bright",saw(pitch)*(tone+.1)*decay(ring),
                                                   {gain=.6,voices=3})
                           play(bright,0,60,1)
                       )lua"},
                                                 {"instrument", "Bright"},
                                                 {"controls", Value::object({{"Tone", .45}})}}));
    CHECK(k.app->head().version == before + 1);
    CHECK(result["fx"] == fx);
    CHECK(result["track"] == strip);
    CHECK(k.app->head().items.empty());
    auto params = currentSettings(k, fx)["params"];
    CHECK(params["ring"].asDouble() == doctest::Approx(.15));
    CHECK(params["tone"].asDouble() == doctest::Approx(.45));
    CHECK(params["output_gain"].asDouble() == doctest::Approx(.6));
    CHECK(params["voice_limit"].asDouble() == 3);
    const auto text = readVoice(k, fx)["source"].asString();
    CHECK(text.find("Bright") != text.npos);
    CHECK(text.find("Dull") == text.npos);
}

TEST_CASE("music instruments: a revision cannot change a parameter that something controls") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto install =
        Value::object({{"source",
                        "local tone=knob('Tone',.3,0,1)\nlocal ring=knob('Ring time',.25,.05,.8)\n"
                        "instrument('Glass',sine(pitch)*(tone+.2)*decay(ring)*velocity)"},
                       {"target", "track"}});
    const auto fx = k.run("music.instrument", install)["fx"];
    const auto twin = k.run("music.instrument", install)["fx"];
    const auto learn = [&](const char* param, int number) {
        k.run("fx.learn.set",
              Value::object(
                  {{"fx", fx},
                   {"param", param},
                   {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", number}})}}));
    };
    const auto automate = [&] {
        return k.run(
            "env.add",
            Value::object({{"fx", fx},
                           {"param", "ring_time"},
                           {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
    };
    const auto modulate = [&] {
        return k.run("modulate",
                     Value::object({{"target", Value::object({{"fx", fx}, {"param", "ring_time"}})},
                                    {"source", "macro"}}));
    };
    SUBCASE("an envelope") { automate(); }
    SUBCASE("an inactive envelope") {
        k.run("env.set", Value::object({{"env", automate()["env"]}, {"active", false}}));
    }
    SUBCASE("MIDI learn") { learn("ring_time", 21); }
    SUBCASE("modulation") { modulate(); }
    SUBCASE("disabled modulation") {
        k.run("modulation.set",
              Value::object({{"modulation", modulate()["modulation"]}, {"enabled", false}}));
    }
    const std::string ring = R"(knob("Ring time", 0.25, 0.05, 0.8))";
    const std::string tone = R"(knob("Tone", 0.3, 0, 1))";
    const auto renamed = replaceText(ring, R"(knob("Ring span", 0.25, 0.05, 0.8))");
    // "Ring-time" takes the key ring_time first. The label stays the same.
    const auto shifted = replaceText(tone, R"(knob("Ring-time", 0.3, 0, 1))");
    const auto keys =
        k.run("music.instrument", Value::object({{"fx", twin}, {"patch", json::Array{shifted}}}));
    REQUIRE(keys.find("parameters")->find("Ring time")->asString() == "ring_time_2");

    const auto refuse = [&](const Value& edit) {
        CAPTURE(json::writeCompact(edit));
        // The program itself is fine, so only the binding can stop it.
        k.run("music.check", Value::object({{"fx", twin}, {"patch", json::Array{edit}}}));
        const auto version = k.app->head().version;
        const auto error = requireError(k.call("music.instrument", revision(k, fx, {edit})));
        CHECK(error.code.starts_with("music."));
        CHECK(error.code != "music.stale");
        CHECK_FALSE(error.hint.empty());
        CHECK(k.app->head().version == version);
    };
    refuse(renamed);
    refuse(shifted);
    refuse(replaceText(ring, R"(knob("Ring time", 0.25, 0.05, 0.9))"));
    refuse(replaceText(ring, R"(knob("Ring time", 0.25, 0.1, 0.8))"));
    refuse(replaceText(ring, "channels(0.25)"));

    // A new starting value and a change to another knob leave the target alone.
    const model::Session before = k.app->head();
    k.run("music.instrument", revision(k, fx,
                                       {replaceText(ring, R"(knob("Ring time", 0.4, 0.05, 0.8))"),
                                        replaceText(tone, R"(knob("Color", 0.3, 0, 2))")}));
    CHECK(model::diff(before, k.app->head()).size() == 1);
    auto params = currentSettings(k, fx)["params"];
    CHECK(params["ring_time"].asDouble() == doctest::Approx(.4));
    CHECK(params["color"].asDouble() == doctest::Approx(.3));
    // The same voice with nothing attached to its knobs accepts the new name: its bypass is the
    // host's.
    k.run("env.add",
          Value::object({{"fx", twin},
                         {"param", "host.bypass"},
                         {"points", json::Array{Value::object({{"beat", 0}, {"value", true}})}}}));
    k.run(
        "fx.learn.set",
        Value::object({{"fx", twin},
                       {"param", "host.bypass"},
                       {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", 23}})}}));
    k.run("music.instrument", revision(k, twin, {renamed}));
    CHECK(currentSettings(k, twin)["params"].find("ring_span"));

    // Touch settings exist only while the voice reads velocity.
    learn("articulation", 22);
    refuse(replaceText("velocity", "1"));
}

TEST_CASE("music instruments: a revision needs a guarded, editable instrument") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    auto score = k.run("music.write",
                       Value::object({{"source", kKeys}, {"length", 2}, {"new_track", true}}));
    auto args = revision(k, made["fx"], {replaceText("2.71", "3.5")});
    std::string code;
    SUBCASE("no effect") {
        args = Value::object({{"target", "fx"}, {"source", kKeys}, {"instrument", "Glass"}});
    }
    SUBCASE("no hash") { args.asObject().erase("fx_hash"); }
    SUBCASE("a score item") { args["item"] = score["item"]; }
    SUBCASE("copied notes") { args["copy_notes"] = true; }
    SUBCASE("a frozen channel") {
        k.run("track.freeze", Value::object({{"track", made["track"]}}));
        code = "track.frozen";
    }
    const model::Session before = k.app->head();
    const auto error = requireError(k.call("music.instrument", args));
    INFO(error.toString());
    if (code.empty())
        CHECK(error.code.starts_with("music."));
    else
        CHECK(error.code == code);
    CHECK_FALSE(error.hint.empty());
    CHECK(k.app->head().version == before.version);
    CHECK(model::diff(before, k.app->head()).empty());
}

TEST_CASE("music instruments: a revision refuses a plug-in that music code did not make") {
    Keys k(false);
    const auto track = k.run("track.add")["track"];
    auto added =
        k.run("fx.add", Value::object({{"track", track}, {"plugin", "com.suppleaudio.test.sine"}}));
    const auto before = k.app->head().version;
    const auto error = requireError(
        k.call("music.instrument", Value::object({{"target", "fx"},
                                                  {"fx", added["fx"]},
                                                  {"fx_hash", "sha256:" + std::string(64, '0')},
                                                  {"source", kKeys},
                                                  {"instrument", "Glass"}})));
    CHECK(error.code == "music.instrument");
    CHECK(error.path == "/args/fx");
    CHECK(k.app->head().version == before);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
}

TEST_CASE("music instruments: a revision job checks the effect again before publication") {
    if (!fs::exists(kPlayer)) return;
    music_fixture::PendingJobs queued;
    Keys k(true, "supple-music-revise-", queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto scripts = [&] {
        return std::distance(fs::directory_iterator(k.app->scriptDir()), fs::directory_iterator{});
    };
    const auto installed = scripts();
    json::Array edits{replaceText("2.71", "3.5")};
    std::function<void()> meanwhile;
    bool accepted = false;
    std::string code;
    SUBCASE("a knob moved") {
        code = "music.stale";
        meanwhile = [&] {
            k.run("fx.param.set",
                  Value::object({{"fx", fx}, {"values", Value::object({{"ring", .33}})}}));
        };
    }
    SUBCASE("the effect was removed") {
        meanwhile = [&] { k.run("fx.remove", Value::object({{"fx", fx}})); };
    }
    SUBCASE("the renamed knob was automated") {
        // An envelope is not in fx_hash, so the hash alone cannot catch this.
        edits.push_back(replaceText("\"Ring\"", "\"Shine\""));
        meanwhile = [&] {
            k.run("env.add",
                  Value::object(
                      {{"fx", fx},
                       {"param", "ring"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
        };
    }
    SUBCASE("the player only renamed the effect and set its mix") {
        accepted = true;
        meanwhile = [&] {
            k.run("fx.set", Value::object({{"fx", fx}, {"label", "Kept"}, {"wet", 40}}));
        };
    }
    auto args = revision(k, fx, std::move(edits));
    args["job"] = true;
    auto job = k.run("music.instrument", args);
    hold.finish();
    const auto playerStep = k.app->versions().nextVersion();
    // execute() drains queued publications after running the player's edit.
    meanwhile();
    k.bus->flushJobEvents();
    auto state = requireValue(k.bus->jobs().status(job["job"].asString()));
    INFO(json::writeCompact(state));
    if (accepted) {
        REQUIRE(state["status"] == "done");
        CHECK(k.app->head().version == playerStep + 1);
        const auto now = storedFx(k, fx);
        CHECK(now.plugin.id == state["result"]["plugin"].asString());
        CHECK(now.label == "Kept");
        CHECK(now.wet == 40);
        k.run("history.undo");
        CHECK(k.app->head().version == playerStep);
        CHECK(storedFx(k, fx).plugin.id == made["plugin"].asString());
        CHECK(storedFx(k, fx).label == "Kept");
        return;
    }
    CHECK(state["status"] == "failed");
    if (!code.empty()) CHECK(state["error"]["code"] == code);
    CHECK(k.app->head().version == playerStep);
    CHECK(scripts() == installed);
}

TEST_CASE("music instruments: a merge replays a revision without installing it again") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto branch = Value::object({{"name", "voice"}});
    k.run("branch.create", branch);
    json::Array edits{replaceText("2.71", "3.5")};
    bool accepted = false;
    std::function<void()> onMain;
    SUBCASE("main changed the effect's label and added a channel") {
        accepted = true;
        onMain = [&] {
            k.run("fx.set", Value::object({{"fx", fx}, {"label", "Kept"}}));
            k.run("track.add", Value::object({{"name", "Other"}}));
        };
    }
    SUBCASE("main revised the same voice") {
        onMain = [&] { k.run("music.instrument", revision(k, fx, {replaceText("2.71", "4")})); };
    }
    SUBCASE("main automated the knob that the branch renamed") {
        edits.push_back(replaceText("\"Ring\"", "\"Shine\""));
        onMain = [&] {
            k.run("env.add",
                  Value::object(
                      {{"fx", fx},
                       {"param", "ring"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
        };
    }
    const auto plugin =
        k.run("music.instrument", revision(k, fx, std::move(edits)))["plugin"].asString();
    const auto revised = k.mix("branch");
    // Replay must not need, or restore, what the first run installed beside the script.
    const auto origin =
        k.app->scriptDir() / ("music_" + plugin.substr(plugin.rfind('.') + 1)) / "voice.lua";
    REQUIRE(fs::remove(origin));
    k.run("branch.switch", Value::object({{"name", "main"}}));
    REQUIRE(storedFx(k, fx).plugin.id == made["plugin"].asString());
    onMain();
    const model::Session before = k.app->head();
    const auto merge = Value::object({{"from", "voice"}});
    if (accepted) {
        CHECK_FALSE(k.run("branch.merge", merge)["fast_forward"].asBool());
        CHECK(storedFx(k, fx).plugin.id == plugin);
        CHECK(storedFx(k, fx).label == "Kept");
        CHECK(k.mix("merged") == revised);
    } else {
        CHECK(requireError(k.call("branch.merge", merge)).code == "branch.conflict");
        CHECK(k.app->head().version == before.version);
        CHECK(model::diff(before, k.app->head()).empty());
    }
    CHECK_FALSE(fs::exists(origin));
}

TEST_CASE("music instruments: reuse a revision guard, or keep redo on an unchanged voice") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto made = k.run("music.instrument", k.keys());
    const auto fx = *made.find("fx");
    auto args =
        Value::object({{"target", "fx"}, {"fx", fx}, {"fx_hash", readVoice(k, fx)["fx_hash"]}});
    const auto original = k.app->head().version;
    args["controls"] = Value::object({{"Ring", .34}});
    auto first = k.run("music.instrument", args);
    CHECK(first["changed"] == true);
    CHECK(currentSettings(k, fx)["params"]["ring"].asDouble() == doctest::Approx(.34));
    const auto edited = k.app->head().version;
    args["fx_hash"] = first["fx_hash"];
    auto again = k.run("music.instrument", args);
    CHECK(again["changed"] == false);
    CHECK(again["fx_hash"] == first["fx_hash"]);
    CHECK(k.app->head().version == edited);
    k.run("history.undo");
    args = Value::object({{"target", "fx"}, {"fx", fx}, {"fx_hash", first["previous_fx_hash"]}});
    CHECK(k.run("music.instrument", args)["changed"] == false);
    CHECK(k.app->head().version == original);
    k.run("history.redo");
    CHECK(k.app->head().version == edited);
    CHECK(readVoice(k, fx)["fx_hash"] == first["fx_hash"]);
}

TEST_CASE("music instruments: a narrower map warns and a new seed survives the swap") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto made = k.run("music.instrument", k.keys());
    const auto fx = *made.find("fx");
    auto args = Value::object(
        {{"target", "fx"},
         {"fx", fx},
         {"fx_hash", readVoice(k, fx)["fx_hash"]},
         {"source", "instrument('Two pads',noise()*decay(by_key({[60]=.3,[67]=.2})))"},
         {"seed", 91}});
    const auto before = k.app->head().midi;
    auto result = k.run("music.instrument", args);
    REQUIRE(result.find("warnings"));
    CHECK(json::writeCompact(result["warnings"]).find("126") != std::string::npos);
    CHECK(result["mapped_keys"] == Value(json::Array{60, 67}));
    CHECK(readVoice(k, fx)["seed"] == 91);
    CHECK(k.app->head().midi.sameStorage(before));
    args["fx_hash"] = result["fx_hash"];
    args.asObject().erase("source");
    args["seed"] = 83;
    auto reseeded = k.run("music.instrument", args);
    CHECK(reseeded["plugin"] != result["plugin"]);
    CHECK_FALSE(reseeded.find("warnings"));
    CHECK(readVoice(k, fx)["seed"] == 83);
}

TEST_CASE("music instruments: replaying a connection checks the revised control") {
    if (!fs::exists(kPlayer)) return;
    const auto install =
        Value::object({{"source",
                        "local tone=knob('Tone',.3,0,1)\nlocal ring=knob('Ring time',.25,.05,.8)\n"
                        "instrument('Glass',sine(pitch)*(tone+.2)*decay(ring)*velocity)"},
                       {"target", "track"}});
    for (int action : {0, 1, 2}) {
        CAPTURE(action);
        Keys k;
        const auto fx = k.run("music.instrument", install)["fx"];
        k.run("branch.create", Value::object({{"name", "wiring"}}));
        if (action == 0)
            k.run("env.add",
                  Value::object(
                      {{"fx", fx},
                       {"param", "Ring time"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
        else if (action == 1)
            k.run("fx.learn.set",
                  Value::object(
                      {{"fx", fx},
                       {"param", "ring_time"},
                       {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", 8}})}}));
        else
            k.run("modulate",
                  Value::object({{"target", Value::object({{"fx", fx}, {"param", "ring_time"}})},
                                 {"source", "macro"}}));
        k.run("branch.switch", Value::object({{"name", "main"}}));
        auto merge = Value::object({{"from", "wiring"}});
        // Keep the same key, first with a different name and then a different range.
        for (const auto& edit :
             {replaceText("\"Tone\"", "\"Ring-time\""), replaceText("0.05, 0.8", "0.05, 8")}) {
            CAPTURE(json::writeCompact(edit));
            k.run("music.instrument", revision(k, fx, {edit}));
            const auto version = k.app->head().version;
            CHECK(requireError(k.call("branch.merge", merge)).code == "branch.conflict");
            CHECK(k.app->head().version == version);
            CHECK(k.app->head().envelopes.empty());
            CHECK(k.app->head().modulations.empty());
            CHECK(storedFx(k, fx).learn.empty());
            k.run("history.undo");
        }
        k.run("music.instrument", revision(k, fx, {replaceText("0.25, 0.05", "0.35, 0.05")}));
        CHECK_FALSE(k.run("branch.merge", merge)["fast_forward"].asBool());
        if (action == 0) CHECK(k.app->head().envelopes.size() == 1);
        if (action == 1) CHECK(storedFx(k, fx).learn.size() == 1);
        if (action == 2) CHECK(k.app->head().modulations.size() == 1);
        CHECK(currentSettings(k, fx)["params"]["ring_time"].asDouble() == doctest::Approx(.35));
    }
}

TEST_CASE("music instruments: releasing automation keeps its last value out of the patch") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto id = *model::Id::parse(fx.asString());
    k.run("fx.param.set", Value::object({{"fx", fx}, {"values", Value::object({{"ring", .12}})}}));
    auto before = readVoice(k, fx);
    auto lane = k.run(
        "env.add",
        Value::object({{"fx", fx},
                       {"param", "Ring"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .7}})}}}));
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    auto* instance = k.app->instanceOf(id);
    REQUIRE(instance);
    k.run("transport.play");
    k.backend.run(10);
    k.run("transport.stop");
    k.backend.run(1);
    auto actual = requireValue(json::parse(requireValue(instance->getPatch(false))));
    // Effect lanes use normalized values. Ring runs from .05 to .8.
    REQUIRE(actual["params"]["ring"].asDouble() == doctest::Approx(.05 + .75 * .7));
    SUBCASE("remove") { k.run("env.remove", Value::object({{"env", lane["env"]}})); }
    SUBCASE("disable") {
        k.run("env.set", Value::object({{"env", lane["env"]}, {"active", false}}));
    }
    SUBCASE("undo") { k.run("history.undo"); }
    auto restored = readVoice(k, fx);
    CHECK(restored["source"] == before["source"]);
    // A different live knob can still be ahead of the model.
    actual["params"]["output_gain"] = .33;
    REQUIRE(instance->setPatch(json::writeCompact(actual), CLAP_SUPPLE_SET_REPLACE));
    auto result =
        k.run("music.instrument", revision(k, fx, {replaceText("\"Glass\"", "\"Polished\"")}));
    CHECK(result["changed"].asBool());
    const auto settings = currentSettings(k, fx);
    CHECK(settings.find("params")->find("ring")->asDouble() == doctest::Approx(.12));
    CHECK(settings.find("params")->find("output_gain")->asDouble() == doctest::Approx(.33));
    CHECK(k.app->versions().history(1).front()->txn.label == "Revise instrument");
    k.app->stopEngine();
}

TEST_CASE("music instruments: keyboard controls and user knobs can share a name") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto sound = R"lua(
local x=knob("Output gain", .33, 0, 1)+knob("Output gain (keyboard)", .4, 0, 1)
local y=knob("Voices", .32, 0, 1)+knob("Articulation", .5, 0, 1)+knob("Key dynamics", .1, 0, 1)
instrument("Confetti",sine(pitch)*velocity*x*y,{gain=.17,voices=12})
)lua";
    auto made = k.run("music.instrument", Value::object({{"source", sound}, {"target", "track"}}));
    const auto fx = made["fx"];
    CHECK(made["parameters"]["Output gain"] == "output_gain_2");
    CHECK(made["parameters"]["Voices"] == "voices");
    CHECK(made["parameters"]["Articulation"] == "articulation_2");
    CHECK(made["parameters"]["Key dynamics"] == "key_dynamics_2");
    auto params = currentSettings(k, fx)["params"];
    CHECK(params["output_gain_2"].asDouble() == doctest::Approx(.33));
    CHECK(params["output_gain"].asDouble() == doctest::Approx(.17));
    CHECK(params["voices"].asDouble() == doctest::Approx(.32));
    CHECK(params["voice_limit"].asDouble() == 12);
    auto voice = readVoice(k, fx);
    CHECK(voice["controls"].size() == 5);
    CHECK(voice["source"].asString().find("Output gain (keyboard 2)") == std::string::npos);
    auto same = k.run("music.instrument",
                      Value::object({{"target", "fx"}, {"fx", fx}, {"fx_hash", voice["fx_hash"]}}));
    CHECK_FALSE(same["changed"].asBool());
}

TEST_CASE("music instruments: a keyboard control survives a relabel in either merge direction") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    auto fx = made["fx"];
    const auto connect = [&] {
        k.run(
            "env.add",
            Value::object({{"fx", fx},
                           {"param", "output_gain"},
                           {"points", json::Array{Value::object({{"beat", 0}, {"value", .14}})}}}));
    };
    const auto change = [&] {
        k.run("music.instrument", revision(k, fx, {replaceText("\"Ring\"", "\"Output gain\"")}));
    };
    k.run("branch.create", Value::object({{"name", "other"}}));
    SUBCASE("revision on main") {
        connect();
        k.run("branch.switch", Value::object({{"name", "main"}}));
        change();
    }
    SUBCASE("revision on the branch") {
        change();
        k.run("branch.switch", Value::object({{"name", "main"}}));
        connect();
    }
    k.run("branch.merge", Value::object({{"from", "other"}}));
    REQUIRE(k.app->head().envelopes.size() == 1);
    CHECK(k.app->head().envelopes.begin()->value->target.param == "output_gain");
    CHECK(currentSettings(k, fx)["params"]["output_gain_2"].asDouble() == doctest::Approx(.25));
}

TEST_CASE("music instruments: a turn protects its knob in either merge direction") {
    if (!fs::exists(kPlayer)) return;
    for (const bool reviseFirst : {false, true}) {
        CAPTURE(reviseFirst);
        Keys k;
        auto args = k.keys();
        args["source"] =
            "local g=knob('Colour',.25,0,1)\n"
            "local v=instrument('Glass',sine(pitch)*decay(g))\nplay(v,0,60,.5)";
        auto made = k.run("music.instrument", args);
        const auto fx = made["fx"];
        const auto owner = Value::object({{"item", made["item"]}, {"knobs", true}});
        auto list = k.run("midi.notes", owner);
        REQUIRE(list["knobs"].size() == 1);
        CHECK(list["turn_fx"] == fx);
        auto& knob = list["knobs"].asArray()[0];
        CHECK(knob.find("fx")->asString() == fx.asString());
        CHECK(knob.find("base")->asDouble() == .25);
        auto set = [&] {
            k.run("midi.edit",
                  Value::object({{"item", made["item"]},
                                 {"ops", json::Array{Value::object({{"op", "turn"},
                                                                    {"knob", *knob.find("knob")},
                                                                    {"notes", json::Array{0}},
                                                                    {"amount", .6}})}}}));
        };
        auto rename = [&] { return revision(k, fx, {replaceText("\"Colour\"", "\"Colour!\"")}); };
        auto change = [&] { k.run("music.instrument", rename()); };
        k.run("branch.create", Value::object({{"name", "other"}}));
        if (reviseFirst)
            change();
        else
            set();
        k.run("branch.switch", Value::object({{"name", "main"}}));
        if (reviseFirst)
            set();
        else
            change();
        const auto version = k.app->head().version;
        auto merge = Value::object({{"from", "other"}});
        CHECK(requireError(k.call("branch.merge", merge)).code == "branch.conflict");
        CHECK(k.app->head().version == version);
        if (!reviseFirst) {
            k.run("history.undo");
            k.run("music.instrument", revision(k, fx, {replaceText("sine(", "triangle(")}));
            CHECK_FALSE(k.run("branch.merge", merge)["fast_forward"].asBool());
        }
        auto row = k.run("midi.notes", owner);
        REQUIRE(row["notes"].asArray()[0]["turns"].size() == 1);
        CHECK(row["notes"].asArray()[0]["turns"].asArray()[0]["amount"] == .6);
        CHECK(requireError(k.call("music.instrument", rename())).code == "music.connected");
        CHECK(requireError(k.call("music.instrument",
                                  revision(k, fx, {replaceText("0.25, 0, 1", "0.25, 0, 2")})))
                  .code == "music.connected");
        k.run("music.instrument", revision(k, fx, {replaceText("0.25, 0, 1", "0.35, 0, 1")}));
        auto after = k.run("midi.notes", owner);
        CHECK(after["knobs"].asArray()[0]["base"].asDouble() == doctest::Approx(.35));
        CHECK(after["notes"] == row["notes"]);
        k.run("midi.edit",
              Value::object(
                  {{"item", made["item"]},
                   {"ops", json::Array{Value::object(
                               {{"op", "turn"}, {"notes", json::Array{0}}, {"clear", true}})}}}));
        change();
    }
}
}  // namespace

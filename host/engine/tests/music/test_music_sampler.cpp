// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Instruments that play a recording: kits, key maps and the recording they are bound to.
#include "music/music_keys.h"

namespace {
using namespace music_keys;

TEST_CASE("music instruments: mapped pads keep their slices, levels and tails on the piano roll") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Keys k;
    const auto input = recordSlices(k);
    auto score = k.run(
        "music.write",
        Value::object({{"source", kKit}, {"input", input}, {"length", 2}, {"new_track", true}}));
    const auto written = k.mix("score");
    k.run("track.set", Value::object({{"track", score["track"]}, {"mute", true}}));
    const auto before = k.app->head().version;
    auto made =
        k.run("music.instrument",
              Value::object({{"item", score["item"]}, {"target", "track"}, {"copy_notes", true}}));
    CHECK(k.app->head().version == before + 1);
    CHECK(made["mapped_keys"] == Value(json::Array{36, 38, 40}));
    const auto recording =
        requireValue(audio::readAudio(fs::path(made["properties"]["material"].asString())))
            .channels.at(0);

    auto patch = k.run("fx.patch.get", Value::object({{"fx", made["fx"]}}))["patch"]["params"];
    CHECK(patch["output_gain"].asDouble() == doctest::Approx(.6));
    CHECK(patch["voice_limit"].asDouble() == 16);
    CHECK(patch["key_dynamics"] == "level");
    CHECK(patch["articulation"].asDouble() == doctest::Approx(.7));
    const auto item = Value::object({{"item", made["item"]}});
    auto notes = k.run("midi.notes", item)["notes"];
    REQUIRE(notes.size() == 3);
    const int pitches[] = {36, 38, 40}, velocities[] = {127, 32, 127};
    for (int i = 0; i < 3; ++i) {
        CHECK(notes.at(i).find("pitch")->asInt() == pitches[i]);
        CHECK(notes.at(i).find("velocity")->asInt() == velocities[i]);
        CHECK(notes.at(i).find("start")->asDouble() == doctest::Approx(.25 + .5 * i));
        CHECK(notes.at(i).find("length")->asDouble() == doctest::Approx(.1));
    }

    // The score and its copy both follow the recording. Only the middle level
    // differs, by the rounding of .15/.6 to a key velocity.
    const double full = .6 * .7, soft = full * 32 / 127;
    const auto played = k.mix("kit");
    checkHit(written, 6000, 18000, recording, 960, full);
    checkHit(written, 18000, 30000, recording, 13440, .15 * .7 * .8);
    checkHit(written, 30000, 48000, recording, 25440, full * .5);
    const auto outerHits = [&](const std::vector<std::vector<float>>& mix) {
        checkHit(mix, 6000, 18000, recording, 960, full);
        checkHit(mix, 30000, 48000, recording, 25440, full * .5);
    };
    outerHits(played);
    checkHit(played, 18000, 30000, recording, 13440, soft * .8);

    SUBCASE("the device callback and the offline mix are identical") {
        REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false}));
        k.run("transport.play");
        k.backend.run(420);
        const auto latency = k.app->engine()->outputLatency();
        k.app->stopEngine();
        for (int c = 0; c < 2; ++c) {
            const auto& live = k.backend.capture().channels[c];
            REQUIRE(live.size() >= latency + 48000);
            CHECK(std::equal(played[c].begin(), played[c].begin() + 48000, live.begin() + latency));
        }
    }
    SUBCASE("moving a note picks another pad and an unmapped key is silent") {
        const auto move = [&](int semitones) {
            auto op = Value::object(
                {{"op", "move"}, {"notes", json::Array{1}}, {"semitones", semitones}});
            k.run("midi.edit",
                  Value::object({{"item", made["item"]}, {"ops", json::Array{std::move(op)}}}));
        };
        move(2);  // D2 to E2, with E2's slice and trim and the note's own velocity
        auto moved = k.mix("another_pad");
        outerHits(moved);
        checkHit(moved, 18000, 30000, recording, 25440, soft * .5);
        move(-1);  // E flat 2 has no pad
        auto gap = k.mix("no_pad");
        outerHits(gap);
        for (const auto& channel : gap) CHECK(loudest(channel, 15602, 30000) < 1e-6);
        k.run("history.undo");
        CHECK(k.mix("undo_gap") == moved);
        k.run("history.undo");
        CHECK(k.mix("undo_move") == played);
        k.run("history.undo");  // the instrument, its channel and its notes
        CHECK(k.app->head().items.size() == 2);
        CHECK(k.app->head().fx.empty());
        CHECK(fs::is_regular_file(made["path"].asString()));
        for (const auto& channel : k.mix("undo_all")) CHECK(loudest(channel, 0, 48000) == 0);
    }
}

TEST_CASE("music instruments: sparse maps report their keys and every mapped key is checked") {
    Keys k(false);
    const auto input = recordSlices(k);
    const auto make = [&](const std::string& signal, const char* target = "source") {
        return k.call("music.instrument",
                      Value::object({{"source", "instrument('Kit', " + signal + ")"},
                                     {"input", input},
                                     {"target", target}}));
    };
    auto sparse = requireValue(make("sample(by_key({[40]=.53,C2=.02,[38]=.28})+t)*oneshot(.2)"));
    CHECK(sparse["mapped_keys"] == Value(json::Array{36, 38, 40}));
    // With a fallback every key can sound, so there is nothing to restrict.
    auto dense = requireValue(make("sample(by_key({C2=.02,[38]=.28},.53)+t)*oneshot(.2)"));
    CHECK(dense.find("mapped_keys") == nullptr);
    // A key missing from either sparse map cannot sound. A fallback adds no limit.
    auto both = requireValue(
        make("sample(by_key({C2=.02,[38]=.28,[40]=.53})+t)*by_key({[38]=1,[40]=.5,[43]=1})"
             "*by_key({[38]=.9},1)*oneshot(.2)"));
    CHECK(both["mapped_keys"] == Value(json::Array{38, 40}));

    // Only the middle key divides by zero. A probe of A4 or the outer pads misses it.
    const auto before = k.app->head().version;
    for (const char* target : {"source", "library", "track"}) {
        CAPTURE(target);
        CHECK(requireError(make("sine(pitch)/by_key({[36]=1,[38]=0,[40]=1})*oneshot(.2)", target))
                  .code == "music.signal");
    }
    CHECK(k.app->head().version == before);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    auto good =
        requireValue(make("sine(pitch)/by_key({[36]=1,[38]=2,[40]=1})*oneshot(.2)", "library"));
    CHECK(fs::is_regular_file(good["path"].asString()));
}

TEST_CASE("music instruments: notes with a sample offset stay in the score") {
    Keys k;
    const auto input = recordSlices(k);
    const std::string voices = R"lua(
        local kit = instrument("Kit", sample(offset+t)*oneshot(.2))
        local other = instrument("Other", sample(offset+t)*oneshot(.1))
    )lua";
    const auto shifted = voices + "play(kit, .25, 60, .1, {gain=.6, offset=.28})";
    const auto plain = voices + R"lua(
        play(kit, .25, 60, .1, {gain=.6, offset=0})
        play(other, 1.25, 60, .1, {gain=.6, offset=.53})
    )lua";
    auto args = Value::object({{"source", shifted},
                               {"input", input},
                               {"instrument", "Kit"},
                               {"length", 2},
                               {"target", "track"},
                               {"copy_notes", true}});
    const auto before = k.app->head().version;
    CHECK(requireError(k.call("music.instrument", args)).code == "music.offset");
    CHECK(k.app->head().version == before);
    CHECK(k.app->head().items.size() == 1);
    CHECK(k.app->head().fx.empty());
    CHECK_FALSE(fs::exists(k.app->scriptDir()));

    // Without its notes the voice exports, and the phrase's offset is not in it.
    args["copy_notes"] = false;
    args["target"] = "source";
    auto exported = k.run("music.instrument", args);
    args["source"] = plain;
    CHECK(k.run("music.instrument", args) == exported);

    args["target"] = "library";
    auto library = k.run("music.instrument", args);
    const auto recording =
        requireValue(audio::readAudio(fs::path(library["properties"]["material"].asString())))
            .channels.at(0);
    auto score = k.run(
        "music.write",
        Value::object({{"source", shifted}, {"input", input}, {"length", 2}, {"new_track", true}}));
    checkHit(k.mix("offset_score"), 6000, 48000, recording, 13440, .6);
    k.run("track.set", Value::object({{"track", score["track"]}, {"mute", true}}));

    if (!fs::exists(kPlayer)) return;
    // Another voice's offset does not stop this one, which plays from zero.
    args["target"] = "track";
    args["copy_notes"] = true;
    auto made = k.run("music.instrument", args);
    CHECK(made["notes"].asInt() == 1);
    CHECK(made.find("mapped_keys") == nullptr);
    checkHit(k.mix("offset_zero"), 6000, 48000, recording, 0, .6);
}

TEST_CASE("music instruments: the placement and ring of each key are in the patch") {
    const auto source = R"(
        local side = by_key({C2=-1,E2=1})
        local gate = oneshot(by_key({C2=.14,E2=.22}))
        local sound = stereo(sine(220),sine(330)) * gate
        local pads = instrument("Sides",pan(sound,side))
        play(pads, .25, 36, .04, .9)
        play(pads, 1, 40, .04, .9)
    )";
    const bool installed = fs::exists(kPlayer);
    Keys k(installed);
    auto args = Value::object({{"source", source},
                               {"length", 2},
                               {"target", installed ? "track" : "source"},
                               {"copy_notes", installed}});
    const auto result = k.run("music.instrument", args);
    if (!installed) {
        MESSAGE("Compiled the stereo voice without a Script Player");
        return;
    }
    auto sound = k.mix("sides");
    REQUIRE(sound.size() == 2);
    CHECK(loudest(sound.at(0), 8000, 12000) > 1.26);
    CHECK(loudest(sound.at(0), 13000, 48000) < 1e-6);
    CHECK(loudest(sound.at(1), 0, 24000) < 1e-6);
    CHECK(loudest(sound.at(1), 32000, 34000) > 1.26);
    CHECK(loudest(sound.at(1), 35000, 48000) < 1e-6);
    if (auto* warnings = result.find("warnings")) CHECK(warnings->size() == 0);
    k.run("track.set", Value::object({{"track", *result.find("track")}, {"mute", true}}));
    k.run("music.write", Value::object({{"source", source}, {"length", 2}, {"new_track", true}}));
    const auto bounced = k.mix("sides_bounced");
    for (int channel = 0; channel < 2; ++channel) {
        // Compare the body, away from the two different final-sample fades.
        double error = 0;
        const int first = channel ? 24000 : 6000;
        const int last = first + (channel ? 10400 : 6600);
        for (int i = first; i < last; ++i)
            error =
                std::max(error, std::abs(double(bounced[channel][i]) - double(sound[channel][i])));
        CHECK(error < 1e-4);
    }
}

TEST_CASE("music instruments: export a kit, then play the same keys in a clean studio") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    ProcessTempDir folder{"supple-music-travel-"};
    const auto path = folder.path / "carry.instrument";
    const auto play = [](Keys& k, const Value& track) {
        k.run("music.write",
              Value::object({{"track", track},
                             {"source", "note(.25,36,.1) note(.75,38,.1) note(1.25,40,.1)"}}));
    };
    Value file;
    std::string original;
    std::vector<std::vector<float>> reference;
    {
        Keys first;
        const auto input = recordSlices(first);
        auto args = Value::object({{"input", input}, {"source", kKit}, {"target", "track"}});
        auto made = first.run("music.instrument", args);
        original = made["properties"]["material"].asString();
        play(first, made["track"]);
        reference = first.mix("original");
        REQUIRE(loudest(reference[0], 6000, 12000) > .01);
        args["target"] = "file";
        args["path"] = path.string();
        file = first.run("music.instrument", args);
        CHECK(file["plugin"] == made["plugin"]);
    }
    REQUIRE_FALSE(fs::exists(original));
    Keys second(true, "supple-music-second-studio-");
    auto args = Value::object(
        {{"voice_file", path.string()}, {"voice_hash", file["voice_hash"]}, {"target", "track"}});
    const auto before = second.app->head().version;
    auto made = second.run("music.instrument", args);
    CHECK(second.app->head().version == before + 1);
    REQUIRE(fs::remove(path));
    const auto material = made["properties"]["material"].asString();
    CHECK(material != original);
    CHECK(made["plugin"] == file["plugin"]);
    CHECK(made["mapped_keys"] == Value(json::Array{36, 38, 40}));
    CHECK(second.app->head().items.empty());
    play(second, made["track"]);
    CHECK(second.mix("arrived") == reference);
    auto project = Value::object({{"path", (second.dir.path / "unpacked.json").string()}});
    second.run("project.save", project);
    second.run("project.open", project);
    CHECK(second.mix("restored") == reference);
    SUBCASE("the real-time executor uses the installed copy too") {
        REQUIRE(second.app->startEngine(second.backend, {.sampleRate = 48000, .blockSize = 128},
                                        {.anticipative = false}));
        second.run("transport.play");
        second.backend.run(420);
        const auto latency = second.app->engine()->outputLatency();
        second.app->stopEngine();
        for (int c = 0; c < 2; ++c) {
            const auto& live = second.backend.capture().channels[c];
            REQUIRE(live.size() >= latency + 48000);
            CHECK(std::equal(reference[c].begin(), reference[c].begin() + 48000,
                             live.begin() + latency));
        }
    }
    SUBCASE("a missing installed sample is not silently replaced with another") {
        REQUIRE(fs::remove(material));
        second.run("project.open", project);
        auto result = second.run("render.mix", Value::object({{"name", "lost"}, {"end_beat", 2}}));
        const auto lost = requireValue(audio::readAudio(fs::path(result["path"].asString())));
        CHECK(loudest(lost.channels[0], 0, 48000) == 0.);
        INFO(json::writeCompact(result));
        CHECK(result.find("warnings"));
    }
}

TEST_CASE("music instruments: the job writes the recording, and the edit only names it") {
    if (!fs::exists(kPlayer)) return;
    music_fixture::PendingJobs queued(2);
    Keys k(true, "supple-music-staged-", queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    const auto recorded = recordSlices(k);
    const auto path = k.dir.path / "kit.instrument";
    auto args = Value::object({{"source", kKit}, {"input", recorded}, {"job", true}});
    args["target"] = "track";
    const auto track = k.run("music.instrument", args)["job"].asString();
    args["target"] = "file";
    args["path"] = path.string();
    const auto file = k.run("music.instrument", args)["job"].asString();
    hold.finish();
    const auto waiting = [&](const fs::path& folder) {
        std::uintmax_t bytes = 0;
        for (const auto& entry : fs::directory_iterator(folder))
            if (entry.path().extension() == ".tmp") bytes += entry.file_size();
        return bytes;
    };
    CHECK(waiting(k.app->scriptDir()) > 48000);
    CHECK(waiting(k.dir.path) > 48000);
    CHECK_FALSE(fs::exists(path));
    bool cancelled = false;
    SUBCASE("published") {}
    SUBCASE("cancelled") { cancelled = true; }
    if (cancelled)
        for (const auto& job : {track, file}) REQUIRE(k.bus->jobs().cancel(job));
    k.bus->flushJobEvents();
    CHECK(waiting(k.app->scriptDir()) == 0);
    CHECK(waiting(k.dir.path) == 0);
    CHECK(fs::exists(path) == !cancelled);
    auto made = requireValue(k.bus->jobs().status(track));
    REQUIRE(made["status"] == (cancelled ? "cancelled" : "done"));
    if (cancelled) return;
    const fs::path sample = made["result"]["properties"].find("material")->asString();
    CHECK("sha256:" + sample.stem().string().substr(9) == requireValue(sha256File(sample)));
}

TEST_CASE("music instruments: a sampler can supply a recording and a score without the donor") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto recorded = recordSlices(k);
    auto made = k.run("music.instrument",
                      Value::object({{"source", kKit}, {"input", recorded}, {"target", "track"}}));
    k.run("item.remove", Value::object({{"item", recorded}}));
    const fs::path sample = made["properties"]["material"].asString();
    auto args = Value::object({{"fx", made["fx"]}, {"include_source", true}});
    auto info = k.run("music.check", args);
    CHECK(info["input"]["hash"] == requireValue(sha256File(sample)));
    args.asObject().erase("include_source");
    args["new_track"] = true;
    args["source"] = info["source"].asString() + "\nplay(voice,0,36,.5)";
    auto item = k.run("music.write", args);
    const auto take = Value::object({{"item", item["item"]}});
    auto before = k.run("music.get", take)["recipe"];
    CHECK(before["input"]["hash"] == info["input"]["hash"]);
    k.run("fx.remove", Value::object({{"fx", made["fx"]}}));
    REQUIRE(fs::remove(sample));
    k.run("music.write", take);
    CHECK(k.run("music.get", take)["recipe"]["output_hash"] == before["output_hash"]);
}

TEST_CASE("music instruments: refuse another script or a relinked library recording") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto input = recordSlices(k);
    auto install = Value::object({{"source", kKit}, {"input", input}, {"target", "track"}});
    auto made = k.run("music.instrument", install);
    const fs::path script = made["path"].asString();
    const auto origin = script.parent_path() / "voice.lua";
    const fs::path sample = made["properties"]["material"].asString();
    const auto destination = k.dir.path / "kit.instrument";
    auto args =
        Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", destination.string()}});
    SUBCASE("missing origin") { REQUIRE(fs::remove(origin)); }
    SUBCASE("different script") { REQUIRE(writeFileAtomic(script, "// a change")); }
    SUBCASE("another voice") {
        const auto other = "instrument('Kit',sample(t)*oneshot(.1))";
        REQUIRE(writeFileAtomic(origin, other));
        install["target"] = "library";
        auto saved = k.run("music.instrument", install);
        CHECK(saved["editable"] == false);
        CHECK(saved.find("warnings"));
        CHECK(requireValue(readTextFile(origin)) == other);
    }
    SUBCASE("unknown sample") { REQUIRE(writeFileAtomic(sample, "expired")); }
    SUBCASE("missing sample") { REQUIRE(fs::remove(sample)); }
    SUBCASE("symlink to the same bytes") {
        fs::path copy = k.dir.path / "elsewhere.wav";
        fs::rename(sample, copy);
        std::error_code ec;
        fs::create_symlink(copy, sample, ec);
        if (ec) {
            MESSAGE("cannot create symlinks here");
            return;
        }
    }
    SUBCASE("a working patch points to a recording elsewhere") {
        auto outside = k.dir.path / sample.filename();
        fs::copy_file(sample, outside);
        k.run("fx.patch.merge",
              Value::object(
                  {{"fx", made["fx"]},
                   {"patch", Value::object({{"properties",
                                             Value::object({{"material", outside.string()}})}})}}));
    }
    const auto before = k.app->head().version;
    auto error = requireError(k.call("music.instrument", args));
    CHECK(error.path == "/args/fx");
    CHECK_FALSE(error.hint.empty());
    CHECK(k.app->head().version == before);
    CHECK_FALSE(fs::exists(destination));
}

TEST_CASE("music instruments: a directory alias doesn't change the sampler's identity") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made =
        k.run("music.instrument",
              Value::object({{"source", kKit}, {"input", recordSlices(k)}, {"target", "track"}}));
    const fs::path sample = made["properties"]["material"].asString();
    const auto folder = sample.parent_path();
    const auto other = folder / ".." / folder.filename() / sample.filename();
    auto property = Value::object({{"material", other.string()}});
    k.run("fx.patch.merge", Value::object({{"fx", made["fx"]},
                                           {"patch", Value::object({{"properties", property}})}}));
    auto check = k.run("music.check", Value::object({{"fx", made["fx"]}}));
    CHECK(check["input"]["hash"] == requireValue(sha256File(sample)));
}

TEST_CASE("music instruments: repeated strikes revalidate the source, script and recording") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made =
        k.run("music.instrument",
              Value::object({{"source", kKit}, {"input", recordSlices(k)}, {"target", "track"}}));
    auto source = Value::object(
        {{"fx", made["fx"]}, {"key", 36}, {"preview", false}, {"include_audio", false}});
    auto first = k.run("music.preview", source);
    const auto digest = requireValue(sha256File(first["path"].asString()));
    auto second = k.run("music.preview", source);
    CHECK(requireValue(sha256File(second["path"].asString())) == digest);
    const fs::path script = made["path"].asString();
    SUBCASE("the script has changed") { REQUIRE(writeFileAtomic(script, "// edited")); }
    SUBCASE("the source needs a newer generator") {
        const auto path = script.parent_path() / "voice.lua";
        auto contents = requireValue(readTextFile(path));
        const auto index = contents.find("1.0 seed");
        REQUIRE(index != contents.npos);
        contents[index] = '2';
        REQUIRE(writeFileAtomic(path, contents));
        CHECK(requireError(k.call("music.preview", source)).message.find("version") !=
              std::string::npos);
    }
    SUBCASE("someone changed the sample in place") {
        const fs::path sample = made["properties"]["material"].asString();
        const auto initial = fs::last_write_time(sample);
        auto contents = requireValue(readFile(sample));
        contents.back() ^= 1;
        REQUIRE(writeFileAtomic(sample, contents));
        fs::last_write_time(sample, initial + std::chrono::seconds(3));
    }
    CHECK(requireError(k.call("music.preview", source)).path == "/args/fx");
}

TEST_CASE("music instruments: two equivalent zero maps can share a voice definition") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto create = [&](bool swap) {
        const std::string a = swap ? "{C2=0,C3=.3}" : "{C3=.3}";
        const std::string b = swap ? "{C3=1}" : "{C2=0,C3=1}";
        return k.run("music.instrument",
                     Value::object({{"target", "track"},
                                    {"source", "instrument('Cup', sine(pitch*by_key(" + b +
                                                   ")) * by_key(" + a + "))"}}));
    };
    auto a = create(false), b = create(true);
    CHECK(a["plugin"] == b["plugin"]);
    CHECK(a["editable"] == true);
    CHECK(b["editable"] == true);
    CHECK(k.run("music.instrument", Value::object({{"fx", b["fx"]}}))["plugin"] == a["plugin"]);
}

TEST_CASE("music instruments: a new score borrows the installed recording alone") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto tapped = k.run("music.write",
                        Value::object({{"source", "emit(saw(210),0,1)"}, {"new_track", true}}));
    auto instrument = Value::object({{"source", "instrument('Tap',sample(t)*decay(.4))"},
                                     {"target", "track"},
                                     {"input", tapped["item"]}});
    auto made = k.run("music.instrument", instrument);
    const auto fx = made["fx"];
    auto opened = readVoice(k, fx);
    const auto selector = made["sample_input"];
    REQUIRE(selector == opened["input"]["selector"]);
    const auto input = opened["input"]["hash"];
    auto code = Value::object({{"source", "emit(sample(t)*.5,0,1)"}, {"input", selector}});
    CHECK(k.run("music.check", code)["input"]["hash"] == input);
    k.run("fx.param.set",
          Value::object({{"fx", fx}, {"values", Value::object({{"output_gain", .37}})}}));
    CHECK(readVoice(k, fx)["input"]["selector"] == selector);
    CHECK(readVoice(k, fx)["fx_hash"] != opened["fx_hash"]);
    k.run("fx.remove", Value::object({{"fx", fx}}));
    k.run("item.remove", Value::object({{"item", tapped["item"]}}));
    SUBCASE("a published take has its own audio") {
        auto preview = code;
        preview["new_track"] = true;
        preview["mix"] = true;
        preview["preview"] = false;
        preview["include_audio"] = false;
        CHECK(k.run("music.preview", preview)["input"]["hash"] == input);
        code["new_track"] = true;
        auto item = k.run("music.write", code)["item"];
        auto recipe = k.run("music.get", Value::object({{"item", item}}))["recipe"];
        CHECK(recipe["input"]["hash"] == input);
        CHECK(json::writeCanonical(recipe).find("sample:") == std::string::npos);
        REQUIRE(fs::remove(made["properties"]["material"].asString()));
        CHECK(requireError(
                  k.call("music.check",
                         Value::object({{"input", selector}, {"source", "emit(sample(t),0,1)"}})))
                  .code == "music.input");
        k.run("music.write", Value::object({{"item", item}}));
        auto again = k.run("music.get", Value::object({{"item", item}}))["recipe"];
        CHECK(again["output_hash"] == recipe["output_hash"]);
    }
    SUBCASE("the reference accepts no paths, split names or substitute WAVs") {
        const auto version = k.app->head().version;
        const auto ref = selector.asString();
        REQUIRE(ref.size() == 104);
        for (auto bad : {ref.substr(0, 103), std::string(ref).replace(7, 3, "../"),
                         std::string(ref).replace(39, 1, "/"), std::string(ref).replace(40, 1, "A"),
                         std::string(ref).replace(40, 64, std::string(64, '0'))}) {
            code["input"] = bad;
            auto error = requireError(k.call("music.check", code));
            CHECK(error.code == "music.input");
            CHECK(error.path == "/args/input");
        }
        CHECK(k.app->head().version == version);
        const fs::path wav = made["properties"]["material"].asString();
        auto alternate = k.run(
            "music.write", Value::object({{"source", "emit(sine(280),0,1)"}, {"new_track", true}}));
        auto replacement =
            k.run("music.get", Value::object({{"item", alternate["item"]}}))["recipe"];
        REQUIRE(
            fs::copy_file(k.app->mediaDir() /
                              ("music-" + replacement["output_hash"].asString().substr(7) + ".wav"),
                          wav, fs::copy_options::overwrite_existing));
        code["input"] = selector;
        CHECK(requireError(k.call("music.check", code)).code == "music.input");
    }
}
}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A new take of a score keeps what the player did to the sound of the earlier one. Its take FX
// and envelopes are copied by value, as any other copied take's are, so a quiet take can't jump
// to full gain and the two can be edited apart.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "music/music_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/realtime.h"

namespace {
using namespace supple;
using namespace music_fixture;
using model::Id;
using Audio = std::vector<std::vector<float>>;

// Revising only the comment makes a new take of exactly the same material: any difference in a
// mix is then the take's processing.
constexpr const char* kTone = "--\nplay(sine(pitch), 0, 'A4', 1)";
constexpr const char* kNotes = "--\nnote(0, 69, 1.5, 97)";

Value j(const char* text) { return requireValue(json::parse(text)); }
Id id(const std::string& text) {
    const auto parsed = Id::parse(text);
    REQUIRE_MESSAGE(parsed.has_value(), text);
    return *parsed;
}
double peak(const Audio& audio) {
    double out = 0;
    for (const auto& channel : audio)
        for (const float x : channel) out = std::max(out, std::abs(static_cast<double>(x)));
    return out;
}
// `original` as the merge's target knows it.
Id mapped(const Value& merged, Id original) {
    const auto* remapped = merged.find("remapped");
    REQUIRE(remapped);
    const auto* fresh = remapped->find(original.str());
    return fresh ? id(fresh->asString()) : original;
}

// Everything that shapes one take's sound, by value: no object of the project is named, so equal
// processing on two takes compares equal.
struct Processing {
    using Drawing = std::tuple<double, double, std::vector<model::EnvPoint>>;
    struct Lane {
        model::Envelope curve;
        std::vector<Drawing> drawings;
        bool operator==(const Lane&) const = default;
    };
    std::vector<model::FxInstance> fx;
    std::map<std::string, Lane> lanes;  // "take.volume", or "Near.gain" by the FX's label
    bool operator==(const Processing&) const = default;
};

struct ProcessingRig : Rig {
    int mixes = 0;

    // Named apart from run: a JSON literal would convert to either argument type.
    Value ask(const std::string& command, Value args) {
        INFO(command);
        return requireValue(bus->execute({command, std::move(args), origin}));
    }

    // --- scores -----------------------------------------------------------------------------
    std::pair<std::string, Id> write(const char* source, double position = 0) {
        auto made = ask(
            "music.write",
            Value::object(
                {{"track", "tr_1"}, {"position", position}, {"length", 2}, {"source", source}}));
        return {made["item"].asString(), id(made["take"].asString())};
    }
    static Value patch() { return j(R"([{"old":"--","new":"--+"}])"); }
    Value revision(const std::vector<std::string>& items) {
        auto listed = run("music.list");
        auto scores = Value::array();
        for (const auto& item : items)
            for (auto& row : listed["scores"].asArray()) {
                const auto* name = row.find("item");
                if (!name || name->asString() != item) continue;
                auto score = Value::object({{"item", item}, {"expect_hash", row["recipe_hash"]}});
                if (const auto* midi = row.find("midi_hash")) score["expect_midi_hash"] = *midi;
                scores.push_back(std::move(score));
            }
        REQUIRE(scores.size() == items.size());
        return Value::object({{"scores", std::move(scores)}, {"patch", patch()}});
    }
    // Another take of the same material, made by music.write or music.revise.
    Id again(const std::string& item, const std::string& command = "music.write") {
        const Id before = active(item);
        if (command == "music.revise") {
            auto args = revision({item});
            args["dry_run"] = false;
            REQUIRE(ask(command, args)["ready"] == true);
        } else {
            ask(command, Value::object({{"item", item}, {"patch", patch()}}));
        }
        REQUIRE(active(item) != before);
        return active(item);
    }
    Id active(const std::string& item) const {
        const auto* found = app->head().items.find(id(item));
        REQUIRE(found);
        REQUIRE(found->activeTake.has_value());
        return *found->activeTake;
    }

    // --- the player's processing ------------------------------------------------------------
    Id addGain(Id take, const char* label, double db) {
        const auto fx =
            ask("fx.add", Value::object({{"take", take.str()}, {"plugin", "Test Gain"}}))["fx"]
                .asString();
        ask("fx.set", Value::object({{"fx", fx}, {"label", label}}));
        setGain(id(fx), db);
        return id(fx);
    }
    void setGain(Id fx, double db) {
        ask("fx.param.set",
            Value::object({{"fx", fx.str()}, {"values", Value::object({{"gain", db}})}}));
    }
    static Value points(double db) {
        auto out = Value::array();
        for (const double beat : {0., 2.})
            out.push_back(Value::object({{"beat", beat}, {"value", db}}));
        return out;
    }
    Id addLane(Id on, const char* param, double db) {
        const char* key = on.kind == model::Kind::Take ? "take" : "fx";
        return id(
            ask("env.add",
                Value::object({{key, on.str()}, {"param", param}, {"points", points(db)}}))["env"]
                .asString());
    }
    void setLane(Id env, double db) {
        ask("env.points.set", Value::object({{"env", env.str()}, {"points", points(db)}}));
    }
    // Two gains, both automated, one with an automation item. A MIDI take is heard through an
    // instrument of its own, which its volume envelope also needs.
    void addFx(Id take) {
        if (app->head().takes.find(take)->source->kind == model::Kind::Midi)
            ask("fx.add", Value::object({{"take", take.str()}, {"plugin", "Test Sine"}}));
        const Id nearFx = addGain(take, "Near", -2), farFx = addGain(take, "Far", -4);
        const Id lane = addLane(nearFx, "gain", -3);
        addLane(farFx, "gain", -5);
        ask("autoitem.add", Value::object({{"env", lane.str()},
                                           {"position", .5},
                                           {"length", .5},
                                           {"points", j(R"([{"beat":0,"value":-9}])")}}));
    }
    void process(Id take, double volume = -30) {
        addFx(take);
        addLane(take, "volume", volume);
    }

    // --- what the project holds -------------------------------------------------------------
    std::vector<Id> chain(Id take) const {
        const auto* found = app->head().takes.find(take);
        REQUIRE_MESSAGE(found, take.str());
        return found->chain;
    }
    Id fx(Id take, const std::string& label) const {
        for (const Id f : chain(take))
            if (app->head().fx.find(f)->label == label) return f;
        FAIL("no take FX labelled " << label << " on " << take.str());
        return {};
    }
    std::map<std::string, Id> lanes(Id take) const {
        const auto& song = app->head();
        const auto fxs = chain(take);
        std::map<std::string, Id> out;
        for (const auto& e : song.envelopes) {
            const Id on = e.value->target.object;
            if (on == take)
                out["take." + e.value->target.param] = e.id;
            else if (std::find(fxs.begin(), fxs.end(), on) != fxs.end())
                out[song.fx.find(on)->label + "." + e.value->target.param] = e.id;
        }
        return out;
    }
    Id lane(Id take, const std::string& name) const {
        const auto all = lanes(take);
        const auto found = all.find(name);
        REQUIRE_MESSAGE(found != all.end(), name);
        return found->second;
    }
    Processing processing(Id take) const {
        const auto& song = app->head();
        Processing out;
        for (const Id f : chain(take)) out.fx.push_back(*song.fx.find(f));
        for (const auto& [name, env] : lanes(take)) {
            auto& held = out.lanes[name];
            held.curve = *song.envelopes.find(env);
            held.curve.target.object = {};
            for (const auto& drawn : song.autoItems)
                if (drawn.value->envelope == env)
                    held.drawings.emplace_back(drawn.value->position, drawn.value->length,
                                               drawn.value->points);
        }
        return out;
    }
    std::set<Id> objects(Id take) const {
        const auto fxs = chain(take);
        std::set<Id> out(fxs.begin(), fxs.end());
        for (const auto& [name, env] : lanes(take)) out.insert(env);
        return out;
    }
    void checkSeparate(Id a, Id b) const {
        for (const Id object : objects(a))
            CHECK_MESSAGE(!objects(b).contains(object), object.str());
    }
    std::vector<std::size_t> counts() const {
        const auto& s = app->head();
        return {s.items.size(),     s.takes.size(),     s.fx.size(),
                s.envelopes.size(), s.autoItems.size(), s.modulations.size()};
    }
    Audio mix(double start = 0) {
        auto made = ask("render.mix", Value::object({{"name", "mix" + std::to_string(++mixes)},
                                                     {"start_beat", start},
                                                     {"end_beat", start + 2}}));
        return requireValue(audio::readAudio(made["path"].asString())).channels;
    }
    void activate(const std::string& item, Id take) {
        ask("take.activate", Value::object({{"item", item}, {"take", take.str()}}));
    }
};

// The project open on a device the test steps by hand. Every take keeps its FX in the project, but
// only those of the take being heard may stay loaded.
struct LiveRig : ProcessingRig {
    static constexpr std::uint32_t kBlock = 64;
    engine::DummyBackend backend{engine::DummyBackend::Options{
        .mode = engine::DummyBackend::Mode::Manual, .captureFrames = 48000}};
    bool anticipative = false;
    std::set<Id> known;  // every FX seen, so one whose take was undone is still looked for

    ~LiveRig() { app->stopEngine(); }  // before the backend goes

    void start(bool ahead = false) {
        anticipative = ahead;
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock},
                                 {.anticipative = ahead, .workers = 0}));
        REQUIRE(app->transport().play());
        settle();
    }
    // Until the newest plan is the one heard and the main thread has serviced the engine after it.
    // An audio take is first prepared by a worker; that wait ends on its state, not on a clock.
    void settle() {
        while (app->preparingAudio()) {
            app->tick();
            std::this_thread::yield();
        }
        REQUIRE_MESSAGE(app->preparationError().empty(), app->preparationError());
        if (anticipative) REQUIRE(app->engine()->awaitPlan());
        // Rendered ahead, the plan is heard once the 200 ms before it have been played.
        const int cycles = anticipative ? 256 : 4;
        for (int i = 0; i < cycles; ++i) {
            if (anticipative) REQUIRE(app->engine()->awaitRendered(4096));
            backend.run(1);
            app->tick();
        }
    }
    // The loudest sample played since `cycle`.
    double peakSince(std::int64_t cycle) const {
        const auto from = static_cast<std::size_t>(cycle * kBlock);
        const auto to = static_cast<std::size_t>(backend.cycles() * kBlock);
        double out = 0;
        for (const auto& channel : backend.capture().channels) {
            REQUIRE(channel.size() >= to);
            for (std::size_t n = from; n < to; ++n)
                out = std::max(out, std::abs(static_cast<double>(channel[n])));
        }
        return out;
    }
    std::set<Id> loaded() {
        for (const auto& fx : app->head().fx) known.insert(fx.id);
        std::set<Id> out;
        for (const Id fx : known)
            if (app->instanceOf(fx)) out.insert(fx);
        return out;
    }
    std::set<Id> chains(const std::vector<Id>& takes) const {
        std::set<Id> out;
        for (const Id take : takes)
            for (const Id fx : chain(take)) out.insert(fx);
        return out;
    }
    // The gain the running plug-in has, in its own (normalized) range.
    double liveGain(Id take) const {
        auto* instance = app->instanceOf(fx(take, "Near"));
        REQUIRE(instance);
        return requireValue(instance->paramValue(0));
    }
};

TEST_CASE("music processing: a take at -30 dB stays there when its score is revised") {
    for (const char* source : {kTone, kNotes})
        for (const std::string command : {"music.write", "music.revise"}) {
            CAPTURE(source);
            CAPTURE(command);
            ProcessingRig r;
            const auto [item, first] = r.write(source);
            r.addFx(first);
            const auto loud = peak(r.mix());
            REQUIRE(loud > .01);
            r.addLane(first, "volume", -30);
            const auto quiet = r.mix();
            REQUIRE(peak(quiet) / loud == doctest::Approx(std::pow(10., -1.5)).epsilon(.01));
            const auto processed = r.processing(first);
            REQUIRE(processed.lanes.size() == 3);
            const auto before = r.counts();
            const auto version = r.app->head().version;

            const auto second = r.again(item, command);
            CHECK(r.mix() == quiet);
            CHECK(r.processing(second) == processed);
            CHECK(r.processing(first) == processed);
            r.checkSeparate(first, second);
            const auto after = r.counts();
            const auto copied = r.objects(second);

            // The take and its processing are one step.
            r.run("history.undo");
            CHECK(r.app->head().version == version);
            CHECK(r.active(item) == first);
            CHECK(r.counts() == before);
            CHECK(r.processing(first) == processed);
            CHECK(r.mix() == quiet);
            r.run("history.redo");
            CHECK(r.active(item) == second);
            CHECK(r.counts() == after);
            CHECK(r.objects(second) == copied);
            CHECK(r.processing(second) == processed);
            CHECK(r.mix() == quiet);
        }
}

TEST_CASE("music processing: the two takes are edited apart, and the active one is continued") {
    for (const char* source : {kTone, kNotes}) {
        CAPTURE(source);
        ProcessingRig r;
        const auto [item, first] = r.write(source);
        r.process(first);
        const auto original = r.processing(first);
        const auto quiet = r.mix();
        const auto second = r.again(item);

        r.setLane(r.lane(second, "take.volume"), -6);
        r.setLane(r.lane(second, "Near.gain"), -1);
        r.setGain(r.fx(second, "Far"), -12);
        r.ask("env.remove", Value::object({{"env", r.lane(second, "Far.gain").str()}}));
        CHECK(r.processing(first) == original);
        const auto edited = r.processing(second);
        CHECK_FALSE(edited == original);
        const auto louder = r.mix();
        CHECK(peak(louder) > peak(quiet) * 2);

        // Nor does the later take follow the earlier one.
        r.activate(item, first);
        CHECK(r.mix() == quiet);
        r.setLane(r.lane(first, "take.volume"), -20);
        r.ask("fx.remove", Value::object({{"fx", r.fx(first, "Near").str()}}));
        const auto reduced = r.processing(first);
        CHECK(r.processing(second) == edited);

        // The next take comes from the one being heard, not from the newest.
        const auto third = r.again(item);
        CHECK(r.processing(third) == reduced);
        r.activate(item, second);
        CHECK(r.mix() == louder);
        CHECK(r.processing(r.again(item)) == edited);
        CHECK(r.mix() == louder);
    }
}

TEST_CASE("music processing: a preview in the mix has the take's processing and publishes none") {
    for (const char* source : {kTone, kNotes}) {
        CAPTURE(source);
        ProcessingRig r;
        const auto [item, first] = r.write(source);
        r.process(first);
        const auto quiet = r.mix();
        const auto original = r.processing(first);
        const auto before = r.counts();
        const auto version = r.app->head().version;

        auto heard = r.ask("music.preview", Value::object({{"item", item},
                                                           {"patch", ProcessingRig::patch()},
                                                           {"mix", true},
                                                           {"preview", false},
                                                           {"include_audio", false}}));
        CHECK(requireValue(audio::readAudio(heard["path"].asString())).channels == quiet);
        CHECK(r.app->head().version == version);
        CHECK(r.counts() == before);
        CHECK(r.active(item) == first);
        CHECK(r.processing(first) == original);
    }
}

TEST_CASE("music processing: scores revised together each keep their own") {
    ProcessingRig r;
    const auto [tone, toneTake] = r.write(kTone);
    const auto [keys, keysTake] = r.write(kNotes, 4);
    r.process(toneTake, -30);
    r.process(keysTake, -12);
    const auto onTone = r.processing(toneTake), onKeys = r.processing(keysTake);
    REQUIRE_FALSE(onTone == onKeys);
    const auto first = r.mix(0), second = r.mix(4);
    const auto before = r.counts();

    auto args = r.revision({keys, tone});
    CHECK(r.ask("music.revise", args)["ready"] == true);
    CHECK(r.counts() == before);  // a dry run
    args["dry_run"] = false;
    CHECK(r.ask("music.revise", args)["written"] == 2);
    REQUIRE(r.active(tone) != toneTake);
    REQUIRE(r.active(keys) != keysTake);
    CHECK(r.processing(r.active(tone)) == onTone);
    CHECK(r.processing(r.active(keys)) == onKeys);
    CHECK(r.processing(toneTake) == onTone);
    CHECK(r.processing(keysTake) == onKeys);
    r.checkSeparate(r.active(tone), toneTake);
    r.checkSeparate(r.active(keys), keysTake);
    CHECK(r.mix(0) == first);
    CHECK(r.mix(4) == second);
    r.run("history.undo");
    CHECK(r.counts() == before);
    CHECK(r.active(tone) == toneTake);
    CHECK(r.active(keys) == keysTake);
}

TEST_CASE("music processing: a modulated take FX keeps its route") {
    ProcessingRig r;
    const auto [item, first] = r.write(kTone);
    const auto gain = r.addGain(first, "Near", -6);
    r.ask("modulate",
          Value::object({{"target", Value::object({{"fx", gain.str()}, {"param", "gain"}})},
                         {"source", "lfo"},
                         {"depth", .2}}));
    REQUIRE(r.app->head().modulations.size() == 1);
    const Id route = r.app->head().modulations.begin()->id;
    auto expected = *r.app->head().modulations.find(route);
    const auto second = r.again(item);

    const auto& routes = r.app->head().modulations;
    REQUIRE(routes.size() == 2);
    CHECK(*routes.find(route) == expected);
    expected.target.object = r.fx(second, "Near");
    for (const auto& e : routes)
        if (e.id != route) CHECK(*e.value == expected);
}

TEST_CASE("music processing: edits to the copies follow them through a merge") {
    for (const std::string command : {"music.write", "music.revise"}) {
        CAPTURE(command);
        ProcessingRig r;
        const auto [item, first] = r.write(kTone);
        r.process(first);
        const auto original = r.processing(first);

        r.run("branch.create", R"({"name":"variation"})");
        const auto second = r.again(item, command);
        const auto farFx = r.fx(second, "Far");
        const auto volume = r.lane(second, "take.volume"), nearFx = r.lane(second, "Near.gain");
        r.setGain(farFx, -12);
        r.setLane(volume, -18);
        r.setLane(nearFx, -1);
        const auto onBranch = r.processing(second);
        const auto sound = r.mix();

        // Main uses the same ids for FX and envelopes of its own. The track is muted so that the
        // two mixes can be compared.
        r.run("branch.switch", R"({"name":"main"})");
        r.run("track.add", R"({"name":"Other"})");
        r.run("track.set", R"({"track":"tr_2","mute":true})");
        std::map<Id, model::FxInstance> otherFx;
        std::map<Id, model::Envelope> otherLanes;
        for (std::size_t i = 0; i < onBranch.lanes.size(); ++i) {
            const auto fx =
                id(r.run("fx.add", R"({"track":"tr_2","plugin":"Test Gain"})")["fx"].asString());
            const auto env = r.addLane(fx, "gain", -7);
            otherFx[fx] = *r.app->head().fx.find(fx);
            otherLanes[env] = *r.app->head().envelopes.find(env);
        }
        REQUIRE(otherFx.contains(farFx));
        REQUIRE(otherLanes.contains(volume));
        REQUIRE(otherLanes.contains(nearFx));

        const auto merged = r.run("branch.merge", R"({"from":"variation"})");
        const auto arrived = mapped(merged, second);
        CHECK(r.active(item) == arrived);
        CHECK(mapped(merged, farFx) == r.fx(arrived, "Far"));
        CHECK(mapped(merged, volume) == r.lane(arrived, "take.volume"));
        CHECK(mapped(merged, nearFx) == r.lane(arrived, "Near.gain"));
        CHECK(r.processing(arrived) == onBranch);
        CHECK(r.processing(first) == original);
        r.checkSeparate(first, arrived);
        for (const auto& [fx, held] : otherFx) CHECK(*r.app->head().fx.find(fx) == held);
        for (const auto& [env, held] : otherLanes)
            CHECK(*r.app->head().envelopes.find(env) == held);
        CHECK(r.mix() == sound);
    }
}

// The merge makes the take again from what main holds. If main has since changed what there is to
// copy, the branch's ids could pair up with other objects, and its edits land on the wrong knob.
// It stops where the branch has edited a copy of what main removed. Else the take arrives intact,
// with a copy of what main has added.
TEST_CASE("music processing: a merge never moves an edit to another FX or envelope") {
    for (const std::string change : {"reordered", "replaced FX", "added FX", "removed FX",
                                     "replaced envelope", "removed envelope"}) {
        CAPTURE(change);
        ProcessingRig r;
        const auto [item, first] = r.write(kTone);
        r.process(first);

        r.run("branch.create", R"({"name":"variation"})");
        const auto second = r.again(item);
        r.setGain(r.fx(second, "Near"), -11);
        r.setLane(r.lane(second, "take.volume"), -18);
        r.setLane(r.lane(second, "Far.gain"), -1);
        std::map<Id, model::FxInstance> fxs;
        std::map<Id, model::Envelope> curves;
        for (const Id fx : r.chain(second)) fxs[fx] = *r.app->head().fx.find(fx);
        for (const auto& [name, env] : r.lanes(second))
            curves[env] = *r.app->head().envelopes.find(env);

        r.run("branch.switch", R"({"name":"main"})");
        const auto nearFx = r.fx(first, "Near"), farFx = r.fx(first, "Far");
        if (change == "reordered") {
            r.ask("fx.move", Value::object({{"fx", farFx.str()}, {"index", 0}}));
        } else if (change == "replaced FX") {  // as many FX and envelopes as before
            r.ask("fx.remove", Value::object({{"fx", farFx.str()}}));
            r.addLane(r.addGain(first, "Third", -8), "gain", -8);
        } else if (change == "added FX") {
            r.addGain(first, "Third", -8);
        } else if (change == "removed FX") {
            r.ask("fx.remove", Value::object({{"fx", nearFx.str()}}));
        } else {
            r.ask("env.remove", Value::object({{"env", r.lane(first, "take.volume").str()}}));
            if (change == "replaced envelope") r.addLane(first, "pan", 20);
        }
        const auto onMain = r.processing(first);
        const auto before = r.counts();
        const auto version = r.app->head().version;

        const auto merged = r.call("branch.merge", R"({"from":"variation"})");
        CHECK(r.processing(first) == onMain);
        CHECK(static_cast<bool>(merged) == (change == "reordered" || change == "added FX"));
        if (!merged) {
            CHECK(merged.error().code == "branch.conflict");
            CHECK(r.app->head().version == version);
            CHECK(r.counts() == before);
            CHECK(r.active(item) == first);
            continue;
        }
        const auto& song = r.app->head();
        const auto arrived = mapped(*merged, second);
        CHECK(r.active(item) == arrived);
        CHECK(r.chain(arrived).size() == r.chain(first).size());
        r.checkSeparate(first, arrived);
        for (const auto& [fx, held] : fxs) {
            CAPTURE(held.label);
            const auto now = mapped(*merged, fx);
            const auto chain = r.chain(arrived);
            CHECK(std::find(chain.begin(), chain.end(), now) != chain.end());
            const auto* found = song.fx.find(now);
            REQUIRE(found);
            CHECK(*found == held);
        }
        for (const auto& [env, held] : curves) {
            CAPTURE(held.target.param);
            auto expected = held;
            expected.target.object = mapped(*merged, held.target.object);
            const auto* found = song.envelopes.find(mapped(*merged, env));
            REQUIRE(found);
            CHECK(*found == expected);
        }
    }
}

TEST_CASE("music processing: an output type change cannot quietly discard a player's effect") {
    for (const bool fromMidi : {true, false}) {
        ProcessingRig r;
        const auto [item, take] = r.write(fromMidi ? kNotes : kTone);
        auto args = Value::object({{"item", item}, {"source", fromMidi ? kTone : kNotes}});
        r.ask("music.write", args);
        CHECK(r.active(item) != take);
        r.run("history.undo");
        REQUIRE(r.active(item) == take);
        r.addFx(take);
        const auto version = r.app->head().version;
        CHECK(requireError(r.call("music.write", json::writeCompact(args))).code == "music.kind");
        args["mix"] = true;
        CHECK(requireError(r.call("music.preview", json::writeCompact(args))).code == "music.kind");
        CHECK(r.app->head().version == version);
    }
}

TEST_CASE("music processing: rewriting a playing score leaves one take's FX loaded") {
    struct Case {
        bool notes;
        bool ahead;
        int rewrites;
    };
    for (const auto& c : {Case{false, false, 6}, Case{true, false, 6}, Case{false, true, 2}}) {
        CAPTURE(c.notes);
        CAPTURE(c.ahead);
        const char* source = c.notes ? kNotes : kTone;
        LiveRig r;
        const auto [item, first] = r.write(source);
        // What else plays must stay as it is: another score's FX and the track's own.
        const auto [other, otherTake] = r.write(source, 4);
        r.addGain(otherTake, "Near", -3);
        const auto onTrack =
            id(r.run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})")["fx"].asString());
        if (c.notes)
            r.ask("fx.add", Value::object({{"take", first.str()}, {"plugin", "Test Sine"}}));
        r.addGain(first, "Near", -1);
        r.start(c.ahead);
        auto* const otherInstance = r.app->instanceOf(r.fx(otherTake, "Near"));
        auto* const trackInstance = r.app->instanceOf(onTrack);
        REQUIRE(otherInstance);
        REQUIRE(trackInstance);

        std::vector<Id> takes{first};
        std::vector<Processing> held{r.processing(first)};
        for (int i = 1; i <= c.rewrites; ++i) {
            CAPTURE(i);
            const auto cycle = r.backend.cycles();
            const auto take = r.again(item);
            // Each take gets a gain of its own.
            r.setGain(r.fx(take, "Near"), -1 - i);
            takes.push_back(take);
            held.push_back(r.processing(take));
            r.settle();

            auto expected = r.chains({take, otherTake});
            expected.insert(onTrack);
            CHECK(r.loaded() == expected);
            CHECK(r.app->instanceOf(r.fx(otherTake, "Near")) == otherInstance);
            CHECK(r.app->instanceOf(onTrack) == trackInstance);
            CHECK(r.app->engine()->transport().playing);
            // The half-second tone is still sounding in the callback's few blocks.
            if (!c.notes && !c.ahead) CHECK(r.peakSince(cycle) > .001);
        }
        // The project keeps all of them.
        for (std::size_t i = 0; i < takes.size(); ++i) CHECK(r.processing(takes[i]) == held[i]);
        CHECK(r.app->engine()->processErrors() == 0);
    }
}

TEST_CASE("music processing: a take's FX are loaded again with their own values") {
    LiveRig r;
    const auto written = r.write(kTone);
    const auto& item = written.first;
    const Id first = written.second;
    r.addGain(first, "Near", -3);
    r.start();
    const auto firstGain = r.liveGain(first);
    const auto second = r.again(item);
    r.settle();
    const auto copiedGain = r.liveGain(second);
    CHECK(copiedGain == firstGain);
    r.setGain(r.fx(second, "Near"), -12);
    r.settle();
    const auto secondGain = r.liveGain(second);
    REQUIRE(secondGain != firstGain);

    const auto only = [&](Id take, double gain) {
        CAPTURE(take.str());
        r.settle();
        CHECK(r.active(item) == take);
        CHECK(r.loaded() == r.chains({take}));
        CHECK(r.liveGain(take) == gain);
    };
    r.activate(item, first);
    only(first, firstGain);
    r.activate(item, second);
    only(second, secondGain);
    // Back over both switches, the edit and the take itself, then forward again.
    r.run("history.undo");
    only(first, firstGain);
    r.run("history.undo");
    only(second, secondGain);
    r.run("history.undo");
    only(second, copiedGain);
    r.run("history.undo");
    only(first, firstGain);
    r.run("history.redo");
    only(second, copiedGain);
    r.run("history.redo");
    only(second, secondGain);

    // An edit to the take that isn't heard waits in the project and loads nothing.
    r.setGain(r.fx(first, "Near"), -20);
    only(second, secondGain);
    r.activate(item, first);
    r.settle();
    const auto edited = r.liveGain(first);
    CHECK(edited < secondGain);
    only(first, edited);
}

TEST_CASE("music processing: a score rewritten while muted returns with one take's FX") {
    LiveRig r;
    const auto [item, first] = r.write(kTone);
    r.addGain(first, "Near", -3);
    r.start();
    const auto gain = r.liveGain(first);
    r.ask("item.set", Value::object({{"item", item}, {"mute", true}}));
    r.settle();
    const auto second = r.again(item);
    r.settle();
    // Whether a muted take's own FX stay loaded is the engine's choice.
    CHECK_FALSE(r.app->instanceOf(r.fx(first, "Near")));
    r.ask("item.set", Value::object({{"item", item}, {"mute", false}}));
    r.settle();
    CHECK(r.loaded() == r.chains({second}));
    CHECK(r.liveGain(second) == gain);
}

// A sampler's file or an editor's change can be known to the running plug-in alone until a save
// captures it. Unloading the take must not lose it.
TEST_CASE("music processing: a take's FX keeps state only the plug-in knew when it is unloaded") {
    LiveRig r;
    const auto [item, first] = r.write(kTone);
    const auto fx = id(
        r.ask("fx.add",
              Value::object({{"take", first.str()}, {"plugin", "com.suppleaudio.test.edge"}}))["fx"]
            .asString());
    r.start();
    const std::vector<std::uint8_t> changed{0, 9, 0, 0};
    auto* instance = r.app->instanceOf(fx);
    REQUIRE(instance);
    REQUIRE(instance->loadState(changed));
    SUBCASE("continue the take") {
        const auto second = r.again(item, "music.revise");
        r.settle();
        CHECK_FALSE(r.app->instanceOf(fx));
        auto copied = r.chain(second).front();
        REQUIRE(r.app->instanceOf(copied));
        CHECK(requireValue(r.app->instanceOf(copied)->saveState()) == changed);
        REQUIRE(r.app->head().fx.find(copied)->state);
        SUBCASE("rewrite before a reactivated take can load") {
            SUBCASE("while preparing audio") {}
            SUBCASE("with the engine stopped") { r.app->stopEngine(); }
            r.activate(item, first);
            const auto third = r.again(item, "music.write");
            const auto* saved = r.app->head().fx.find(r.chain(third).front());
            REQUIRE(saved->state);
            CHECK(r.app->head().blobs.at(*saved->state)->data == changed);
        }
        SUBCASE("freeze keeps the settings of active and inactive takes") {
            r.app->stopEngine();
            SUBCASE("freeze with the first take inactive") {}
            SUBCASE("freeze the first take before it reloads") { r.activate(item, first); }
            r.ask("track.freeze", Value::object({{"track", "tr_1"}}));
            const auto path = (r.dir.path / "frozen.json").string();
            r.ask("project.save", Value::object({{"path", path}, {"history", true}}));
            r.ask("project.open", Value::object({{"path", path}}));
            r.ask("track.unfreeze", Value::object({{"track", "tr_1"}}));
            const auto* saved = r.app->head().fx.find(fx);
            REQUIRE(saved->state);
            CHECK(r.app->head().blobs.at(*saved->state)->data == changed);
        }
        SUBCASE("reactivate") {
            SUBCASE("switch straight back") {}
            SUBCASE("save and reopen while the old take is inactive") {
                r.app->stopEngine();
                const auto path = (r.dir.path / "shelved.json").string();
                r.ask("project.save", Value::object({{"path", path}, {"history", true}}));
                r.ask("project.open", Value::object({{"path", path}}));
                r.start();
            }
            r.activate(item, first);
            r.settle();
            instance = r.app->instanceOf(fx);
            REQUIRE(instance);
            CHECK(requireValue(instance->saveState()) == changed);
        }
    }
    SUBCASE("a failed state capture blocks a copy and leaves the original available") {
        REQUIRE(instance->loadState(std::vector<std::uint8_t>{7, 9, 0, 0}));
        REQUIRE_FALSE(instance->saveState());
        const auto before = r.app->head().version;
        for (const std::string command : {"music.write", "music.preview", "track.freeze"}) {
            auto args = Value::object({{"item", item}, {"patch", r.patch()}});
            if (command == "track.freeze") args = Value::object({{"track", "tr_1"}});
            if (command == "music.preview") args["mix"] = true;
            const auto result = r.bus->execute({command, args, origin});
            REQUIRE_FALSE(result);
            CHECK(result.error().code == "fx.state");
            CHECK_FALSE(result.error().hint.empty());
            CHECK(r.app->head().version == before);
        }
        // A plain take switch must still work. It cannot throw this instance away.
        const auto other =
            r.ask("take.add", Value::object({{"item", item}, {"from", first.str()}}));
        r.activate(item, id(other.find("id")->asString()));
        r.settle();
        CHECK(r.app->instanceOf(fx) == instance);
        r.activate(item, first);
        r.settle();
        REQUIRE(r.app->instanceOf(fx) == instance);
        CHECK_FALSE(instance->saveState());
        REQUIRE(instance->loadState(changed));
    }
}

}  // namespace

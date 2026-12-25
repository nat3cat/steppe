// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/model/schemas.h>
#include <supple/model/session_edits.h>
#include <supple/test/result.h>
using namespace supple;
using namespace supple::model;

namespace {
struct Draft {
    EditTxn t{Session::create(), 1};

    Id track(StripType type = StripType::Channel) {
        Track track;
        track.type = type;
        track.parent = kMaster;
        const Id id = t.create(track);
        t.modify<Track>(kMaster, [&](Track& master) { master.children.push_back(id); });
        return id;
    }
    Id item(Id track, std::optional<Id> source = {}) {
        Take take;
        take.source = source;
        const Id made = t.create(take);
        Item item;
        item.track = track;
        item.length = 4;
        item.takes = {made};
        item.activeTake = made;
        return t.create(item);
    }
    Id takeOf(Id item) { return *t.get<Item>(item)->activeTake; }
    Id fx(const FxChain& chain) {
        const Id id = t.create(FxInstance{});
        REQUIRE(insertFx(t, chain, id));
        return id;
    }
    Id envelope(Id object, std::string param = "volume") {
        Envelope env;
        env.target = {object, std::move(param)};
        const Id id = t.create(env);
        AutomationItem drawn;
        drawn.envelope = id;
        drawn.length = 1;
        t.create(drawn);
        return id;
    }
    Id midi(bool pooled = false) {
        MidiSource source;
        source.pooled = pooled;
        return t.create(source);
    }
};
}  // namespace

TEST_CASE("an object leaves with the envelopes on it and the routes that key it") {
    Draft d;
    const Id channel = d.track(), buss = d.track(StripType::Buss);
    const Id fx = d.fx({buss});
    Route key;
    key.from.track = channel;
    key.to.fx = fx;
    const Id route = d.t.create(key);
    d.envelope(fx, "gain");
    d.envelope(route);
    const Id kept = d.envelope(channel);
    removeFx(d.t, fx);
    CHECK(d.t.get<Track>(buss)->chain.empty());
    CHECK(d.t.all<Route>().empty());
    REQUIRE(d.t.all<Envelope>().size() == 1);
    CHECK(d.t.exists<Envelope>(kept));
    CHECK(d.t.all<AutomationItem>().size() == 1);
}

TEST_CASE("a track takes its items, take FX, unshared MIDI and links away") {
    Draft d;
    const Id gone = d.track(), stays = d.track();
    const Id shared = d.midi(), own = d.midi(), pooled = d.midi(true);
    const Id first = d.item(gone, own);
    d.item(gone, shared);
    d.item(gone, pooled);
    const Id other = d.item(stays, shared);
    d.envelope(d.fx({d.takeOf(first)}), "gain");
    d.envelope(d.takeOf(first), "volume");
    d.fx({gone, true});
    // A warp bundle over both tracks, and a group of three.
    const Id peer = d.takeOf(other);
    for (const Id take : {d.takeOf(first), peer})
        d.t.modify<Take>(take, [&](Take& x) { x.warpPeers = {d.takeOf(first), peer}; });
    TrackGroup group;
    group.members = {gone, stays};
    const Id drums = d.t.create(group);
    Route input;
    input.from.hwChannels = {1};
    input.to.track = gone;
    const Id in = d.t.create(input);
    d.t.modify<Track>(gone, [&](Track& t) { t.record.input = in; });

    removeTrack(d.t, gone);
    CHECK(d.t.all<Item>().size() == 1);
    CHECK(d.t.all<Take>().size() == 1);
    CHECK(d.t.all<FxInstance>().empty());
    CHECK(d.t.all<Envelope>().empty());
    CHECK(d.t.all<Route>().empty());
    CHECK(d.t.exists<MidiSource>(shared));
    CHECK(d.t.exists<MidiSource>(pooled));
    CHECK_FALSE(d.t.exists<MidiSource>(own));
    CHECK(d.t.get<Take>(peer)->warpPeers.empty());
    CHECK(d.t.get<TrackGroup>(drums)->members == std::vector<Id>{stays});
    CHECK(d.t.get<Track>(kMaster)->children == std::vector<Id>{stays});
}

TEST_CASE("a module takes its cables and routes away, and a channel its input") {
    Draft d;
    const Id channel = d.track();
    Rack rack;
    rack.track = channel;
    const Id home = d.t.create(rack);
    RackModule module;
    module.rack = home;
    module.type = kOutModule;
    const Id out = d.t.create(module);
    module.type = "vca";
    const Id vca = d.t.create(module);
    Cable cable;
    cable.from = {vca, "out"};
    cable.to = {out, "in"};
    d.t.create(cable);
    Route route;
    route.from.module = out;
    route.to.track = channel;
    const Id input = d.t.create(route);
    d.t.modify<Track>(channel, [&](Track& t) { t.record.input = input; });
    removeModule(d.t, out);
    CHECK(d.t.all<Cable>().empty());
    CHECK(d.t.all<Route>().empty());
    CHECK_FALSE(d.t.get<Track>(channel)->record.input);
    removeRack(d.t, home);
    CHECK(d.t.all<RackModule>().empty());
    CHECK(d.t.all<Rack>().empty());
}

TEST_CASE("a plug-in goes into the chain asked for, at a place that exists") {
    Draft d;
    const Id track = d.track();
    const Id take = d.takeOf(d.item(track));
    const Id a = d.fx({track}), b = d.fx({track}), c = d.fx({track, true}), e = d.fx({take});
    CHECK(chainOf(d.t, b) == FxChain{track});
    CHECK(chainOf(d.t, c) == FxChain{track, true});
    CHECK(chainOf(d.t, e) == FxChain{take});
    takeOutFx(d.t, b);
    CHECK_FALSE(chainOf(d.t, b));
    CHECK(requireError(insertFx(d.t, {track}, b, 2)).code == "fx.index");
    REQUIRE(insertFx(d.t, {track}, b, 0));
    CHECK(chainFx(d.t, {track}) == std::vector<Id>{b, a});
}

TEST_CASE("only what loops repeat is bounded on a track, never a recording") {
    // Ten minutes of a controller that sends a thousand events a second, over eight beats.
    MidiSource dense;
    dense.sequence.length = 8 * 960;
    for (int i = 0; i < 600'000; ++i)
        dense.sequence.controls.push_back(
            {i * dense.sequence.length / 600'000, midi::ControlKind::CC, 0, 1, i % 128});
    Draft d;
    const Id track = d.track();
    const Id source = d.t.create(dense), empty = d.midi();
    const Id item = d.item(track, source);
    d.t.modify<Item>(item, [](Item& it) { it.length = 8; });
    // Takes that are not heard, and the same recording cut into pieces.
    for (int i = 0; i < 9; ++i) {
        Take take;
        take.source = source;
        const Id made = d.t.create(take);
        d.t.modify<Item>(item, [&](Item& it) { it.takes.push_back(made); });
        d.item(track, source);
    }
    const Session kept = requireValue(d.t.commit());

    const auto looped = [&](double length, std::optional<Id> heard = {}) {
        EditTxn t(kept, 2);
        if (heard)
            t.modify<Take>(kept.items.find(item)->takes[0], [&](Take& x) { x.source = *heard; });
        t.modify<Item>(item, [&](Item& it) {
            it.loop = true;
            it.length = length;
        });
        return t.commit();
    };
    CHECK(looped(8 * 6));  // 3,600,000 more
    const Error refused = requireError(looped(8 * 7));
    CHECK(refused.code == "midi.budget");
    CHECK(refused.path == "/items/" + item.str() + "/length");
    CHECK_FALSE(refused.hint.empty());
    CHECK(looped(8 * 7, empty));  // the dense takes are not the one heard
}

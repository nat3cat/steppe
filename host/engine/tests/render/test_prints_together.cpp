// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What renders of many items read is told in one go. It has to change whenever what one of them
// reads does, and for nothing else.
#include <supple/test/result.h>

#include <algorithm>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "render/heard_alone.h"
#include "render/render_view.h"
#include "supple/model/session.h"
#include "supple/model/session_edits.h"

using namespace supple;
using namespace supple::engine;
using model::EditTxn;
using model::Id;
using model::Kind;

namespace {

struct Song {
    model::Session session = model::Session::create();
    std::vector<PrintedItem> items;  // to print, each with a take of it
    std::map<std::string, Id> named;

    PrintedItem heard(const std::string& track, std::size_t n = 0) const {
        for (const PrintedItem& print : items)
            if (const auto& item = *session.items.find(print.item);
                item.track == named.at(track) && item.activeTake == print.take && n-- == 0)
                return print;
        FAIL("no such item on " << track);
        return {};
    }
};

// Tracks that hear each other in every way there is, with rows of items on them.
Song song() {
    Song song;
    EditTxn t(song.session, 1);
    const auto track = [&](const char* name, Id parent = model::kMaster) {
        model::Track made;
        made.name = name;
        made.parent = parent;
        const Id id = song.named[name] = t.create(std::move(made));
        t.modify<model::Track>(parent, [&](model::Track& p) { p.children.push_back(id); });
        return id;
    };
    const auto file = [&](const char* path, const char* recording = "") {
        model::MediaSource made;
        made.path = made.hash = path;
        made.format = "wav";
        made.sampleRate = 44100;
        made.channels = 1;
        made.frames = 441000;
        made.recording = recording;
        return t.create(std::move(made));
    };
    const auto takeOf = [&](Id source, double offset, double rate, bool stretched) {
        model::Take made;
        made.source = source;
        made.startOffset = offset;
        made.playrate = rate;
        made.preservePitch = stretched;
        return t.create(std::move(made));
    };
    // From second `at` of the file on, where it lies on the track too.
    const auto item = [&](Id on, Id source, double at, double length, double rate = 1,
                          bool stretched = false) {
        model::Item made;
        made.track = on;
        made.position = 2 * at;
        made.length = 2 * length;
        const Id take = takeOf(source, at * rate, rate, stretched);
        made.takes = {take};
        made.activeTake = take;
        const Id id = t.create(std::move(made));
        song.items.push_back({id, take});
        return id;
    };
    const auto effect = [&](Id object) {
        model::FxInstance made;
        made.plugin.id = "com.suppleaudio.test.gain";
        const Id id = t.create(std::move(made));
        const auto add = [&](auto& x) { x.chain.push_back(id); };
        object.kind == Kind::Track ? t.modify<model::Track>(object, add)
                                   : t.modify<model::Take>(object, add);
        return id;
    };
    const auto route = [&](model::RouteEnd from, model::RouteEnd to) {
        model::Route made;
        made.from = std::move(from);
        made.to = std::move(to);
        if (!made.to.fx) made.midi.emplace();
        t.create(std::move(made));
    };
    const auto envelope = [&](Id object, const char* param) {
        model::Envelope made;
        made.target = {object, param};
        made.points = {{0, 0}, {4, 1}};
        return t.create(std::move(made));
    };
    const auto module = [&](Id rack, std::string_view type) {
        model::RackModule made;
        made.rack = rack;
        made.type = type;
        return t.create(std::move(made));
    };
    const auto modulate = [&](Id from, Id object, const char* param) {
        t.create(model::Modulation{{from, "in_1"}, {object, param}, .5});
    };

    // Rows whose items go on into each other: resampled, stretched, and with a very short one.
    const Id noise = file("noise.wav"), other = file("other.wav");
    const Id rows = track("Rows");
    for (const double at : {0., 1., 2.}) item(rows, noise, at, 1);
    item(rows, noise, 4, .0004);
    item(rows, noise, 4.0004, .5);
    const Id last = item(rows, noise, 4.5004, .5);
    t.modify<model::Item>(last, [](model::Item& x) { x.mute = true; });
    const Id stretched = track("Stretched");
    for (const double at : {0., 1., 2.}) item(stretched, noise, at, 1, .8, true);
    const Id takes = item(stretched, other, 5, 1);
    const Id second = takeOf(noise, 3 * .8, .8, true);  // it goes on from the third
    t.modify<model::Item>(takes, [&](model::Item& x) {
        x.takes.push_back(second);
        x.position = 6;
    });
    song.items.push_back({takes, second});
    // Files that were recorded together are stretched together.
    const Id left = file("left.wav", "rec"), right = file("right.wav", "rec");
    const Id one = track("Left"), two = track("Right");
    for (const double at : {0., 2.}) {
        item(one, left, at, 1, .9, true);
        item(two, right, at, 1, .9, true);
    }
    // Notes sent on and on, a key and a master of their own.
    const Id source = track("Source"), bus = track("Middle"), end = track("End"),
             key = track("Key");
    for (const Id on : {source, bus, end, key})
        for (const double at : {0., 3.}) item(on, on == key ? other : noise, at, 1);
    effect(source);
    const Id keyed = effect(end);
    route({.track = source}, {.track = bus});
    route({.track = bus}, {.track = end});
    route({.track = key}, {.fx = keyed});
    model::Track top;
    top.type = model::StripType::Master;
    top.name = "Prints";
    const Id prints = song.named["Prints"] = t.create(std::move(top));
    model::Project project = t.project();
    project.masters.push_back(prints);
    t.setProject(std::move(project));
    const Id child = track("Child", prints);
    item(child, noise, 0, 1);
    item(child, noise, 3, 1);
    item(prints, other, 0, 1);
    item(prints, other, 3, 1);
    // A rack that hears one track's notes and moves another's take.
    const Id home = track("Rack"), notes = track("Notes"), moved = track("Moved");
    item(home, noise, 0, 1);
    item(notes, noise, 0, 1);
    item(notes, noise, 3, 1);
    const Id movedItem = item(moved, noise, 0, 1);
    const Id beside = item(moved, noise, 3, 1);
    const Id rack = t.create(model::Rack{home, ""});
    const Id hears = module(rack, model::kNotesModule), out = module(rack, model::kModOutModule);
    t.modify<model::RackModule>(hears, [&](model::RackModule& m) {
        m.source = notes;
        m.sourceSends = false;
    });
    t.create(model::Cable{{hears, "pitch"}, {out, "in_1"}, 1, {}});
    const auto takeIn = [&](Id id) { return *t.get<model::Item>(id)->activeTake; };
    modulate(out, effect(takeIn(movedItem)), "gain");
    // And one that moves a fader, which no print of that track hears.
    const Id distant = t.create(model::Rack{track("Far"), ""});
    modulate(module(distant, model::kModOutModule), rows, "volume");
    modulate(module(distant, model::kModOutModule), effect(takeIn(beside)), "gain");

    envelope(rows, "volume");
    envelope(bus, "volume");
    envelope(keyed, "gain");
    envelope(takeIn(movedItem), "volume");
    t.create(model::TrackGroup{.name = "Both", .members = {rows, bus}});
    item(track("Alone"), noise, 0, 1);
    song.session = requireValue(t.commit());
    return song;
}

using Edit = std::pair<std::string, std::function<void(EditTxn&)>>;

// Every object of `s`, changed in every way that could matter.
std::vector<Edit> edits(const model::Session& s) {
    std::vector<Edit> out;
    const auto each = [&]<class T>(const model::IdMap<T>& all, const char* what, auto change) {
        for (const auto& e : all)
            out.emplace_back(e.id.str() + " " + what, [id = e.id, change](EditTxn& t) {
                t.modify<T>(id, [&](T& x) { change(x); });
            });
    };
    each(s.items, "position", [](auto& x) { x.position += .25; });
    each(s.items, "length", [](auto& x) { x.length *= .75; });
    each(s.items, "gain", [](auto& x) { x.gainDb -= 3; });
    each(s.items, "mute", [](auto& x) { x.mute = !x.mute; });
    each(s.items, "loop", [](auto& x) { x.loop = true; });
    each(s.items, "fade", [](auto& x) { x.fadeOut.length = .1; });
    each(s.items, "take", [](auto& x) { x.activeTake = x.takes.back(); });
    each(s.takes, "offset", [](auto& x) { x.startOffset += .1; });
    each(s.takes, "rate", [](auto& x) { x.playrate *= 1.1; });
    each(s.takes, "gain", [](auto& x) { x.gainDb -= 3; });
    each(s.media, "hash", [](auto& x) { x.hash += "2"; });
    each(s.fx, "bypass", [](auto& x) { x.bypass = true; });
    each(s.routes, "volume", [](auto& x) { x.volumeDb -= 3; });
    each(s.envelopes, "points", [](auto& x) { x.points.front().value = .5; });
    each(s.modules, "params", [](auto& x) { x.params["x"] = 1; });
    each(s.cables, "end", [](auto& x) { x.from.key = "gate"; });
    each(s.modulations, "depth", [](auto& x) { x.depth = .25; });
    each(s.groups, "name", [](auto& x) { x.name = "Else"; });
    each(s.tempo, "bpm", [](auto& x) { x.bpm = 100; });
    each(s.tracks, "volume", [](auto& x) { x.volumeDb -= 3; });
    each(s.tracks, "mute", [](auto& x) { x.mute = true; });
    each(s.tracks, "name", [](auto& x) { x.name += "2"; });
    each(s.tracks, "phase", [](auto& x) { x.phaseInvert = true; });
    for (const auto& e : s.routes)
        out.emplace_back(e.id.str() + " gone",
                         [id = e.id](EditTxn& t) { t.remove<model::Route>(id); });
    for (const auto& e : s.modulations)
        out.emplace_back(e.id.str() + " gone",
                         [id = e.id](EditTxn& t) { t.remove<model::Modulation>(id); });
    for (const auto& e : s.items)
        out.emplace_back(e.id.str() + " gone",
                         [id = e.id](EditTxn& t) { model::removeItem(t, id); });
    return out;
}

// As item.consolidate has a track.
void takesAlone(EditTxn& t, Id track) {
    for (const Id fx : t.get<model::Track>(track)->chain) t.remove<model::FxInstance>(fx);
    t.modify<model::Track>(track, [](model::Track& x) { x.chain.clear(); });
    t.removeWhere<model::Route>([&](const model::Route& r) { return r.to.track == track; });
}

std::string read(const model::Session& s, const std::vector<PrintedItem>& prints, bool effects) {
    const HeardAlone heard(s, prints);
    return printsFingerprint(
        s, prints, [&](const PrintedItem& p) -> auto& { return heard.spliced(p); },
        effects ? SetUp{} : takesAlone);
}

}  // namespace

TEST_CASE("what many prints read changes with what one of them reads, and with nothing else") {
    const Song made = song();
    const model::Session& s = made.session;
    auto changes = edits(s);
    std::mt19937 random(5);
    for (int round = 0; round < 24; ++round) {
        const bool effects = round % 2 == 0;
        auto order = made.items;
        std::ranges::shuffle(order, random);
        std::vector<PrintedItem> prints;
        std::set<Id> items;
        std::string of;
        const std::size_t count = 2 + random() % 5;
        for (const PrintedItem& p : order) {
            if (prints.size() == count || !items.insert(p.item).second) continue;
            prints.push_back(p);
            of += p.item.str() + "/" + p.take.str() + " ";
        }
        CAPTURE(effects);
        CAPTURE(of);
        const std::string together = read(s, prints, effects);
        std::vector<std::string> alone;
        for (const PrintedItem& p : prints) alone.push_back(read(s, {p}, effects));
        std::ranges::shuffle(changes, random);
        for (std::size_t i = 0; i < 40; ++i) {
            CAPTURE(changes[i].first);
            EditTxn t(s, s.version + 1);
            changes[i].second(t);
            const model::Session now = t.preview();
            if (std::ranges::any_of(
                    prints, [&](const PrintedItem& p) { return !now.items.contains(p.item); }))
                continue;
            bool any = false;
            for (std::size_t p = 0; p < prints.size() && !any; ++p)
                any = read(now, {prints[p]}, effects) != alone[p];
            CHECK((read(now, prints, effects) != together) == any);
        }
    }
}

TEST_CASE("a print reads what is heard in it") {
    const Song made = song();
    const model::Session& s = made.session;
    const auto id = [&](const char* name) { return made.named.at(name); };
    const auto stale = [&](std::vector<PrintedItem> prints, auto edit, bool effects = true) {
        EditTxn t(s, s.version + 1);
        edit(t);
        return read(s, prints, effects) != read(t.preview(), prints, effects);
    };
    const auto moved = [](Id item) {
        return [item](EditTxn& t) {
            t.modify<model::Item>(item, [](model::Item& x) { x.position += .25; });
        };
    };
    const auto turnedDown = [](Id track) {
        return [track](EditTxn& t) {
            t.modify<model::Track>(track, [](model::Track& x) { x.volumeDb -= 3; });
        };
    };
    const auto bypassed = [&](const char* track) {
        return [fx = s.tracks.find(id(track))->chain.front()](EditTxn& t) {
            t.modify<model::FxInstance>(fx, [](model::FxInstance& x) { x.bypass = true; });
        };
    };
    // What it goes on into, and not the one after that.
    const PrintedItem first = made.heard("Rows"), next = made.heard("Rows", 1);
    CHECK(stale({first}, moved(next.item)));
    CHECK_FALSE(stale({first}, moved(made.heard("Rows", 2).item)));
    CHECK_FALSE(stale({first}, turnedDown(id("Rows"))));
    // Its own effect, unless it is only the take that is printed.
    const PrintedItem end = made.heard("End");
    CHECK(stale({end}, bypassed("End")));
    CHECK_FALSE(stale({end}, bypassed("End"), false));
    // What comes from other tracks, printed with them or not.
    const PrintedItem source = made.heard("Source"), prints = made.heard("Prints");
    for (const auto& with : {std::vector{end}, {end, source}, {source, first, end}}) {
        CHECK(stale(with, moved(made.heard("Source", 1).item)));
        CHECK(stale(with, moved(made.heard("Key", 1).item)));
    }
    CHECK_FALSE(stale({source}, moved(made.heard("Source", 1).item)));
    const PrintedItem child = made.heard("Child");
    CHECK_FALSE(stale({child}, turnedDown(id("Child"))));
    CHECK(stale({prints}, turnedDown(id("Child"))));
    CHECK(stale({child, prints}, turnedDown(id("Child"))));
    // The notes that a rack plays, which moves the take.
    const PrintedItem modulated = made.heard("Moved"), notes = made.heard("Notes");
    const Id played = made.heard("Notes", 1).item;
    CHECK(stale({modulated}, moved(played)));
    CHECK(stale({modulated, notes}, moved(played)));
    CHECK_FALSE(stale({notes}, moved(played)));
    CHECK_FALSE(stale({modulated, notes}, turnedDown(id("Notes"))));
    // Where a track goes, or lies, is nothing to its print.
    CHECK_FALSE(stale({first, source}, [](EditTxn& t) {
        t.modify<model::Track>(model::kMaster,
                               [](model::Track& x) { std::ranges::reverse(x.children); });
    }));
}

TEST_CASE("how items meet their neighbours is worked out once for many of them") {
    model::Session s = model::Session::create();
    std::vector<PrintedItem> prints;
    const auto instances = [&] {
        const HeardAlone heard(s, prints);
        std::set<const detail::SplicedTakes*> out;
        for (const PrintedItem& print : prints) out.insert(&heard.spliced(print));
        return out.size();
    };
    EditTxn t(s, 1);
    constexpr int kItems = 50;
    for (int i = 0; i < kItems; ++i) {
        model::Item item;
        item.position = 4 * i;
        item.length = 2;
        item.takes = {t.create(model::Take{})};
        item.activeTake = item.takes.front();
        prints.push_back({t.create(item), *item.activeTake});
    }
    const auto all = [&](auto change) {
        EditTxn edit(s, 2);
        for (const PrintedItem& print : prints)
            edit.modify<model::Item>(print.item, [&](model::Item& x) { change(x); });
        s = edit.preview();
    };
    s = t.preview();
    CHECK(instances() == 1);
    // Those that are muted would meet if they weren't, so they do not share one with a neighbour.
    all([](model::Item& x) { x.mute = true; });
    CHECK(instances() == 1);
    all([](model::Item& x) { x.length = 4; });
    CHECK(instances() == kItems);
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a file says it is a print of (MediaSource::prints).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <string>
#include <vector>

#include "supple/model/freeze.h"
#include "supple/model/item_edits.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::model;

namespace {
constexpr Id kTrack{Kind::Track, 1}, kLoop{Kind::Media, 1}, kPrint{Kind::Media, 2},
    kBeside{Kind::Item, 1}, kPrinted{Kind::Item, 2};

// A loop, and beside it a print of it.
Session song(const std::vector<PrintedAudio>& prints) {
    EditTxn t(Session::create(), 1);
    Track track;
    track.parent = kMaster;
    const Id channel = t.create(track);
    t.modify<Track>(kMaster, [&](Track& master) { master.children.push_back(channel); });
    const Id loop = t.create(MediaSource{"loop.wav", "", "wav", 44100, 1, 22050});
    const Id print = t.create(MediaSource{"print.wav", "", "wav", 48000, 2, 24000});
    t.modify<MediaSource>(print, [&](MediaSource& md) { md.prints = prints; });
    double at = 0;
    for (const Id source : {loop, print}) {
        Take take;
        take.source = source;
        Item item;
        item.track = channel;
        item.position = at++;
        item.length = 1;
        item.takes = {t.create(take)};
        item.activeTake = item.takes.front();
        t.create(item);
    }
    return requireValue(t.commit());
}
PrintedAudio part() {
    PrintedAudio p;
    p.end = p.to = .5;
    p.source = kLoop;
    return p;
}
}  // namespace

TEST_CASE("a print is saved with what it was made of") {
    PrintedAudio first = part(), second = part();
    first.end = first.to = .25;
    second.start = .25;
    second.from = .2499999;
    second.startOffset = .125;
    second.playrate = .8;
    second.preservePitch = false;
    second.pitch = -2;
    second.pitchMode = "";
    second.loop = second.fadesIn = second.fadesOut = true;
    second.gainDb = -7.5;
    second.round = 1.375;
    second.stretchMarkers = {{0, .1, 0}, {.5, .75, .2}};
    const Session s = song({first, second});
    const std::string saved = serializeProject(s);
    const Session again = requireValue(parseProject(saved));
    CHECK(again.media.find(kPrint)->prints == s.media.find(kPrint)->prints);
    CHECK(serializeProject(again) == saved);
    // What is as usual isn't written.
    CHECK(toJson(*song({part()}).media.find(kPrint))["prints"].at(0) ==
          requireValue(
              json::parse(R"({"start": 0, "end": 0.5, "from": 0, "to": 0.5, "source": "md_1"})")));

    // A file from before says nothing of it.
    auto older = projectToJson(song({}));
    older["schema"] = "supple.project/2.34";
    CHECK(json::writeCompact(older).find("prints") == std::string::npos);
    std::vector<schema::Warning> warnings;
    CHECK(requireValue(projectFromJson(older, &warnings)).media.find(kPrint)->prints.empty());
    CHECK(warnings.empty());
}

TEST_CASE("a print of what isn't there is refused") {
    const auto refused = [](const auto& change) {
        auto doc = projectToJson(song({part()}));
        change(doc["sources"]["media"]["md_2"]["prints"].asArray()[0]);
        return requireError(projectFromJson(doc)).path;
    };
    CHECK(refused([](json::Value& p) { p["source"] = "md_9"; }) ==
          "/sources/media/md_2/prints/0/source");
    CHECK(refused([](json::Value& p) { p["end"] = 0; }) == "/sources/media/md_2/prints/0");
    CHECK(refused([](json::Value& p) {
              p["stretch_markers"] = requireValue(json::parse(
                  R"([{"source_pos": 0, "item_pos": 1}, {"source_pos": 1, "item_pos": 0}])"));
          }) == "/sources/media/md_2/prints/0/stretch_markers/1");
}

TEST_CASE("what a print was made of matters only beside what plays that") {
    const Session without = song({}), with = song({part()});
    const auto alone = [](const Session& s) {
        EditTxn t(s, 2);
        t.remove<Item>(kBeside);
        for (const auto& e : s.takes)
            if (e.value->source == kLoop) t.remove<Take>(e.id);
        return requireValue(t.commit());
    };
    CHECK(freezeDependencyHash(with, kTrack) != freezeDependencyHash(without, kTrack));
    CHECK(freezeDependencyHash(alone(with), kTrack) ==
          freezeDependencyHash(alone(without), kTrack));
    const std::vector<Id> items{kPrinted};
    CHECK(itemEditFingerprint(with, items) == itemEditFingerprint(without, items));
}

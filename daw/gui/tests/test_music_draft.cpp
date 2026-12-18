// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The music editor's draft rules without a window (gui.md §4.7a).
#include <doctest/doctest.h>
#include <memory>
#include <string>

#include "music_draft.h"

using namespace supple;
using namespace supple::gui::music_draft;
using model::Id;
using model::Kind;

namespace {
template <class T>
std::shared_ptr<const T> make(T value) {
    return std::make_shared<const T>(std::move(value));
}

// A channel tr_1 holding item it_1, whose active generated take tk_1 played
// part it_2 (take tk_2 of MIDI source mi_1). Lane en_1 holds drawing ai_1.
struct Song1 {
    model::Session s = model::Session::create();
    Id track{Kind::Track, 1}, item{Kind::Item, 1}, take{Kind::Take, 1};
    Id partItem{Kind::Item, 2}, partTake{Kind::Take, 2}, midi{Kind::Midi, 1};
    Id lane{Kind::Envelope, 1}, drawing{Kind::AutoItem, 1};

    Song1() {
        s.tracks = s.tracks.with(track, 1, make(model::Track{}));
        model::Item it;
        it.track = track;
        it.takes = {take};
        it.activeTake = take;
        s.items = s.items.with(item, 1, make(it));
        model::Take tk;
        tk.music = model::MusicRecipe{};
        tk.music->part = model::MusicPart{};
        tk.music->part->item = partItem;
        s.takes = s.takes.with(take, 1, make(tk));
        model::Item part;
        part.track = track;
        part.takes = {partTake};
        part.activeTake = partTake;
        s.items = s.items.with(partItem, 1, make(part));
        model::Take played;
        played.source = midi;
        s.takes = s.takes.with(partTake, 1, make(played));
        s.midi = s.midi.with(midi, 1, make(model::MidiSource{}));
        s.envelopes = s.envelopes.with(lane, 1, make(model::Envelope{}));
        model::AutomationItem ai;
        ai.envelope = lane;
        ai.music = model::MusicRecipe{};
        s.autoItems = s.autoItems.with(drawing, 1, make(ai));
    }
    Song song() const { return {s, 7, "main"}; }
    Draft draft() const {
        Draft d;
        d.project = 7;
        d.branch = "main";
        d.track = track;
        d.item = item;
        d.take = take;
        d.source = "note(0, 'C4', 1)";
        d.part = "saved:tk_1";
        return d;
    }
};

const InstrumentCheck none = [](const Instrument&) { return false; };
}  // namespace

TEST_CASE("music draft: a target is valid only in its own project and branch") {
    Song1 f;
    auto d = f.draft();
    CHECK(valid(d, f.song(), none));
    CHECK_FALSE(valid(d, {f.s, 8, "main"}, none));
    CHECK_FALSE(valid(d, {f.s, 7, "other"}, none));

    // Another active take, a take without its recipe, or a missing item.
    auto other = f.s;
    model::Item it = *other.items.find(f.item);
    it.activeTake = f.partTake;
    other.items = other.items.with(f.item, 2, make(it));
    CHECK_FALSE(valid(d, {other, 7, "main"}, none));
    other = f.s;
    other.takes = other.takes.with(f.take, 2, make(model::Take{}));
    CHECK_FALSE(valid(d, {other, 7, "main"}, none));

    // An unpinned draft needs only its track, or no track at all.
    Draft fresh;
    fresh.project = 7;
    fresh.branch = "main";
    CHECK(valid(fresh, f.song(), none));
    fresh.track = Id{Kind::Track, 9};
    CHECK_FALSE(valid(fresh, f.song(), none));

    // The caller decides whether an instrument still sounds the same.
    Draft voice = fresh;
    voice.track.reset();
    voice.instrument = Instrument{Id{Kind::Fx, 1}, nullptr, "sha256:a"};
    CHECK_FALSE(valid(voice, f.song(), none));
    CHECK(valid(voice, f.song(), [](const Instrument& i) { return i.hash == "sha256:a"; }));
}

TEST_CASE("music draft: a drawing conflicts once its program is replaced") {
    Song1 f;
    Draft d;
    d.project = 7;
    d.branch = "main";
    d.env = f.lane;
    CHECK(valid(d, f.song(), none));
    d.drawing = f.drawing;
    CHECK_FALSE(valid(d, f.song(), none));  // no base read yet
    d.base = f.s.autoItems.entry(f.drawing)->value;
    CHECK(valid(d, f.song(), none));

    // Moving the drawing keeps its program. Replacing the program does not.
    auto moved = f.s;
    auto ai = *d.base;
    ai.position = 8;
    moved.autoItems = moved.autoItems.with(f.drawing, 2, make(ai));
    CHECK(valid(d, {moved, 7, "main"}, none));
    ai.music->source = "curve(0, base(0))";
    moved.autoItems = moved.autoItems.with(f.drawing, 3, make(ai));
    CHECK_FALSE(valid(d, {moved, 7, "main"}, none));
    moved.envelopes = {};
    d.drawing.reset();
    CHECK_FALSE(valid(d, {moved, 7, "main"}, none));
}

TEST_CASE("music draft: moving to another song forgets what its ids meant") {
    Song1 f;
    auto d = f.draft();
    d.input = "it_3";
    d.midiHash = "sha256:m";
    d.codeLanes = {"cc1"};
    d.canKeep = d.keepEdits = d.modified = true;
    auto same = d;
    moveToProject(same, 7, "main");
    CHECK_FALSE(same.pinned());
    CHECK(same.part == "saved:tk_1");
    CHECK(same.input == "it_3");
    CHECK(same.midiHash.empty());
    CHECK(same.codeLanes.empty());
    CHECK_FALSE(same.keepEdits);
    CHECK_FALSE(same.modified);
    CHECK(same.source == d.source);

    auto elsewhere = d;
    moveToProject(elsewhere, 7, "other");
    CHECK(elsewhere.branch == "other");
    CHECK(elsewhere.part == "none");
    CHECK(elsewhere.input == "none");
    // A file or installed recording travels with the draft.
    d.input = "file";
    d.voicePath = "/tmp/voice.steppevoice";
    moveToProject(d, 8, "main");
    CHECK(d.project == 8);
    CHECK(d.input == "file");
    CHECK(d.voicePath == "/tmp/voice.steppevoice");
}

TEST_CASE("music draft: sources carry over unless their saved copy is gone") {
    Song1 f;
    auto d = f.draft();
    d.input = "saved:tk_5";
    d.values = {{"gain", .5}};
    Draft next;
    next.source = "old";
    keepSources(d, next, f.s);
    CHECK(next.part == "saved:tk_1");
    CHECK(next.input == "none");

    // The same branch keeps live selectors; another keeps only portable ones.
    d.input = "it_2";
    Draft same;
    adoptCode(d, same, true, f.s);
    CHECK(same.input == "it_2");
    CHECK(same.part == "saved:tk_1");
    CHECK(same.source == d.source);
    CHECK(same.values == d.values);
    CHECK(same.dirty);
    Draft other;
    adoptCode(d, other, false, f.s);
    CHECK(other.input == "none");
    CHECK(other.part == "none");
    d.input = "installed";
    d.sampleInput = "sha256:s";
    Draft installed;
    adoptCode(d, installed, false, f.s);
    CHECK(installed.input == "installed");
    CHECK(installed.sampleInput == "sha256:s");
}

TEST_CASE("music draft: a late write adopts the target and keeps newer edits") {
    Song1 f;
    auto d = f.draft();
    d.source = "newer";
    d.seed = "3";
    d.length = "8";
    d.input = "it_2";
    auto next = f.draft();
    next.source = "written";
    next.part = "saved:tk_4";
    next.take = Id{Kind::Take, 4};
    keepNewer(d, next);
    CHECK(next.source == "newer");
    CHECK(next.seed == "3");
    CHECK(next.input == "it_2");
    CHECK(next.part == "saved:tk_1");
    CHECK(next.length == "4");  // the written item's length
    CHECK(next.take == Id{Kind::Take, 4});
    CHECK(next.dirty);
}

TEST_CASE("music draft: following the item keeps the musician's edit choice") {
    Song1 f;
    auto d = f.draft();
    d.midiHash = "sha256:a";
    d.modified = d.canKeep = true;
    d.keepEdits = false;  // the musician chose to replace the edits
    d.codeLanes = {"cc1"};
    auto now = d;
    now.position = 4;
    auto followed = followItem(d, now);
    CHECK(followed.recheck);
    CHECK_FALSE(followed.midi);
    CHECK(d.position == 4);

    now.midiHash = "sha256:b";
    now.keepEdits = true;
    followed = followItem(d, now);
    CHECK(followed.recheck);
    CHECK(followed.midi);
    CHECK_FALSE(d.keepEdits);
    CHECK(d.codeLanes.empty());
    CHECK(d.midiHash == "sha256:b");

    // Edits that can no longer be kept take the saved default.
    now.midiHash = "sha256:c";
    now.canKeep = false;
    now.keepEdits = false;
    d.keepEdits = true;
    followItem(d, now);
    CHECK_FALSE(d.keepEdits);
    CHECK_FALSE(d.canKeep);
    CHECK_FALSE(followItem(d, now).recheck);
}

TEST_CASE("music draft: sources are watched without reading their notes") {
    Song1 f;
    auto d = f.draft();
    SourceWatch watch;
    CHECK(watch.follow(d, f.s));
    CHECK_FALSE(watch.follow(d, f.s));
    // A fader move on the part's track changes nothing watched.
    auto s = f.s;
    s.tracks = s.tracks.with(f.track, 2, make(model::Track{}));
    CHECK_FALSE(watch.follow(d, s));
    // A pool edit to the original part's notes does.
    s.midi = s.midi.with(f.midi, 2, make(model::MidiSource{}));
    CHECK(watch.follow(d, s));
    CHECK_FALSE(watch.follow(d, s));
    // So does rebinding the saved take, or choosing another source.
    s.takes = s.takes.with(f.take, 2, s.takes.entry(f.take)->value);
    CHECK(watch.follow(d, s));
    d.input = "it_2";
    CHECK(watch.follow(d, s));
    CHECK_FALSE(watch.follow(d, s));
}

TEST_CASE("music draft: undo and redo restore content and replay its strike") {
    History<int> history;
    Draft d;
    d.source = "a";
    history.reset(d);
    CHECK_FALSE(history.dirty(d));
    CHECK_FALSE(history.next(false));

    auto file = std::make_shared<LibraryFile>();
    history.remember(d, file, 1);
    history.tune(5);
    d.source = "ab";
    d.length = "8";
    auto later = std::make_shared<LibraryFile>();
    file = later;
    CHECK(history.dirty(d));

    auto undone = history.restore(false, d, file, 2);
    REQUIRE(undone);
    CHECK(d.source == "a");
    CHECK(d.length == "4");
    CHECK(undone->lengthChanged);
    CHECK(undone->caret == 1);
    CHECK(undone->tune == 5);
    CHECK(file != later);
    CHECK_FALSE(history.dirty(d));
    CHECK_FALSE(history.restore(false, d, file, 0));

    auto redone = history.restore(true, d, file, 1);
    REQUIRE(redone);
    CHECK(d.source == "ab");
    CHECK(redone->caret == 2);
    CHECK(redone->tune == 5);
    CHECK(file == later);

    // A new edit drops redo. History keeps the latest hundred entries.
    history.restore(false, d, file, 2);
    history.remember(d, file, 0);
    CHECK_FALSE(history.next(true));
    for (int i = 0; i < 150; ++i) history.remember(d, file, std::size_t(i));
    int count = 0;
    while (history.restore(false, d, file, 0)) ++count;
    CHECK(count == int(History<int>::kLimit));
}

TEST_CASE("music draft: a pinned score keeps its item's length through undo") {
    Song1 f;
    History<int> history;
    auto d = f.draft();
    d.dirty = true;
    history.reset(d);
    CHECK(history.dirty(d));  // a dirty draft has no saved content
    std::shared_ptr<LibraryFile> file;
    history.remember(d, file, 0);
    d.length = "8";
    d.source = "b";
    auto r = history.restore(false, d, file, 0);
    REQUIRE(r);
    CHECK(d.source == "note(0, 'C4', 1)");
    CHECK(d.length == "8");
    CHECK_FALSE(r->lengthChanged);
}

TEST_CASE("music draft: writing pins sources through the whole history") {
    Song1 f;
    History<int> history;
    auto d = f.draft();
    d.part = "it_2";
    d.input = "file";
    d.voicePath = "/a.voice";
    d.voiceHash = "sha256:v";
    history.reset(d);
    std::shared_ptr<LibraryFile> file;
    history.remember(d, file, 0);
    const Sources written = d;
    d.part = "it_9";
    history.remember(d, file, 0);
    d.source = "later";

    Sources saved;
    saved.input = "saved:tk_4";
    saved.part = "saved:tk_4";
    history.apply(d, [&](Sources& x) { pinSources(x, written, saved); });
    CHECK(d.input == "saved:tk_4");
    CHECK(d.voicePath.empty());
    CHECK(d.part == "it_9");
    history.restore(false, d, file, 0);
    CHECK(d.part == "it_9");
    CHECK(d.input == "saved:tk_4");
    history.restore(false, d, file, 0);
    CHECK(d.part == "saved:tk_4");
    CHECK(d.input == "saved:tk_4");

    // A file found in another folder moves everywhere, the saved copy included.
    History<int> moved;
    Draft v;
    v.input = "file";
    v.voicePath = "/a.voice";
    v.voiceHash = "sha256:v";
    moved.reset(v);
    moved.remember(v, file, 0);
    const Sources found = v;
    moved.apply(v, [&](Sources& x) { relocate(x, found, "/b.voice"); }, true);
    CHECK(v.voicePath == "/b.voice");
    CHECK(moved.clean()->voicePath == "/b.voice");
    CHECK_FALSE(moved.dirty(v));

    // An installed recording replaces only the file it was given.
    Sources other = found;
    other.voiceHash = "sha256:w";
    installSample(other, found, "sha256:s");
    CHECK(other.input == "file");
    installSample(v, found, "sha256:s");
    CHECK(v.input == "file");  // relocated: no longer the same file
    Sources same = found;
    installSample(same, found, "sha256:s");
    CHECK(same.input == "installed");
    CHECK(same.sampleInput == "sha256:s");
}

TEST_CASE("music draft: a score names its limits only where the engine needs them") {
    Song1 f;
    auto d = f.draft();
    d.item.reset();
    d.take.reset();
    using enum ProfileUse;
    // A new interactive score sends nothing, exactly as before profiles.
    for (auto use : {Check, Preview, MixPreview, Write}) CHECK_FALSE(profileArgument(d, use));
    d.profile = "background";
    CHECK(profileArgument(d, Check) == "background");
    CHECK(profileArgument(d, Preview) == "background");
    CHECK(profileArgument(d, Write) == "background");
    CHECK_FALSE(profileArgument(d, MixPreview));

    // An opened take: checks and previews name its saved profile, which they
    // never inherit. A write inherits it and names only another choice.
    auto take = f.draft();
    take.profile = take.savedProfile = "extended";
    CHECK(profileArgument(take, Check) == "extended");
    CHECK(profileArgument(take, Preview) == "extended");
    CHECK_FALSE(profileArgument(take, Write));
    take.profile = "interactive";
    CHECK(profileArgument(take, Write) == "interactive");
    CHECK_FALSE(profileArgument(take, Check));
    CHECK_FALSE(profileRefusal(take));

    // A newer build's profile: checks run interactive, a write is refused
    // until the musician chooses known limits.
    take.profile = take.savedProfile = "studio";
    CHECK_FALSE(profileArgument(take, Check));
    CHECK_FALSE(profileArgument(take, Preview));
    CHECK_FALSE(profileArgument(take, Write));
    REQUIRE(profileRefusal(take));
    CHECK(profileRefusal(take)->find("studio") != std::string::npos);
    CHECK(profileLabel("studio") == "studio");
    CHECK(profileLabel("extended") == "Extended");

    // Lanes and installed instruments always use interactive limits.
    auto lane = f.draft();
    lane.item.reset();
    lane.env = f.lane;
    lane.profile = "background";
    for (auto use : {Check, Preview, MixPreview, Write}) CHECK_FALSE(profileArgument(lane, use));
    CHECK_FALSE(profileRefusal(lane));
}

TEST_CASE("music draft: limits follow the code, never a reread take") {
    Song1 f;
    auto d = f.draft();
    d.profile = d.savedProfile = "extended";
    auto copy = d;
    moveToProject(copy, 7, "main");
    CHECK(copy.profile == "extended");
    CHECK(copy.savedProfile.empty());
    // A profile this build cannot run does not travel to a new item.
    copy = d;
    copy.profile = "studio";
    moveToProject(copy, 7, "main");
    CHECK(copy.profile == "interactive");

    // A late write keeps limits chosen after it began.
    Draft next = f.draft();
    next.profile = next.savedProfile = "extended";
    d.profile = "background";
    keepNewer(d, next);
    CHECK(next.profile == "background");
    CHECK(next.savedProfile == "extended");
    // Using this code on the active take keeps that take's own limits.
    Draft active = f.draft();
    active.profile = active.savedProfile = "interactive";
    adoptCode(d, active, true, f.s);
    CHECK(active.profile == "interactive");
}

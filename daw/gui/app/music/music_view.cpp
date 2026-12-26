// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_view.h"

#include <algorithm>
#include "music/music_text.h"

namespace supple::gui::music_view {
using namespace music_ui;
namespace {
using music_draft::notesChannel;
using music_draft::notesModule;
using music_draft::notesName;

const music_results::Blocked* blockedBy(const Facts& f) {
    return f.draft.env && f.checked && f.check.blocked ? &*f.check.blocked : nullptr;
}

void describeScore(const Facts& f, View& v) {
    const auto& d = f.draft;
    v.ready = !f.busy && !f.conflict;
    v.gesture = d.env.has_value();
    v.revising = d.instrument.has_value();
    v.analysis = (f.checked || (!d.source.empty() && f.sameCode)) && f.check.kind == "analysis";
    v.audio = !v.gesture && !v.analysis && f.check.kind == "audio";
    v.midi = !v.gesture && f.everChecked && !d.source.empty() && f.check.kind == "midi";
    v.onlyKeys = onlyKeys(f);
    v.edited = d.modified && !d.midiHash.empty();
    v.offerPhrase = !f.voiceProgram.empty() && f.voiceProgram == d.source;
    v.instrument = !v.midi && !v.gesture && (!v.edited || (f.checked && v.audio));
    const auto* blocked = blockedBy(f);
    v.covers = blocked && blocked->code == "music.cover";
    v.neighbor = blocked && blocked->code == "music.overlap";
    v.title = d.name.empty() ? "Music code" : d.name;
    v.mark = v.revising  ? d.dirty ? "FX draft" : "FX"
             : d.dirty   ? "Draft"
             : d.drawing ? "Drawing"
             : d.item    ? "Take"
                         : "New";
    const auto at = f.song.timeMap->barBeat(d.position);
    v.place = f.conflict ? "Target"
                         : "Bar " + std::to_string(at.bar) + "." + std::to_string(at.beat) +
                               (at.fraction > .0001 ? "+" + number(at.fraction, 2) : "");
}

// The rack's Notes module the draft writes for, and whether one was chosen
// that has gone.
struct RackTarget {
    const model::RackModule* notes = nullptr;
    bool gone = false;
};
RackTarget rackTarget(const Facts& f) {
    if (f.conflict || f.draft.env || !f.rackNotes) return {};
    const auto* notes = notesModule(f.song, f.draft, f.rackNotes);
    return {notes, !notes};
}

void describeTarget(const Facts& f, View& v) {
    const auto& d = f.draft;
    v.target.enabled = v.ready && !d.pinned();
    if (f.conflict) {
        v.target.text = "Changed";
        v.target.hint = "Choose Draft to keep the code or reload";
        return;
    }
    const auto rack = rackTarget(f);
    const auto* track = d.track ? f.song.tracks.find(*d.track) : nullptr;
    const auto module = d.instrument ? model::moduleOfFx(f.song, d.instrument->fx) : std::nullopt;
    const auto name = v.gesture    ? f.lane
                      : track      ? (track->name.empty() ? d.track->str() : track->name)
                      : module     ? model::rackLabel(f.song, f.song.modules.find(*module)->rack)
                      : rack.notes ? notesName(f.song, f.rackNotes->module) + " rack"
                      : rack.gone  ? std::string("Rack removed")
                                   : std::string("New track");
    v.target.text = name + (d.pinned() ? "" : "…");
    v.target.hint = name;
    if (rack.notes) {
        const auto channel =
            f.rackNotes->newTrack ? std::nullopt : notesChannel(f.song, *rack.notes);
        v.target.hint = "Notes for the " + name + ", " +
                        (channel ? "on " + model::trackLabel(f.song, *channel)
                                 : std::string("on a new track routed to it"));
    } else if (rack.gone)
        v.target.hint = "The rack's Notes module is gone. Choose where the notes go.";
}

void describePreview(const Facts& f, View& v) {
    v.preview.text = f.playing    ? "Stop"
                     : v.onlyKeys ? "Try key"
                     : v.analysis ? "Report…"
                     : v.gesture  ? "Preview mix"
                                  : "Preview";
    v.preview.hint = v.onlyKeys   ? "Try a note on this instrument (Ctrl+Enter)"
                     : v.analysis ? "Open the full score report (Ctrl+Enter)"
                                  : "Preview the full score, beside the project  (Ctrl+Enter)";
    v.preview.enabled = f.playing || (v.ready && !f.draft.source.empty() &&
                                      (!v.analysis || f.checked) && (!blockedBy(f) || v.covers));
}

void describeWrite(const Facts& f, View& v) {
    const auto& d = f.draft;
    const auto rack = rackTarget(f);
    // A rack plays notes, so a score that renders audio cannot go there.
    const bool rackAudio = rack.notes && f.checked && f.check.kind == "audio";
    v.write.text = f.busy        ? "Working…"
                   : v.revising  ? "Update voice"
                   : d.drawing   ? "Update points"
                   : v.gesture   ? "Draw item"
                   : d.item      ? "New take"
                   : f.rackNotes ? "Write notes"
                                 : "Create item";
    v.write.hint =
        rackAudio   ? "A rack plays notes. Write notes with note(), or choose a channel for audio."
        : rack.gone ? "Choose where the notes go first."
                    : "";
    const bool open = !blockedBy(f) || (v.covers && f.cover);
    v.write.enabled =
        v.ready && !v.analysis && !d.source.empty() && open && !rack.gone && !rackAudio &&
        (v.revising ? !f.voice.empty() && f.sameCode : !v.onlyKeys && (!v.gesture || f.checked));
}

void describeVoice(const Facts& f, View& v) {
    const bool named = f.checked && !f.voice.empty();
    const bool choose = v.revising && f.checked && !named && f.check.instruments.size() > 1;
    const auto found = f.check.instrumentNodes.find(f.voice);
    const std::int64_t nodes = named && found != f.check.instrumentNodes.end() ? found->second : 0;
    const std::int64_t limit = named ? f.check.liveNodeLimit : 0;
    v.voiceTooLarge = nodes > limit;
    v.voice.text = named
                       ? f.voice + "   ·   " + std::to_string(nodes) + " / " + std::to_string(limit)
                   : choose ? "Choose instrument…"
                            : "No named instrument";
    v.voice.hint = "Choose a named voice. The numbers show its nodes and the live limit.";
    v.voice.enabled = v.ready && (named || choose);
    v.live.text = v.revising ? "Make a copy…" : "Make playable…";
    v.live.enabled = v.ready && named && !v.voiceTooLarge;
    v.voiceTitle = v.gesture ? "Automation" : "Playable instrument";
    if (!named) return;
    auto& keys = v.keys.emplace();
    if (const auto& maps = f.check.instrumentKeys; maps && maps->contains(f.voice)) {
        for (const int k : maps->at(f.voice))
            if (k >= 0 && k < 128) keys.set(static_cast<std::size_t>(k));
        const auto n = keys.count();
        v.voiceTitle =
            "Playable instrument    ·    " + std::to_string(n) + (n == 1 ? " key" : " keys");
    } else
        keys.set();
}

std::string editsText(const Facts& f) {
    if (!f.draft.canKeep) return "Original notes unavailable";
    if (!f.draft.keepEdits) return "Edits stay on the earlier take";
    const auto& e = f.check.edits;
    if (!e || !f.checked) return "Keep the player's notes";
    auto text = e->removed || e->added ? std::to_string(e->removed) + " removed   ·   " +
                                             std::to_string(e->added) + " added"
                                       : std::string("No note edits");
    if (e->controls) text += "    ·    " + std::to_string(e->controls) + " controls";
    return text;
}

// The first thing the musician should know, from what stops the draft to
// what a new one can do.
std::string statusLine(const Facts& f, const View& v) {
    const auto& d = f.draft;
    if (f.conflict)
        return v.revising ? "This instrument has changed. Use Draft to reload it or keep your code "
                            "on a new track."
               : v.gesture
                   ? "The project, branch or drawing changed. Keep your code with Draft or Library."
                   : "The project, branch or active take changed. Use Draft to keep a copy or "
                     "reload.";
    if (v.revising && f.checked && f.voice.empty() && f.check.instruments.size() > 1)
        return "Choose the instrument you want to put on this track.";
    if (const auto* blocked = blockedBy(f);
        blocked && !(v.covers && f.cover) && f.alert.empty() && !f.playing)
        return v.covers ? "This span contains a curve. Preview first, then choose Cover original "
                          "curve to draw over it."
                        : blocked->message + "    " + blocked->hint;
    if (!f.alert.empty()) return f.alert;
    if (!f.status.empty()) return f.status;
    if (f.inside)
        return "Space to listen    •    D for the dry note    •    B to bypass    •    Enter to go "
               "to the line";
    if (v.voiceTooLarge)
        return "This voice needs fewer nodes to play live. The offline score is unchanged.";
    if (f.checked && f.check.input && f.check.input->notice) return *f.check.input->notice;
    if (v.revising)
        return "Try a key, then Update voice. This changes the sound on this track only.";
    if (v.gesture)
        return "Ctrl+Enter to hear the mix    •    The dotted line is the original curve";
    if (v.edited && d.keepEdits)
        return f.checked && f.check.edits && f.check.edits->unchanged
                   ? "Same performance as the current take. The player’s edits are orange."
                   : "Your piano-roll notes are orange. Use In mix to hear the track and "
                     "controllers.";
    if (d.modified) return "A new take will leave the piano-roll edits on the previous take.";
    const bool midi = f.check.kind == "midi";
    if (f.mix)
        return midi ? "In mix uses the instrument on this channel. Turn it off to hear a "
                      "reference voice."
                    : "Ctrl+Enter to hear the mix    •    Includes effects, sends and master "
                      "processing";
    if (midi)
        return "The reference voice follows the pedal. Use In mix to hear the track instrument.";
    return "Ctrl+Enter to preview    •    Ctrl+drag a digit to tune    •    Double-click a control "
           "to reset";
}
}  // namespace

bool onlyKeys(const Facts& f) {
    return f.checked && !f.draft.env && !f.voice.empty() && f.check.events == 0;
}

std::string summary(const music_results::Check& c) {
    const auto counted = [](std::int64_t n, const char* what) {
        return std::to_string(n) + " " + what + (n == 1 ? "" : "s");
    };
    if (c.kind == "analysis") return "Score report";
    if (c.kind == "automation") {
        static const std::vector<music_results::CurvePoint> kNone;
        const auto& points = c.points ? *c.points : kNone;
        auto text = "Automation    " + counted(static_cast<std::int64_t>(points.size()), "point");
        if (points.empty()) return text;
        const auto value = [](const music_results::CurvePoint& p) {
            return p.scaled.value.value_or(p.value);
        };
        const auto [low, high] =
            std::minmax_element(points.begin(), points.end(),
                                [&](const auto& a, const auto& b) { return value(a) < value(b); });
        text += "    " + number(value(*low), 4);
        if (value(*low) != value(*high)) text += " to " + number(value(*high), 4);
        return c.lane ? text + " " + c.lane->unit : text;
    }
    const bool midi = c.kind == "midi";
    if (!c.events) return midi ? "MIDI    ·    All notes removed" : "Instrument    ·    No phrase";
    return (midi ? "MIDI    " : "Audio    ") + counted(c.events, "note") + "    " +
           number(c.seconds, 4) + " s";
}

double budgetPercent(const music_results::Check& c) {
    return 100 * static_cast<double>(c.nodeSamples) /
           static_cast<double>(std::max<std::int64_t>(c.renderBudget, 1));
}

View describe(const Facts& f) {
    View v;
    describeScore(f, v);
    describeTarget(f, v);
    describePreview(f, v);
    describeWrite(f, v);
    describeVoice(f, v);
    if (v.edited) v.edits = editsText(f);
    v.drawing = v.gesture && f.draft.modified  ? "Points edited by hand"
                : v.gesture && f.draft.drawing ? "Update replaces these points"
                : v.covers                     ? "The original curve will be masked"
                                               : "Original points stay underneath";
    v.status = statusLine(f, v);
    return v;
}

}  // namespace supple::gui::music_view

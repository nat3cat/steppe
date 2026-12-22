// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi_roll.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "supple/model/source_mapping.h"

namespace supple::gui {

double rollFrameShift(const MidiOwner& owner) {
    if (!owner.item || !owner.item->loop || !owner.take || !owner.source) return 0;
    const auto& seq = owner.source->sequence;
    if (seq.ppq <= 0 || seq.length <= 0) return 0;
    const double rate = owner.take->playrate > 0 ? owner.take->playrate : 1.0;
    const double cycle = static_cast<double>(seq.length) / seq.ppq;
    const model::SourceBeatMapping mapping{owner.take->startOffset, rate, cycle};
    return (owner.take->startOffset - mapping.sourceOffset(true)) / rate;
}

void Stroke::to(Place at, int value, Place stride) {
    const Place lo = std::min(at_, at), hi = std::max(at_, at);
    if (hi > lo) points_.erase(points_.upper_bound(lo), points_.lower_bound(hi));
    for (Place p = lo + stride; p < hi; p += stride) {
        const double f = static_cast<double>(p - at_) / static_cast<double>(at - at_);
        points_[p] = static_cast<int>(std::lround(value_ + f * (value - value_)));
    }
    points_[at] = value;
    first_ = std::min(first_, at);
    last_ = std::max(last_, at);
    at_ = at;
    value_ = value;
}

std::optional<MidiOwner> midiOwner(const model::Session& s, const std::string& text) {
    const auto id = model::Id::parse(text);
    if (!id) return std::nullopt;
    MidiOwner o;
    std::optional<model::Id> take;
    if (const model::Item* item = s.items.find(*id)) {
        o.item = item;
        o.track = item->track;
        take = item->activeTake;
    } else if (const model::Clip* clip = s.clips.find(*id)) {
        o.clip = clip;
        o.track = clip->track;
        take = clip->activeTake;
    } else {
        return std::nullopt;
    }
    o.takeId = take;
    o.take = take ? s.takes.find(*take) : nullptr;
    o.source = o.take && o.take->source ? s.midi.find(*o.take->source) : nullptr;
    // An audio clip opens too (its waveform and lanes); an audio item does
    // not: its take is edited on the timeline.
    if (!o.source && o.clip && o.take && o.take->source) o.audio = s.media.find(*o.take->source);
    if (!o.source && !o.audio) return std::nullopt;
    return o;
}

double timeStep(double pixelsPerSecond, double room) {
    for (double step : {0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0,
                        120.0, 300.0, 600.0})
        if (step * pixelsPerSecond >= room) return step;
    return 1200.0;
}
std::string timeLabel(double seconds, double step) {
    const double s = std::max(0.0, seconds);
    const int minutes = static_cast<int>(s / 60);
    char text[32];
    std::snprintf(text, sizeof text, step < 0.1 ? "%d:%05.2f" : "%d:%04.1f", minutes,
                  s - minutes * 60.0);
    return text;
}

std::optional<harmony::Key> RollState::keyAt(double projectBeat) const {
    std::optional<harmony::Key> key;
    for (const KeySpan& k : keys) {
        if (k.beat > projectBeat) break;
        key = k.key;
    }
    return key;
}

bool RollState::outsideKey(const RollNote& note) const {
    if (note.channel == 10) return false;  // General MIDI drums
    const auto key = keyAt(itemPosition + note.start);
    if (!key) return false;
    const int pc = ((note.pitch % 12) + 12) % 12;
    const std::vector<int> classes = harmony::keyPitchClasses(*key);
    return std::find(classes.begin(), classes.end(), pc) == classes.end();
}

std::optional<int> RollState::soundingPitch(std::size_t i, const RollNote& n) const {
    if (!following || i >= sounds.size() || i >= notes.size() || sounds[i].pitch < 0)
        return std::nullopt;
    const RollNote& stored = notes[i];
    if (n.pitch == stored.pitch && n.start == stored.start && n.channel == stored.channel)
        return sounds[i].pitch;
    // A preview: the note as it would be, at the place it would start (the start rule).
    if (!soundsAt) return std::nullopt;
    return soundsAt(n.pitch, n.channel, itemPosition + n.start + sounds[i].shift);
}

std::optional<harmony::Key> RollState::degreeKeyAt(std::size_t i, double projectBeat) const {
    if (!following || !writtenKeyAt) return keyAt(projectBeat);
    const double shift = i < sounds.size() && sounds[i].pitch >= 0 ? sounds[i].shift : passShift;
    return writtenKeyAt(projectBeat + shift);
}

harmony::Place RollState::heardPlace(double rollBeat, double shift) const {
    return songPlace ? songPlace(itemPosition + rollBeat + shift) : harmony::Place{};
}

harmony::Place RollState::namePlace(std::size_t i, const RollNote& n) const {
    if (soundingView()) return heardPlace(n.start, i < sounds.size() ? sounds[i].shift : passShift);
    return writtenPlace ? writtenPlace(n.start) : harmony::Place{};
}

int RollState::drawnPitch(std::size_t i, const RollNote& n) const {
    if (!soundingView()) return n.pitch;
    return soundingPitch(i, n).value_or(n.pitch);
}

bool RollState::outsideItem(std::size_t i, const RollNote& n) const {
    if (following && i < sounds.size() && sounds[i].pitch >= 0) return !sounds[i].heard;
    constexpr double kSlack = 1e-9;
    return n.start + n.length <= kSlack || n.start >= itemLength - kSlack;
}

std::string RollState::heldTakeChord(double beat) const {
    std::string out = "r";
    for (const ChordMark& m : rowLabel == "take" ? chords : otherChords) {
        if (m.keyOnly || std::abs(m.beat - beat) >= 1e-6) continue;
        std::string chord = m.text.substr(std::min(m.keyPrefix, m.text.size()));
        if (!chord.empty()) out = std::move(chord);
    }
    return out;
}

std::optional<int> RollState::outlinePitch(std::size_t i, const RollNote& n) const {
    // A note not heard has no outline (gui.md §4.7): it is drawn dim instead.
    if (i < sounds.size() && !sounds[i].heard) return std::nullopt;
    const auto heard = soundingPitch(i, n);
    if (!heard || *heard == n.pitch) return std::nullopt;
    return soundingView() ? n.pitch : *heard;
}

double RollState::audioGrid() const { return timeStep(pixelsPerBeat, 20); }

double RollState::snapBeat(double itemBeat) const {
    // An audio clip's axis is seconds: its grid is in seconds, set by the
    // zoom (audioGrid), not the project's beats.
    if (snap && audio) return std::round(itemBeat / audioGrid()) * audioGrid();
    if (!snap || grid <= 0) return itemBeat;
    const double project = itemPosition + itemBeat;
    return std::round(project / grid) * grid - itemPosition;
}

}  // namespace supple::gui

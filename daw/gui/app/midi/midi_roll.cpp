// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_roll.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <tuple>

#include "arrange/clip_context_edit.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/model/source_mapping.h"
#include "supple/time/timeline.h"
#include "supple/views/follow_words.h"
#include "supple/views/lanes.h"
#include "supple/views/object_name.h"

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
    o.id = *id;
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

std::uint16_t scaleMask(const std::optional<harmony::Key>& key) {
    std::uint16_t mask = 0;
    const auto add = [&mask](int pc) { mask = static_cast<std::uint16_t>(mask | 1u << pc); };
    if (key)
        for (int pc : harmony::keyPitchClasses(*key)) add(pc);
    else
        for (int pc : {0, 2, 4, 5, 7, 9, 11}) add(pc);
    return mask;
}

namespace {

// How far around the item its bars and its context are read, in beats.
constexpr double kAround = 64;
constexpr int kMostBars = 512;

RollKeySpan keySpan(double beat, const std::optional<harmony::Key>& key) {
    return {beat, key, scaleMask(key)};
}

RollMark chordMark(double beat, const model::ContextPoint& p) {
    const bool known = p.symbol.empty() || model::parseChordPoint(p).has_value();
    return {beat, p.symbol + (known ? "" : "?"), known};
}

void loadNotes(RollModel& m, const MidiOwner& owner, int ccNumber) {
    const model::Take& take = *owner.take;
    const midi::Sequence& seq = owner.source->sequence;
    const double rate = playrateOf(take);
    const auto beatOf = [&](std::int64_t tick) {
        return (static_cast<double>(tick) / seq.ppq - take.startOffset) / rate + m.frameShift;
    };
    m.notes.reserve(seq.notes.size());
    for (const midi::Note& n : seq.notes) {
        RollNote note;
        note.pitch = n.pitch;
        note.start = beatOf(n.start);
        note.length = static_cast<double>(n.length) / (seq.ppq * rate);
        note.velocity = n.velocity;
        note.channel = n.channel + 1;
        note.releaseVelocity = n.offVelocity;
        if (!n.turns.empty()) {
            note.turns = std::make_shared<const std::vector<midi::Turn>>(n.turns);
            ++m.turnedNotes;
        }
        m.notes.push_back(std::move(note));
    }
    for (const midi::Control& control : seq.controls) {
        if (control.kind == midi::ControlKind::PolyPressure) m.pressure = true;
        if (control.kind == midi::ControlKind::CC && control.channel == 0 &&
            control.number == ccNumber)
            m.cc.push_back({beatOf(control.tick), control.value});
    }
}

// The places notes are named by, as midi.get names them (ADR-0095): an item's
// written note at its unwrapped source beat, a clip's where it first sounds
// (ClipContextAxis, as midi.edit), and a heard note at its song beat.
void loadPlaces(RollModel& m, const std::shared_ptr<const model::Session>& session,
                const MidiOwner& owner, model::Id id) {
    if (owner.clip) {
        m.writtenPlace = [session, id](double rollBeat) {
            const model::Clip& clip = *session->clips.find(id);
            return model::clipNamePlace(clip,
                                        clipContextAxis(*session, clip).contextBeat(rollBeat));
        };
        return;
    }
    m.writtenPlace = [session, take = *owner.takeId, start = m.itemPosition,
                      shift = m.frameShift](double rollBeat) {
        const model::Take& t = *session->takes.find(take);
        return model::writtenNamePlace(*session, t, start,
                                       t.startOffset + (rollBeat - shift) * playrateOf(t));
    };
    m.songPlace = [session](double songBeat) { return model::songNamePlace(*session, songBeat); };
}

// What each note of a following take sounds as, as the engine compiles it
// (model::soundingNotes), in the pass shown, and the readings previews and
// the pencil use (model::placeAt).
void loadSounding(RollModel& m, const std::shared_ptr<const model::Session>& session,
                  const MidiOwner& owner, model::Id id, int pass) {
    const model::Take& take = *owner.take;
    m.following = true;
    const auto heard =
        model::soundingNotes(*session, id, m.itemPosition, m.itemPosition + m.itemLength);
    std::vector<int> first(m.notes.size(), -1);
    for (const model::SoundingNote& o : heard) {
        if (o.pass < 0) continue;
        m.passes = std::max(m.passes, static_cast<int>(o.pass) + 1);
        if (o.note >= first.size()) continue;
        int& pitch = first[o.note];
        if (pitch < 0)
            pitch = o.sounds.pitch;
        else if (pitch != o.sounds.pitch)
            m.passesDiffer = true;
    }
    m.pass = std::clamp(pass, 0, m.passes - 1);
    m.passStarts.assign(static_cast<std::size_t>(m.passes), -1.0);
    m.sounds.assign(m.notes.size(), {});
    // Every occurrence in a pass has the same shift (the pass's whole loop
    // lengths over the playrate), a chased note's too: its song beat is where
    // its start would have sounded.
    bool shifted = false;
    for (const model::SoundingNote& o : heard) {
        if (o.pass < 0) continue;
        double& start = m.passStarts[static_cast<std::size_t>(o.pass)];
        if (start < 0 || o.songBeat < start) start = o.songBeat;
        if (o.pass != m.pass || o.note >= m.sounds.size()) continue;
        const double shift = o.songBeat - (m.itemPosition + m.notes[o.note].start);
        m.sounds[o.note] = {o.sounds.pitch, shift};
        if (!shifted) m.passShift = shift;
        shifted = true;
    }
    for (std::size_t i = 0; i < m.notes.size(); ++i) {
        if (m.sounds[i].pitch >= 0) continue;
        // Not heard in this pass: what it would sound as, by the place rule
        // past the item's edges. Before the song's start no item can sound
        // and the song has no key: its first point holds before itself.
        const RollNote& n = m.notes[i];
        const model::NotePlace place = model::notePlace(
            take, m.itemPosition, take.startOffset + (n.start + m.passShift) * playrateOf(take));
        const harmony::Followed f =
            model::soundingKey(take.context, take.follow, *session->contextView, place.contextBeat,
                               std::max(0.0, place.songBeat), n.channel - 1, n.pitch);
        m.sounds[i] = {f.pitch, m.passShift, false};
    }
    m.soundsAt = [session, id](int pitch, int channel, double beat) {
        const auto place = model::placeAt(*session, id, beat);
        return place ? model::soundsAt(*place, channel - 1, pitch).pitch : pitch;
    };
    m.writtenKeyAt = [session, id](double beat) -> std::optional<harmony::Key> {
        const auto place = model::placeAt(*session, id, beat);
        return place ? place->take.key : std::nullopt;
    };
}

void loadBars(RollModel& m, std::shared_ptr<const time::TimeMap> timeMap) {
    const time::TimeMap& map = *timeMap;
    m.timeMap = std::move(timeMap);
    m.firstBar = std::max(1, map.barBeat(std::max(0.0, m.itemPosition - kAround)).bar);
    for (int bar = m.firstBar; bar < m.firstBar + kMostBars; ++bar) {
        const double at = map.beatOfBar(bar);
        if (at > m.itemPosition + m.itemLength + kAround) break;
        m.barLines.push_back(at);
    }
}

// A clip has no place in time: it reads its own context (ADR-0098) through
// its loop window, as midi.edit does, so the shading, the spelling and a
// degree drag's preview agree with what the engine commits.
void loadClipContext(RollModel& m, const model::Session& s, const model::Clip& clip) {
    const ClipContextAxis axis = clipContextAxis(s, clip);
    for (const auto& [beat, key] : clipKeySpans(s, clip)) m.keys.push_back(keySpan(beat, key));
    m.contextShift = axis.from;
    m.contextEnd = axis.from + axis.shownEnd();
    for (const model::ContextPoint& p : clip.context) {
        if (p.beat >= axis.shownEnd() - 1e-9) continue;  // a later pass
        const double at = p.beat + axis.from;
        if (p.type == model::ContextType::Key)
            m.keyMarks.push_back({at, model::keyWords(p), model::parseKey(p).has_value()});
        else
            m.chords.push_back(chordMark(at, p));
    }
}

// The context track over the item: what holds where the window starts, and
// each change in it.
void loadSongContext(RollModel& m, const model::Session& session) {
    const double lo = m.itemPosition - kAround, hi = m.itemPosition + m.itemLength + kAround;
    const auto inWindow = [&](const auto& points, auto& out, auto make) {
        for (const auto& at : points) {
            if (at.beat > hi) break;
            const model::ContextPoint* p = session.context.find(at.id);
            if (!p) continue;
            if (at.beat <= lo) out.clear();
            out.push_back(make(at.beat, *p));
        }
    };
    inWindow(session.contextView->keys, m.keys, [](double beat, const model::ContextPoint& p) {
        return keySpan(beat, model::parseKey(p));
    });
    inWindow(session.contextView->chords, m.chords, chordMark);
}

// A take's own context on the roll's axis: its points at roll beats in
// [lo, hi), each at every repeat of its context beat, and the key and chord
// holding at lo carried in there; as project beats, as the strip and keyAt
// read them. A note at roll beat t starts at source beat start_offset + t ×
// playrate, whose context beat is the phase plus that
// (model::contextBeatOf), so a point at context beat c falls at
// (c + k × period − phase − start_offset) / playrate.
void takeContext(const model::Take& take, double itemPosition, double lo, double hi,
                 std::vector<RollMark>& chords, std::vector<RollKeySpan>& keys) {
    constexpr std::size_t kMostRepeats = 4096;
    const double rate = playrateOf(take);
    std::vector<std::pair<double, const model::ContextPoint*>> marks;
    for (const model::ContextPoint& p : take.context) {
        const double base = (p.beat - take.contextPhase - take.startOffset) / rate;
        if (!take.contextPeriod || !(*take.contextPeriod > 0)) {
            if (base >= lo && base < hi) marks.emplace_back(base, &p);
            continue;
        }
        const double step = *take.contextPeriod / rate;
        double t = base + std::ceil((lo - base) / step) * step;
        for (std::size_t n = 0; t < hi && n < kMostRepeats; t += step, ++n)
            marks.emplace_back(t, &p);
    }
    std::ranges::stable_sort(marks, {}, &decltype(marks)::value_type::first);
    // A mark that repeats the point already holding (the first point, which
    // holds before itself) adds no cell.
    const double from = model::contextBeatOf(take, take.startOffset + lo * rate);
    const model::ContextPoint* key = model::contextKeyPointAt(take.context, from);
    const model::ContextPoint* chord = model::contextChordPointAt(take.context, from);
    if (key) keys.push_back(keySpan(itemPosition + lo, model::parseKey(*key)));
    if (chord) chords.push_back(chordMark(itemPosition + lo, *chord));
    std::vector<std::pair<double, std::string>> keyChanges;
    for (const auto& [at, point] : marks) {
        const double beat = itemPosition + at;
        if (point->type == model::ContextType::Key) {
            if (point == key) continue;
            key = point;
            keys.push_back(keySpan(beat, model::parseKey(*point)));
            keyChanges.emplace_back(beat, model::keyWords(*point));
        } else if (point != chord) {
            chord = point;
            chords.push_back(chordMark(beat, *point));
        }
    }
    // Each key change after the one holding at lo is named in the row: on the
    // cell of a chord at the same beat, else on a cell of its own over the
    // chord holding there.
    const std::vector<RollMark> plain = chords;
    for (const auto& [beat, words] : keyChanges) {
        const auto at = std::ranges::find_if(
            chords, [&](const RollMark& c) { return c.beat >= beat - model::kPlaceSlack; });
        if (at != chords.end() && at->beat <= beat + model::kPlaceSlack) {
            at->keyPrefix = at->text.empty() ? words.size() : words.size() + 2;
            at->text = at->text.empty() ? words : words + ": " + at->text;
            continue;
        }
        RollMark own{beat, words, true, true};
        const auto holding = std::find_if(plain.rbegin(), plain.rend(), [&](const RollMark& c) {
            return c.beat < beat - model::kPlaceSlack;
        });
        if (holding != plain.rend()) {
            if (!holding->text.empty()) own.text += ": " + holding->text;
            own.known = holding->known;
        }
        chords.insert(at, std::move(own));
    }
}

// The strip's rows for a take with a context: the second one is the take's;
// in the written view of a following take the first is, and the shading, the
// spelling and the key button read it.
void loadTakeContext(RollModel& m, const model::Take& take) {
    std::vector<RollMark> chords;
    std::vector<RollKeySpan> keys;
    takeContext(take, m.itemPosition, -kAround, m.itemLength, chords, keys);
    if (m.following && m.written) {
        m.otherChords = std::exchange(m.chords, std::move(chords));
        m.keys = std::move(keys);
        m.rowLabel = "take";
        m.otherLabel = "song";
        m.chordsEnd = m.itemLength;
    } else {
        m.otherChords = std::move(chords);
        m.rowLabel = "song";
        m.otherLabel = "take";
        m.otherEnd = m.itemLength;
    }
}

// The lanes of a clip's take and its take FX: each visible envelope, and each
// parameter a modulation route shows, which has the curve of the envelope on
// it, hidden or not, as on the timeline.
void loadEnvLanes(RollModel& m, const model::Session& session, const MidiOwner& owner,
                  const RollOptions& options) {
    const std::vector<model::Id>& chain = owner.take->chain;
    std::vector<std::pair<std::tuple<int, std::uint32_t>, RollEnvLane>> lanes;
    const auto add = [&](const model::EnvTarget& target, model::Id id, const model::Envelope* env) {
        model::Envelope probe;
        probe.target = target;
        const bool take = target.object == *owner.takeId;
        const auto at = std::ranges::find(chain, target.object);
        if (!take && at == chain.end()) return;
        std::optional<views::EnvScale> scale;
        if (take)
            scale = views::envScale(env ? *env : probe);
        else if (options.pluginScale)
            scale = options.pluginScale(env ? *env : probe);
        if (!scale) return;
        RollEnvLane lane;
        lane.modOnly = !env;
        lane.env = id;
        lane.target = target;
        lane.envelope = env ? *env : probe;
        lane.scale = *scale;
        lane.fallback = views::targetValue(session, target, *scale);
        lane.title = take ? views::envTitle(lane.envelope) + " (take)"
                          : views::envTitle(lane.envelope, session, &*scale);
        const int order =
            take ? views::envOrder(lane.envelope) : 100 + static_cast<int>(at - chain.begin());
        lanes.push_back(
            {{order, env ? id.n : std::numeric_limits<std::uint32_t>::max()}, std::move(lane)});
    };
    const auto shown = [&](const model::EnvTarget& target) {
        return std::ranges::any_of(lanes, [&](const auto& l) { return l.second.target == target; });
    };
    for (const auto& e : session.envelopes)
        if (e.value->visible) add(e.value->target, e.id, e.value.get());
    for (const auto& route : session.modulations) {
        const model::EnvTarget& target = route.value->target;
        if (!route.value->lane || target.object.kind != model::Kind::Fx || shown(target)) continue;
        model::Id id;
        const model::Envelope* hidden = nullptr;
        for (const auto& e : session.envelopes)
            if (e.value->target == target) {
                id = e.id;
                hidden = e.value.get();
            }
        add(target, id, hidden);
    }
    std::ranges::sort(lanes, {}, &decltype(lanes)::value_type::first);
    for (auto& lane : lanes) m.envLanes.push_back(std::move(lane.second));
}

void loadWave(RollModel& m, const model::Session& s, const MidiOwner& owner,
              const std::filesystem::path& mediaDir) {
    const std::filesystem::path path(owner.audio->path);
    RollModel::Wave wave;
    wave.take = *owner.take;
    wave.hash = owner.audio->hash;
    wave.path = path.is_absolute() ? path : mediaDir / path;
    wave.gain = static_cast<float>(std::pow(10.0, (owner.clip->gainDb + owner.take->gainDb) / 20));
    wave.window = model::clipWindow(s, *owner.clip, *owner.take);
    const double seconds = model::contentPlayed(s, *owner.clip, *owner.take);
    const double loop = model::loopSeconds(s, *owner.clip, *owner.take);
    for (const views::WarpPlace& place : views::warpPlaces(*owner.take, seconds, loop))
        for (const double at : wave.window.all(wave.window.wrapped(place.at)))
            if (at > 0 && at < owner.clip->length) wave.marks.push_back({place, at});
    wave.label = owner.take->name;
    if (wave.label.empty()) {
        const auto at = std::ranges::find(owner.clip->takes, *owner.takeId);
        wave.label = "Take " + std::to_string(at - owner.clip->takes.begin() + 1);
    }
    m.wave = std::move(wave);
}

}  // namespace

Result<RollModel> loadRoll(const model::Session& session, const std::string& item,
                           const RollOptions& options) {
    const auto id = model::Id::parse(item);
    const auto owner = midiOwner(session, item);
    if (!id || !owner) return Error("gui.midi", "no MIDI source", "/item");
    RollModel m;
    m.item = item;
    m.clip = owner->clip != nullptr;
    m.audio = owner->audio != nullptr;
    m.written = options.written;
    if (m.clip) {
        m.itemLength = owner->clip->length;
        loadEnvLanes(m, session, *owner, options);
    } else {
        m.itemPosition = model::itemSpan(session, *owner->item).startBeat;
        m.itemLength = model::itemLengthBeats(session, *owner->item);
    }
    if (m.audio) {
        loadWave(m, session, *owner, options.mediaDir);
        return m;
    }
    m.frameShift = rollFrameShift(*owner);
    loadNotes(m, *owner, options.ccNumber);
    const auto held = std::make_shared<const model::Session>(session);  // shares its storage
    loadPlaces(m, held, *owner, *id);
    if (!m.clip && owner->take->follow != model::ClipFollow::None)
        loadSounding(m, held, *owner, *id, options.pass);
    loadBars(m, session.timeMap);
    if (m.clip)
        loadClipContext(m, session, *owner->clip);
    else
        loadSongContext(m, session);
    if (!m.clip && !owner->take->context.empty()) loadTakeContext(m, *owner->take);
    return m;
}

std::string rollTitle(const model::Session& session, const MidiOwner& owner) {
    // An unnamed one by views::objectName's words, which say its track.
    const std::string track = views::objectName(session, owner.track);
    if (owner.clip) {
        const std::string& name = owner.clip->name;
        const std::string kind = owner.audio ? "" : " · clip";
        return (name.empty() ? views::objectName(session, owner.id) : track + " — " + name) + kind;
    }
    const std::string label = views::Lanes::itemLabel(session, *owner.item);
    if (label.empty()) return views::objectName(session, owner.id);
    return label == track ? label : track + " — " + label;
}

std::string rollDetails(const model::Session& session, const MidiOwner& owner, const RollModel& m) {
    if (m.audio) {
        char seconds[32];
        std::snprintf(seconds, sizeof seconds, "%.2f s", owner.clip->length);
        return std::string("clip · ") + seconds;
    }
    std::string text = std::to_string(m.notes.size()) + (m.notes.size() == 1 ? " note" : " notes");
    if (m.pressure) text += " · Finger pressure";
    // "follows D major → E minor" (its own key at the item's start, the
    // song's there), or "written in D major".
    if (m.following) {
        const model::Take& take = *owner.take;
        const auto words = [](const model::ContextPoint* key) {
            return key ? model::keyWords(*key) : std::string("no key");
        };
        const std::string own = words(
            model::contextKeyPointAt(take.context, model::contextBeatOf(take, take.startOffset)));
        if (m.written) {
            text += " · written in " + own;
        } else {
            const auto song = model::keyPointAt(session, m.itemPosition);
            text += " · follows " + own + " " + std::string(views::kFollowMark) + " " +
                    words(song ? session.context.find(*song) : nullptr);
        }
    }
    // The notes outside the key as the view draws them, the key named when
    // one holds over them all.
    std::size_t outside = 0;
    std::optional<harmony::Key> key;
    bool one = true;
    for (std::size_t i = 0; i < m.notes.size(); ++i) {
        RollNote n = m.notes[i];
        n.pitch = m.drawnPitch(i, n);
        if (!m.outsideKey(n)) continue;
        const auto here = m.keyAt(m.itemPosition + n.start);
        one = one && (!key || key == here);
        key = here;
        ++outside;
    }
    if (outside > 0) {
        std::string scale(harmony::scaleName(key->scale));
        std::ranges::replace(scale, '_', ' ');
        text += " · " + std::to_string(outside) + " outside " +
                (one ? harmony::printPitchClass(key->tonic) + " " + scale : std::string("the key"));
    }
    return text;
}

// The span holding at a project beat; none before the first.
const RollKeySpan* RollModel::spanAt(double projectBeat) const {
    const auto next = std::ranges::upper_bound(keys, projectBeat, {}, &RollKeySpan::beat);
    return next == keys.begin() ? nullptr : &*std::prev(next);
}

std::optional<harmony::Key> RollModel::keyAt(double projectBeat) const {
    const RollKeySpan* span = spanAt(projectBeat);
    return span ? span->key : std::nullopt;
}

bool RollModel::outsideKey(const RollNote& note) const {
    if (note.channel == 10) return false;  // General MIDI drums
    const RollKeySpan* span = spanAt(itemPosition + note.start);
    return span && span->key && !(span->scale >> (((note.pitch % 12) + 12) % 12) & 1u);
}

std::optional<int> RollModel::soundingPitch(std::size_t i, const RollNote& n) const {
    if (!following || i >= sounds.size() || i >= notes.size() || sounds[i].pitch < 0)
        return std::nullopt;
    const RollNote& stored = notes[i];
    if (n.pitch == stored.pitch && n.start == stored.start && n.channel == stored.channel)
        return sounds[i].pitch;
    // A preview: the note as it would be, at the place it would start (the start rule).
    if (!soundsAt) return std::nullopt;
    return soundsAt(n.pitch, n.channel, itemPosition + n.start + sounds[i].shift);
}

std::optional<harmony::Key> RollModel::degreeKeyAt(std::size_t i, double projectBeat) const {
    if (!following || !writtenKeyAt) return keyAt(projectBeat);
    return writtenKeyAt(projectBeat + shiftOf(i));
}

harmony::Place RollModel::heardPlace(double rollBeat, double shift) const {
    return songPlace ? songPlace(itemPosition + rollBeat + shift) : harmony::Place{};
}

harmony::Place RollModel::namePlace(std::size_t i, const RollNote& n) const {
    if (soundingView()) return heardPlace(n.start, shiftOf(i));
    return writtenPlace ? writtenPlace(n.start) : harmony::Place{};
}

int RollModel::drawnPitch(std::size_t i, const RollNote& n) const {
    if (!soundingView()) return n.pitch;
    return soundingPitch(i, n).value_or(n.pitch);
}

bool RollModel::outsideItem(std::size_t i, const RollNote& n) const {
    if (following && i < sounds.size() && sounds[i].pitch >= 0) return !sounds[i].heard;
    constexpr double kSlack = 1e-9;
    return n.start + n.length <= kSlack || n.start >= itemLength - kSlack;
}

std::string RollModel::heldTakeChord(double beat) const {
    std::string out = "r";
    for (const RollMark& m : rowLabel == "take" ? chords : otherChords) {
        if (m.keyOnly || std::abs(m.beat - beat) >= 1e-6) continue;
        std::string chord = m.text.substr(std::min(m.keyPrefix, m.text.size()));
        if (!chord.empty()) out = std::move(chord);
    }
    return out;
}

std::optional<int> RollModel::outlinePitch(std::size_t i, const RollNote& n) const {
    // A note not heard has no outline: it is drawn dim instead.
    if (i < sounds.size() && !sounds[i].heard) return std::nullopt;
    const auto heard = soundingPitch(i, n);
    if (!heard || *heard == n.pitch) return std::nullopt;
    return soundingView() ? n.pitch : *heard;
}

std::pair<double, double> RollModel::Wave::passOf(double at, double length) const {
    if (!window.looping || window.begins || window.length <= 0) return {0, length};
    const double start = std::floor(at / window.length) * window.length;
    return {start, std::min(start + window.length, length)};
}

double RollState::audioGrid() const { return timeStep(pixelsPerBeat, 20); }

double RollState::snapBeat(double itemBeat) const {
    // An audio clip's axis is seconds: its grid is in seconds, set by the
    // zoom (audioGrid), not the project's beats.
    if (snap && audio) return std::round(itemBeat / audioGrid()) * audioGrid();
    if (!snap || grid <= 0) return itemBeat;
    return lines(grid).nearestLine(itemPosition + itemBeat) - itemPosition;
}

}  // namespace supple::gui

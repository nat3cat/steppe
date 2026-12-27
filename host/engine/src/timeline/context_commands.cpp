// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// key.*, chord.* and context.*: the song's keys and chords (ADR-0095). In beats, rounded to 1/960.
#include <algorithm>
#include <cmath>
#include <map>

#include "commands/command_helpers.h"
#include "supple/harmony/harmony.h"
#include "supple/model/active_take.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "timeline/lead_sheet.h"

namespace supple::engine {
namespace {

using model::ContextPoint;
using model::ContextType;

// The grid the lead sheet and the notation use: the MIDI sequence's ppq.
double grid(double beat) { return std::round(beat * 960.0) / 960.0; }

struct KeySetArgs {
    double at = 0;
    std::optional<std::string> tonic, scale;
    std::optional<double> to;
};

struct ChordSetArgs {
    double at = 0;
    std::optional<std::string> symbol;
    std::optional<double> to;
};

struct AtArgs {
    double at = 0;
};

struct ContextAtArgs {
    std::optional<double> at;
    std::optional<std::int64_t> bar;
};

struct ContextGetArgs {
    std::optional<double> from, to;
};

struct WriteArgs {
    std::string text;
};

struct WriteResult {
    std::int64_t firstBar = 1, lastBar = 1, added = 0, replaced = 0, removed = 0, unchanged = 0;
};

struct KeyInfo {
    std::string id, tonic, scale;
    double fromBeat = 0;
    bool known = true;
};

struct ChordInfo {
    std::string id, symbol;
    double fromBeat = 0;
    bool known = true;
};

struct SectionInfo {
    std::string id, name;
    double start = 0, end = 0;
};

struct ContextAtResult {
    double beat = 0;
    std::int64_t bar = 1;
    double beatInBar = 1;
    std::optional<KeyInfo> key;
    std::optional<ChordInfo> chord;
    std::optional<SectionInfo> section;
};

struct PointRow {
    std::string id, type;
    double beat = 0;
    std::int64_t bar = 1;
    std::optional<std::string> tonic, scale, symbol;
};

struct ContextGetResult {
    std::vector<PointRow> points;
    std::optional<std::string> text;  // the lead sheet over the range
    std::optional<KeyInfo> key;       // what holds at `from`
    std::optional<ChordInfo> chord;
};

std::optional<Id> pointAt(const model::Session& s, ContextType type, double beat) {
    for (const auto& e : s.context)
        if (e.value->type == type && std::abs(e.value->beat - beat) < 1e-9) return e.id;
    return std::nullopt;
}

std::size_t countOf(const model::Session& s, ContextType type) {
    return static_cast<std::size_t>(std::count_if(
        s.context.begin(), s.context.end(), [&](const auto& e) { return e.value->type == type; }));
}

Error noPoint(ContextType type, double at) {
    return Error("context.no_point",
                 std::string("no ") + (type == ContextType::Key ? "key" : "chord") +
                     " point at beat " + json::formatDouble(at),
                 "/at", "use context.get to see where the points are");
}

std::string scaleList() {
    std::string out;
    for (auto scale : harmony::allScales()) {
        if (!out.empty()) out += ", ";
        out += harmony::scaleName(scale);
    }
    return out;
}

// A tonic whose scale needs no double accidental and sounds the same, for the hint.
std::string enharmonic(const harmony::PitchClass& tonic, harmony::Scale scale) {
    for (char letter : std::string("CDEFGAB"))
        for (int accidental : {0, 1, -1}) {
            const harmony::PitchClass candidate{letter, accidental};
            if (harmony::pitchClassNumber(candidate) == harmony::pitchClassNumber(tonic) &&
                harmony::keySupported({candidate, scale}))
                return harmony::printPitchClass(candidate);
        }
    return {};
}

const char* typeName(ContextType type) { return type == ContextType::Key ? "key" : "chord"; }

// Changes the point of `type` at `at`, and moves it to `to` when given; without one there,
// adds it. `fill` writes what the command gives into the point (the bool: one was there).
template <class Fill>
Result<IdResult> setPoint(const model::Session& s, model::EditTxn& txn, ContextType type, double at,
                          std::optional<double> to, Fill fill) {
    const std::string what = typeName(type);
    at = grid(at);
    const auto existing = pointAt(s, type, at);
    if (to && !existing) return noPoint(type, at);
    ContextPoint point;
    point.type = type;
    point.beat = at;
    if (existing) point = *s.context.find(*existing);
    SUPPLE_TRY(fill(point, existing.has_value()));
    if (to) {
        point.beat = grid(*to);
        if (point.beat != at && pointAt(s, type, point.beat))
            return Error(
                "context.occupied",
                "a " + what + " point is already at beat " + json::formatDouble(point.beat), "/to",
                "remove it first (" + what + ".remove) or pick another beat");
    }
    if (existing) {
        txn.put(*existing, std::move(point));
        return IdResult{existing->str()};
    }
    if (countOf(s, type) >= model::kMaxContextPoints)
        return Error("context.limit",
                     "a project holds at most " + std::to_string(model::kMaxContextPoints) + " " +
                         what + " points",
                     "/at", "remove points you no longer need");
    return IdResult{txn.create(std::move(point)).str()};
}

Status fillKey(ContextPoint& p, const std::optional<std::string>& tonicText,
               const std::optional<std::string>& scaleText) {
    if (tonicText) {
        const auto tonic = harmony::parsePitchClass(*tonicText);
        if (!tonic)
            return Error("key.tonic", "'" + *tonicText + "' is not a pitch class", "/tonic",
                         "use a letter and at most one # or b: C, Eb, F#");
        p.tonic = harmony::printPitchClass(*tonic);
    }
    if (scaleText) {
        const auto scale = harmony::parseScale(*scaleText);
        if (!scale)
            return Error("scale.unknown", "'" + *scaleText + "' is not a scale", "/scale",
                         "scales: " + scaleList());
        p.scale = std::string(harmony::scaleName(*scale));
    }
    if (p.tonic.empty() || p.scale.empty())
        return Error("key.args", "a new key point needs a tonic and a scale", "/tonic",
                     "give both, for example {\"tonic\":\"Eb\",\"scale\":\"major\"}");
    const auto key = model::parseKey(p);
    if (!key)  // an existing point from a later build, changed only in part
        return Error("scale.unknown", "'" + p.scale + "' is not a scale this build knows", "/scale",
                     "scales: " + scaleList());
    if (harmony::keySupported(*key)) return {};
    const std::string other = enharmonic(key->tonic, key->scale);
    return Error(
        "key.unsupported", p.tonic + " " + p.scale + " needs a double accidental", "/tonic",
        other.empty() ? "pick another tonic" : "use the enharmonic key: " + other + " " + p.scale);
}

Status fillChord(ContextPoint& p, bool existing, const std::optional<std::string>& symbol) {
    if (!symbol) {
        if (existing) return {};
        return Error("chord.args", "a new chord point needs a symbol", "/symbol",
                     "give one, for example {\"symbol\":\"Cm7\"}");
    }
    p.symbol.clear();
    if (symbol->empty()) return {};
    auto chord = harmony::parseChord(*symbol);
    if (!chord) return std::move(chord).error().at("/symbol");
    p.symbol = harmony::printChord(*chord);
    return {};
}

Result<IdResult> keySet(const model::Session& s, model::EditTxn& txn, const KeySetArgs& a) {
    return setPoint(s, txn, ContextType::Key, a.at, a.to,
                    [&](ContextPoint& p, bool) { return fillKey(p, a.tonic, a.scale); });
}
Result<IdResult> chordSet(const model::Session& s, model::EditTxn& txn, const ChordSetArgs& a) {
    return setPoint(s, txn, ContextType::Chord, a.at, a.to, [&](ContextPoint& p, bool existing) {
        return fillChord(p, existing, a.symbol);
    });
}

Status removePoint(const model::Session& s, model::EditTxn& txn, ContextType type, double at) {
    at = grid(at);
    const auto id = pointAt(s, type, at);
    if (!id) return noPoint(type, at);
    txn.remove<ContextPoint>(*id);
    return {};
}

KeyInfo keyInfo(Id id, const ContextPoint& p) {
    return KeyInfo{id.str(), p.tonic, p.scale, p.beat, model::parseKey(p).has_value()};
}

ChordInfo chordInfo(Id id, const ContextPoint& p) {
    return ChordInfo{id.str(), p.symbol, p.beat, model::parseChordPoint(p).has_value()};
}

std::int64_t barOf(const model::Session& s, double beat) { return s.timeMap->barBeat(beat).bar; }

void fillHolding(const model::Session& s, double beat, std::optional<KeyInfo>& key,
                 std::optional<ChordInfo>& chord) {
    if (const auto id = model::keyPointAt(s, beat))
        if (const auto* p = s.context.find(*id)) key = keyInfo(*id, *p);
    if (const auto id = model::chordPointAt(s, beat))
        if (const auto* p = s.context.find(*id); p && !p->symbol.empty())
            chord = chordInfo(*id, *p);  // an empty symbol is "no chord from here"
}

auto keyInfoSchema() {
    return schema::object<KeyInfo>("context_key")
        .field("id", &KeyInfo::id)
        .field("tonic", &KeyInfo::tonic)
        .field("scale", &KeyInfo::scale)
        .field("from_beat", &KeyInfo::fromBeat)
        .field("known", &KeyInfo::known)
        .build();
}

auto chordInfoSchema() {
    return schema::object<ChordInfo>("context_chord")
        .field("id", &ChordInfo::id)
        .field("symbol", &ChordInfo::symbol)
        .field("from_beat", &ChordInfo::fromBeat)
        .field("known", &ChordInfo::known)
        .build();
}

// Each following item with a heard note that has no key to read at its place, since
// such a note sounds as written without another trace.
void warnFollowingNoKey(Context& ctx, const model::Session& after) {
    for (const auto& e : after.items) {
        const model::Item& it = *e.value;
        const model::Take* tk = model::activeTake(after, &it);
        if (!tk || tk->follow == model::ClipFollow::None) continue;
        std::int64_t count = 0;
        double first = 0;
        for (const model::SoundingNote& h : model::soundingNotes(after, e.id, -1e18, 1e18)) {
            if (h.channel == 9 || h.sounds.by != harmony::FollowedBy::Copy) continue;
            const double beat = std::max(h.songBeat, model::itemSpan(after, it).startBeat);
            if (count++ == 0 || beat < first) first = beat;
        }
        if (count > 0)
            ctx.warn("context.no_key",
                     e.id.str() + " follows the context, and " + std::to_string(count) +
                         " of its heard notes have no key to read from bar " +
                         std::to_string(after.timeMap->barBeat(first).bar) +
                         ": they sound as written (write a key with key.set or context.write)",
                     "/");
    }
}

void addKeySet(cmd::Registry& registry) {
    Command<KeySetArgs, IdResult> c("key.set", Kind::Edit);
    c.summary = "Set the key from a beat: tonic and scale.";
    c.description =
        "Adds a key point at `at` (project beats, rounded to 1/960) or changes the one "
        "there. `to` moves the point at `at` to another beat and keeps its id. tonic is a "
        "letter and at most one # or b (Eb, F#); scale is one of: " +
        scaleList() +
        ". A key that needs a double accidental (G# major) is refused: use the "
        "enharmonic one (Ab major). Notation, the piano roll and midi.edit read it.";
    c.tags = {"context"};
    c.args = schema::object<KeySetArgs>("key_set_args")
                 .field("at", &KeySetArgs::at, schema::number().min(0))
                 .field("tonic", &KeySetArgs::tonic)
                 .field("scale", &KeySetArgs::scale)
                 .field("to", &KeySetArgs::to, schema::number().min(0))
                 .build();
    c.result = idResultSchema();
    c.examples = {{"E-flat major from the start", j(R"({"at":0,"tonic":"Eb","scale":"major"})"),
                   j(R"({"id":"cx_1"})"), "empty"}};
    c.sets = cmd::Sets::Values;
    c.run = [](const KeySetArgs& a, Context& ctx) -> Result<IdResult> {
        auto set = keySet(app(ctx).view(), app(ctx).txn(), a);
        if (set) warnFollowingNoKey(ctx, app(ctx).view());
        return set;
    };
    addChecked(registry, std::move(c));
}

void addKeyRemove(cmd::Registry& registry) {
    Command<AtArgs, Empty> c("key.remove", Kind::Edit);
    c.summary = "Remove the key point at a beat.";
    c.tags = {"context"};
    c.args = schema::object<AtArgs>("key_remove_args")
                 .field("at", &AtArgs::at, schema::number().min(0))
                 .build();
    c.examples = {{"Remove the key at the start", j(R"({"at":0})"), j("{}"), "song_with_context"}};
    c.run = [](const AtArgs& a, Context& ctx) -> Result<Empty> {
        SUPPLE_TRY(removePoint(app(ctx).view(), app(ctx).txn(), ContextType::Key, a.at));
        warnFollowingNoKey(ctx, app(ctx).view());
        return Empty{};
    };
    addChecked(registry, std::move(c));
}

void addChordSet(cmd::Registry& registry) {
    Command<ChordSetArgs, IdResult> c("chord.set", Kind::Edit);
    c.summary = "Set the chord from a beat; \"\" ends it.";
    c.description =
        "Adds a chord point at `at` (project beats, rounded to 1/960) or changes the one "
        "there. `to` moves the point at `at` to another beat and keeps its id. symbol is "
        "the notation's chord grammar: a root, a quality and an optional /bass (Cm7, Bb, "
        "F#7#9, C/E); an empty symbol means no chord from here. The symbol is stored in "
        "canonical form (Cmin7 becomes Cm7).";
    c.tags = {"context"};
    c.args = schema::object<ChordSetArgs>("chord_set_args")
                 .field("at", &ChordSetArgs::at, schema::number().min(0))
                 .field("symbol", &ChordSetArgs::symbol)
                 .field("to", &ChordSetArgs::to, schema::number().min(0))
                 .build();
    c.result = idResultSchema();
    c.examples = {{"C minor seventh at bar 2", j(R"({"at":4,"symbol":"Cm7"})"),
                   j(R"({"id":"cx_1"})"), "empty"}};
    c.sets = cmd::Sets::Values;
    c.run = [](const ChordSetArgs& a, Context& ctx) -> Result<IdResult> {
        auto set = chordSet(app(ctx).view(), app(ctx).txn(), a);
        if (set) warnFollowingNoKey(ctx, app(ctx).view());
        return set;
    };
    addChecked(registry, std::move(c));
}

void addChordRemove(cmd::Registry& registry) {
    Command<AtArgs, Empty> c("chord.remove", Kind::Edit);
    c.summary = "Remove the chord point at a beat.";
    c.tags = {"context"};
    c.args = schema::object<AtArgs>("chord_remove_args")
                 .field("at", &AtArgs::at, schema::number().min(0))
                 .build();
    c.examples = {
        {"Remove the chord at the start", j(R"({"at":0})"), j("{}"), "song_with_context"}};
    c.run = [](const AtArgs& a, Context& ctx) -> Result<Empty> {
        SUPPLE_TRY(removePoint(app(ctx).view(), app(ctx).txn(), ContextType::Chord, a.at));
        warnFollowingNoKey(ctx, app(ctx).view());
        return Empty{};
    };
    addChecked(registry, std::move(c));
}

Result<ContextAtResult> contextAt(const ContextAtArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    if (!a.at == !a.bar)
        return Error("context.args", "give at or bar, one of them", "/at",
                     "for example {\"bar\":5} or {\"at\":16}");
    const double beat = beatsOf(s, a.at, a.bar);
    ContextAtResult r;
    r.beat = beat;
    const auto bb = s.timeMap->barBeat(beat);
    r.bar = bb.bar;
    r.beatInBar = bb.beat + bb.fraction;
    fillHolding(s, beat, r.key, r.chord);
    if (const auto id = model::sectionAt(s, beat)) {
        const auto* region = s.regions.find(*id);
        const auto inBeats = [&](double pos) {
            return region->timebase == model::Timebase::Time ? s.timeMap->beatAt(pos) : pos;
        };
        r.section =
            SectionInfo{id->str(), region->name, inBeats(region->start), inBeats(region->end)};
    }
    return r;
}

void addContextAt(cmd::Registry& registry) {
    Command<ContextAtArgs, ContextAtResult> c("context.at", Kind::Query);
    c.summary = "What key, chord and section hold at a beat or bar.";
    c.description =
        "Give `at` (project beats) or `bar` (1-based). The key and chord are the last "
        "points at or before it; a section is a region with section true that covers "
        "it (the latest start wins). known false means the point is there but its scale "
        "or chord symbol is not one this build reads.";
    c.tags = {"context"};
    c.args = schema::object<ContextAtArgs>("context_at_args")
                 .field("at", &ContextAtArgs::at, schema::number().min(0))
                 .field("bar", &ContextAtArgs::bar, schema::integerOf<std::int64_t>().min(1))
                 .build();
    c.result = schema::object<ContextAtResult>("context_at")
                   .field("beat", &ContextAtResult::beat)
                   .field("bar", &ContextAtResult::bar)
                   .field("beat_in_bar", &ContextAtResult::beatInBar)
                   .field("key", &ContextAtResult::key, keyInfoSchema())
                   .field("chord", &ContextAtResult::chord, chordInfoSchema())
                   .field("section", &ContextAtResult::section,
                          schema::object<SectionInfo>("context_section")
                              .field("id", &SectionInfo::id)
                              .field("name", &SectionInfo::name)
                              .field("start", &SectionInfo::start)
                              .field("end", &SectionInfo::end)
                              .build())
                   .build();
    c.examples = {{"At bar 2", j(R"({"bar":2})"), j(R"({"beat":4,"bar":2,"beat_in_bar":1,
                             "key":{"id":"cx_1","tonic":"Eb","scale":"major","from_beat":0,"known":true},
                             "chord":{"id":"cx_3","symbol":"Cm7","from_beat":4,"known":true},
                             "section":{"id":"rg_1","name":"Verse","start":0,"end":8}})"),
                   "song_with_context"}};
    c.run = contextAt;
    addChecked(registry, std::move(c));
}

Result<ContextGetResult> contextGet(const ContextGetArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    const double from = a.from.value_or(0);
    ContextGetResult out;
    std::vector<std::pair<double, Id>> rows;
    for (const auto& e : s.context) {
        const double beat = e.value->beat;
        if (beat < from || (a.to && beat > *a.to)) continue;
        rows.push_back({beat, e.id});
    }
    std::sort(rows.begin(), rows.end());
    for (const auto& [beat, id] : rows) {
        const ContextPoint& p = *s.context.find(id);
        PointRow row;
        row.id = id.str();
        row.type = p.type == ContextType::Key ? "key" : "chord";
        row.beat = beat;
        row.bar = barOf(s, beat);
        if (p.type == ContextType::Key) {
            row.tonic = p.tonic;
            row.scale = p.scale;
        } else {
            row.symbol = p.symbol;
        }
        out.points.push_back(std::move(row));
    }
    fillHolding(s, from, out.key, out.chord);
    int firstBar = static_cast<int>(barOf(s, from)), lastBar = firstBar;
    bool any = a.to.has_value();
    if (a.to) {
        lastBar = static_cast<int>(barOf(s, *a.to));
        if (*a.to > from && grid(s.timeMap->beatOfBar(lastBar)) == grid(*a.to)) --lastBar;
    } else if (!rows.empty()) {
        any = true;
        lastBar = static_cast<int>(barOf(s, rows.back().first));
    }
    lastBar = std::max(lastBar, firstBar);
    if (any) {
        if (lastBar - firstBar >= detail::kLeadSheetMaxBars)
            return Error(
                "context.too_long",
                "the range covers more than " + std::to_string(detail::kLeadSheetMaxBars) + " bars",
                "/to", "ask for a narrower range with from and to");
        out.text = detail::printLeadSheet(s, firstBar, lastBar);
    }
    return out;
}

void addContextGet(cmd::Registry& registry) {
    Command<ContextGetArgs, ContextGetResult> c("context.get", Kind::Query);
    c.summary = "List the key and chord points in a range of beats.";
    c.description =
        "Points from `from` (default 0) to `to` (default: the end), by beat, with the "
        "key and chord that hold at `from`, and `text`: the same as a lead sheet in "
        "project bars, one line per bar, for context.write. In it `{Cm7}:h` is a chord "
        "point at the cursor, `r:h` a chord point with no chord, `~:h` a hold (no "
        "point), `key Eb major` a key point at the cursor; a bar's durations fill the "
        "bar. The bars run from the one holding `from` to the one holding `to` "
        "(exclusive when `to` is a bar line), or to the last point.";
    c.tags = {"context"};
    c.args = schema::object<ContextGetArgs>("context_get_args")
                 .field("from", &ContextGetArgs::from, schema::number().min(0))
                 .field("to", &ContextGetArgs::to, schema::number().min(0))
                 .build();
    c.result = schema::object<ContextGetResult>("context_get")
                   .field("text", &ContextGetResult::text)
                   .field("points", &ContextGetResult::points,
                          schema::arrayOf(schema::object<PointRow>("context_point_row")
                                              .field("id", &PointRow::id)
                                              .field("type", &PointRow::type)
                                              .field("beat", &PointRow::beat)
                                              .field("bar", &PointRow::bar)
                                              .field("tonic", &PointRow::tonic)
                                              .field("scale", &PointRow::scale)
                                              .field("symbol", &PointRow::symbol)
                                              .build()))
                   .field("key", &ContextGetResult::key, keyInfoSchema())
                   .field("chord", &ContextGetResult::chord, chordInfoSchema())
                   .build();
    c.examples = {{"Nothing yet", j("{}"), j(R"({"points":[]})"), "empty"}};
    c.run = contextGet;
    addChecked(registry, std::move(c));
}

// context.write: the difference between a lead sheet and the points its bars hold.
class SheetWriter {
  public:
    SheetWriter(EngineApp& app, const detail::LeadSheet& sheet)
        : app_(app), s_(app.view()), sheet_(sheet) {}

    // Removes come first, then the rest in time order, each recorded as the command
    // that does it, so a merge replays those and not the text.
    Result<WriteResult> run() {
        compare();
        SUPPLE_TRY(checkLimit());
        for (const auto& [beat, type] : removes_) {
            SUPPLE_TRY(removePoint(s_, app_.txn(), type, beat));
            app_.history().record(std::string(typeName(type)) + ".remove",
                                  json::Value::object({{"at", beat}}));
        }
        for (const detail::LeadPoint* point : sets_) SUPPLE_TRY(set(*point));
        return out_;
    }

  private:
    using Place = std::pair<ContextType, long long>;
    static Place place(ContextType type, double beat) { return {type, std::llround(beat * 960.0)}; }

    void compare() {
        std::map<Place, Id> there;
        for (const auto& e : s_.context)
            if (e.value->beat >= sheet_.fromBeat - 1e-9 && e.value->beat < sheet_.toBeat - 1e-9)
                there[place(e.value->type, e.value->beat)] = e.id;
        out_.firstBar = sheet_.firstBar;
        out_.lastBar = sheet_.lastBar;
        for (const detail::LeadPoint& p : sheet_.points) {
            const auto found = there.find(place(p.type, p.beat));
            if (found == there.end()) {
                ++added_[p.type];
                ++out_.added;
                sets_.push_back(&p);
                continue;
            }
            const ContextPoint& old = *s_.context.find(found->second);
            there.erase(found);
            if (p.type == ContextType::Key ? old.tonic == p.tonic && old.scale == p.scale
                                           : old.symbol == p.symbol) {
                ++out_.unchanged;
            } else {
                ++out_.replaced;
                sets_.push_back(&p);
            }
        }
        for (const auto& [at, id] : there)
            removes_.push_back({s_.context.find(id)->beat, at.first});
        std::sort(removes_.begin(), removes_.end());
        out_.removed = static_cast<std::int64_t>(removes_.size());
    }

    Status checkLimit() const {
        for (const ContextType type : {ContextType::Key, ContextType::Chord}) {
            const auto removed = std::count_if(removes_.begin(), removes_.end(),
                                               [&](const auto& r) { return r.second == type; });
            const auto added = added_.find(type);
            const auto total = static_cast<std::int64_t>(countOf(s_, type)) - removed +
                               (added == added_.end() ? 0 : added->second);
            if (total > static_cast<std::int64_t>(model::kMaxContextPoints))
                return Error("context.limit",
                             "the write would leave " + std::to_string(total) + " " +
                                 typeName(type) + " points; a project holds at most " +
                                 std::to_string(model::kMaxContextPoints),
                             "/text", "write fewer changes, or remove points first");
        }
        return {};
    }

    Status set(const detail::LeadPoint& p) {
        if (p.type == ContextType::Key) {
            SUPPLE_TRY(keySet(s_, app_.txn(), {p.beat, p.tonic, p.scale, {}}));
            app_.history().record(
                "key.set",
                json::Value::object({{"at", p.beat}, {"tonic", p.tonic}, {"scale", p.scale}}));
        } else {
            SUPPLE_TRY(chordSet(s_, app_.txn(), {p.beat, p.symbol, {}}));
            app_.history().record("chord.set",
                                  json::Value::object({{"at", p.beat}, {"symbol", p.symbol}}));
        }
        return {};
    }

    EngineApp& app_;
    const model::Session s_;
    const detail::LeadSheet& sheet_;
    WriteResult out_;
    std::map<ContextType, std::int64_t> added_;
    std::vector<const detail::LeadPoint*> sets_;
    std::vector<std::pair<double, ContextType>> removes_;
};

Result<WriteResult> contextWrite(const WriteArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    auto sheet = detail::parseLeadSheet(app.view(), a.text);
    if (!sheet) return std::move(sheet).error();
    auto done = SheetWriter(app, *sheet).run();
    if (done) warnFollowingNoKey(ctx, app.view());
    return done;
}

void addContextWrite(cmd::Registry& registry) {
    Command<WriteArgs, WriteResult> c("context.write", Kind::Edit);
    c.summary = "Write key and chord points from a lead sheet.";
    c.description =
        "text is context.get's lead sheet: one line per project bar, 'N: ' then "
        "{SYMBOL}:DUR (a chord point at the cursor), r:DUR (a chord point with no "
        "chord), ~:DUR (hold: no point) and 'key TONIC SCALE' (a key point at the "
        "cursor, no time), where DUR is the notation's duration (q, h., h+q, 480t) and a "
        "bar's durations must fill it. Bars run in order from the first named to the "
        "last, one per line or, as in notation, after a ; ('1: ... ; 2: ...') or after a "
        "| token ('1: ... | 2: ...', the number after | optional). The write is a diff over "
        "that span: points equal in beat and content are "
        "left alone (ids kept), points in the span the text omits are removed, the rest "
        "are added or replaced. History records the key.set, chord.set and remove "
        "operations it came to, so branches that write different bars merge. Keys and "
        "chords both follow the text: to leave the key alone, include it. Errors name "
        "the bar; nothing is changed when one occurs.";
    c.tags = {"context"};
    c.args =
        schema::object<WriteArgs>("context_write_args").field("text", &WriteArgs::text).build();
    c.result = schema::object<WriteResult>("context_write")
                   .field("first_bar", &WriteResult::firstBar)
                   .field("last_bar", &WriteResult::lastBar)
                   .field("added", &WriteResult::added)
                   .field("replaced", &WriteResult::replaced)
                   .field("removed", &WriteResult::removed)
                   .field("unchanged", &WriteResult::unchanged)
                   .build();
    c.examples = {{"Two bars of changes",
                   j(R"({"text":"1: key Eb major {Ebmaj7}:w\n2: {Cm7}:h {Fm7}:h\n"})"),
                   j(R"({"first_bar":1,"last_bar":2,"added":4,"replaced":0,"removed":0,
                             "unchanged":0})"),
                   "empty"}};
    c.sets = cmd::Sets::Together;
    c.run = contextWrite;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerContextCommands(cmd::Registry& registry) {
    addKeySet(registry);
    addKeyRemove(registry);
    addChordSet(registry);
    addChordRemove(registry);
    addContextAt(registry);
    addContextGet(registry);
    addContextWrite(registry);
}

}  // namespace supple::engine

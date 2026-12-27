// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// take.comp and take.comp.get (docs/specs/session-model.md#comps): a take stack comped into pieces,
// each playing one take, with a crossfade at every seam between takes. A comp is ordinary items:
// the seam is two items that overlap with a fade each, which both executors already sum.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <set>

#include "commands/command_helpers.h"
#include "commands/command_validation.h"
#include "commands/owner_args.h"
#include "items/comp_run.h"
#include "supple/model/comp.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {

struct SpanArg {
    double from = 0, to = 0;
    std::optional<std::string> take;
    std::optional<std::int64_t> index;
};

struct CompArgs {
    std::optional<std::string> item;
    std::optional<std::vector<std::string>> items;
    std::vector<SpanArg> spans;
    // Omitted (both): the seams the spans do not touch stay as they are, and the ones they make or
    // move take the run's crossfade. Given: every seam is rebuilt from them.
    std::optional<double> crossfade;
    std::optional<std::string> shape;
    bool bypassGroups = false;
};

struct WhichArgs {
    std::optional<std::string> item;
    std::optional<std::vector<std::string>> items;
};

struct PieceOut {
    std::string item;
    double from = 0, to = 0;
    std::string take;
    std::int64_t index = 0;
    std::string name;
    double fadeIn = 0, fadeOut = 0;
    std::string fadeInShape = "cos", fadeOutShape = "cos";
};
struct SeamOut {
    std::int64_t seam = 0;
    double at = 0;
    std::string left, right;
    double crossfade = 0;  // this seam's own, seconds: the longer of its two fades
    std::string shape = "cos";
};
// Another member of the named run's edit group: its comp, read like the named one.
struct MemberOut {
    std::string track;
    std::vector<PieceOut> pieces;
    double crossfade = model::kDefaultCompCrossfade;
    std::string shape = "cos";
    bool uniform = true;
    std::vector<SeamOut> differing;
};
// A group track the comp leaves alone: nothing over the run ("no_item"), or only one-take items,
// which have nothing to comp ("one_take").
struct SkippedOut {
    std::string track, reason;
};
struct CompResult {
    std::vector<PieceOut> pieces;
    double crossfade = model::kDefaultCompCrossfade;
    std::string shape = "cos";
    bool uniform = true;
    std::vector<SeamOut> differing;
    std::vector<MemberOut> members;
    std::vector<std::string> differingMembers;
    std::vector<SkippedOut> skippedTracks;
};

schema::Schema<PieceOut> pieceSchema() {
    return schema::object<PieceOut>("comp_piece")
        .field("item", &PieceOut::item)
        .field("from", &PieceOut::from, schema::number().unit(units::Unit::beats))
        .field("to", &PieceOut::to, schema::number().unit(units::Unit::beats))
        .field("take", &PieceOut::take)
        .field("index", &PieceOut::index)
        .field("name", &PieceOut::name)
        .field("fade_in", &PieceOut::fadeIn, schema::number().doc("Seconds."))
        .field("fade_out", &PieceOut::fadeOut, schema::number().doc("Seconds."))
        .field("fade_in_shape", &PieceOut::fadeInShape,
               schema::enumeration<std::string>({{"cos", "cos"}, {"linear", "linear"}}))
        .field("fade_out_shape", &PieceOut::fadeOutShape,
               schema::enumeration<std::string>({{"cos", "cos"}, {"linear", "linear"}}))
        .build();
}
schema::Schema<SeamOut> seamSchema() {
    return schema::object<SeamOut>("comp_seam")
        .field("seam", &SeamOut::seam, schema::integer().doc("0: between the first two pieces."))
        .field("at", &SeamOut::at, schema::number().unit(units::Unit::beats))
        .field("left", &SeamOut::left)
        .field("right", &SeamOut::right)
        .field("crossfade", &SeamOut::crossfade,
               schema::number().doc("This seam's own crossfade, seconds."))
        .field("crossfade_shape", &SeamOut::shape,
               schema::enumeration<std::string>({{"cos", "cos"}, {"linear", "linear"}}))
        .build();
}
schema::Schema<SkippedOut> skippedSchema() {
    return schema::object<SkippedOut>("comp_skipped")
        .field("track", &SkippedOut::track)
        .field("reason", &SkippedOut::reason,
               schema::enumeration<std::string>({{"no_item", "no_item"}, {"one_take", "one_take"}})
                   .doc("no_item: the track has no item over the comp. one_take: its items over "
                        "the comp have one take each, so there is nothing to comp; they are left "
                        "as they are."))
        .build();
}

schema::Schema<MemberOut> memberSchema() {
    return schema::object<MemberOut>("comp_member")
        .field("track", &MemberOut::track)
        .field("pieces", &MemberOut::pieces, schema::arrayOf(pieceSchema()))
        .field("crossfade", &MemberOut::crossfade, schema::number().doc("Seconds."))
        .field("crossfade_shape", &MemberOut::shape,
               schema::enumeration<std::string>({{"cos", "cos"}, {"linear", "linear"}}))
        .field("uniform", &MemberOut::uniform)
        .field("differing_seams", &MemberOut::differing, schema::arrayOf(seamSchema()))
        .build();
}
schema::Schema<CompResult> resultSchema() {
    return schema::object<CompResult>("comp_result")
        .field("pieces", &CompResult::pieces, schema::arrayOf(pieceSchema()))
        .field("crossfade", &CompResult::crossfade, schema::number().doc("Seconds."))
        .field("crossfade_shape", &CompResult::shape,
               schema::enumeration<std::string>({{"cos", "cos"}, {"linear", "linear"}}))
        .field("uniform", &CompResult::uniform)
        .field("differing_seams", &CompResult::differing, schema::arrayOf(seamSchema()))
        .field("members", &CompResult::members, schema::arrayOf(memberSchema()))
        .field("differing_members", &CompResult::differingMembers)
        .field("skipped_tracks", &CompResult::skippedTracks, schema::arrayOf(skippedSchema()))
        .build();
}

Result<std::pair<std::optional<Id>, std::vector<Id>>> whichPieces(
    const model::Session& s, const std::optional<std::string>& item,
    const std::optional<std::vector<std::string>>& items) {
    if (item.has_value() == items.has_value())
        return Error("comp.item", "give item or items, not both and not neither", "/item",
                     "item: any piece of the comp, or items: its pieces");
    const std::string instead =
        "a clip has no pieces to comp; lay it on the timeline first "
        "(item.add {clip})";
    std::pair<std::optional<Id>, std::vector<Id>> out;
    if (item) {
        SUPPLE_TRY(refuseClip(*item, "/item", instead));
        auto id = existing<model::Item>(s, *item, "/item");
        if (!id) return std::move(id).error();
        out.first = *id;
        return out;
    }
    if (items->empty())
        return Error("comp.item", "items is empty", "/items", "name at least one piece");
    for (std::size_t k = 0; k < items->size(); ++k) {
        const std::string path = "/items/" + std::to_string(k);
        SUPPLE_TRY(refuseClip((*items)[k], path, instead));
        auto id = existing<model::Item>(s, (*items)[k], path);
        if (!id) return std::move(id).error();
        out.second.push_back(*id);
    }
    return out;
}

std::optional<std::size_t> takeIndex(const model::Item& item, Id take) {
    const auto at = std::find(item.takes.begin(), item.takes.end(), take);
    if (at == item.takes.end()) return std::nullopt;
    return static_cast<std::size_t>(at - item.takes.begin());
}

// Where the take is in the piece that has it.
std::optional<std::size_t> indexOfTake(const model::Session& s,
                                       const std::vector<model::CompPiece>& run,
                                       const std::string& take) {
    if (const auto id = Id::parse(take))
        for (const auto& piece : run)
            if (const auto index = takeIndex(*s.items.find(piece.item), *id)) return index;
    return std::nullopt;
}

std::vector<PieceOut> describePieces(const model::Session& s,
                                     const std::vector<model::CompPiece>& run) {
    const double rate = s.project->sampleRate;
    std::vector<PieceOut> out;
    for (const auto& p : run) {
        const model::Item& item = *s.items.find(p.item);
        PieceOut o;
        o.item = p.item.str();
        o.from = s.timeMap->beatAt(static_cast<double>(p.coreStart) / rate);
        o.to = s.timeMap->beatAt(static_cast<double>(p.coreEnd) / rate);
        if (item.activeTake) {
            o.take = item.activeTake->str();
            o.index = static_cast<std::int64_t>(takeIndex(item, *item.activeTake).value_or(0));
            if (const model::Take* take = s.takes.find(*item.activeTake)) o.name = take->name;
        }
        o.fadeIn = item.fadeIn.length;
        o.fadeOut = item.fadeOut.length;
        o.fadeInShape = item.fadeIn.shape == model::FadeShape::Linear ? "linear" : "cos";
        o.fadeOutShape = item.fadeOut.shape == model::FadeShape::Linear ? "linear" : "cos";
        out.push_back(std::move(o));
    }
    return out;
}

// The pieces and the crossfade the run reads back as (model::compCrossfade).
CompResult describe(const model::Session& s, const std::vector<model::CompPiece>& run) {
    const model::CompCrossfade crossfade = model::compCrossfade(s, run);
    CompResult out;
    out.pieces = describePieces(s, run);
    out.crossfade = crossfade.seconds;
    out.shape = crossfade.shape == model::FadeShape::Linear ? "linear" : "cos";
    const double rate = s.project->sampleRate;
    for (const std::size_t k : model::compDifferingSeams(s, run)) {
        const model::Item& left = *s.items.find(run[k].item);
        const model::Item& right = *s.items.find(run[k + 1].item);
        const model::Fade& longer =
            right.fadeIn.length >= left.fadeOut.length ? right.fadeIn : left.fadeOut;
        out.differing.push_back({static_cast<std::int64_t>(k),
                                 s.timeMap->beatAt(static_cast<double>(run[k].coreEnd) / rate),
                                 run[k].item.str(), run[k + 1].item.str(), longer.length,
                                 longer.shape == model::FadeShape::Linear ? "linear" : "cos"});
    }
    out.uniform = out.differing.empty();
    return out;
}

// The spans in samples, each with the index of the take it plays.
Result<std::vector<CompSpan>> resolveSpans(const model::Session& s,
                                           const std::vector<model::CompPiece>& run,
                                           const std::vector<SpanArg>& spans) {
    const double rate = s.project->sampleRate;
    const std::int64_t start = run.front().coreStart, end = run.back().coreEnd;
    const auto beat = [&](std::int64_t sample) {
        return std::to_string(s.timeMap->beatAt(static_cast<double>(sample) / rate));
    };
    const auto takeCount = s.items.find(run.front().item)->takes.size();
    std::vector<CompSpan> out;
    for (std::size_t i = 0; i < spans.size(); ++i) {
        const SpanArg& span = spans[i];
        const std::string at = "/spans/" + std::to_string(i);
        if (span.take.has_value() == span.index.has_value())
            return Error("comp.take", "give take or index, exactly one", at,
                         "take: \"tk_2\" (a take of the item) or index: 1");
        CompSpan resolved;
        if (span.index) {
            if (*span.index >= static_cast<std::int64_t>(takeCount))
                return Error(
                    "comp.take", "the item has " + std::to_string(takeCount) + " takes",
                    at + "/index",
                    "use take.list for the item: indices 0.." + std::to_string(takeCount - 1));
            resolved.index = static_cast<std::size_t>(*span.index);
        } else {
            const auto index = indexOfTake(s, run, *span.take);
            if (!index)
                return Error("comp.take", *span.take + " is not a take of this comp", at + "/take",
                             "use a take id from take.list of a piece, or index");
            resolved.index = *index;
        }
        resolved.lo = time::samplesAt(s.timeMap->secondsAt(span.from), rate);
        resolved.hi = time::samplesAt(s.timeMap->secondsAt(span.to), rate);
        if (resolved.hi <= resolved.lo)
            return Error("comp.span", "the span is empty", at + "/to",
                         "give from before to, at least a sample apart");
        if (resolved.lo < start)
            return Error("comp.span", "the span starts before the comp", at + "/from",
                         "start at beat " + beat(start) + " or later");
        if (resolved.hi > end)
            return Error("comp.span", "the span ends after the comp", at + "/to",
                         "end at beat " + beat(end) + " or earlier");
        if (!out.empty() && resolved.lo < out.back().hi)
            return Error("comp.span", "the span overlaps the one before it", at + "/from",
                         "give the spans in time order, each starting where the last ended or "
                         "later");
        out.push_back(resolved);
    }
    return out;
}

std::pair<std::int64_t, std::int64_t> itemSamples(const model::Session& s, const model::Item& it,
                                                  double rate) {
    const model::ItemSpan span = model::itemSpan(s, it);
    return {time::samplesAt(span.startSec, rate), time::samplesAt(span.endSec, rate)};
}

// "tr_2 (Second)": the id the commands take and the name the user sees.
std::string trackNamed(const model::Session& s, Id track) {
    return track.str() + " (" + model::trackLabel(s, track) + ")";
}

struct Member {
    Id track;
    std::vector<model::CompPiece> run;
};

// The other tracks of the run's edit group that hold items over the run, each as a run of its own,
// in track order. A member is a track whose items on the lead's lane over the run's extent form a
// run (compRun) with the same first and last core sample as the named run; how it is cut inside
// does not matter (take.comp rebuilds it from the spans, as for any run), so a member that is still
// whole beside a split lead counts, and so does one whose crossfades differ. A track with items
// over the run that do not form such a run (compRun refuses them, or they start or end elsewhere)
// is refused (comp.group_mismatch, comp.group_takes for too few takes); with `off`, those tracks go
// into it instead and the rest are returned (take.comp.get). A track with no item over the run is
// not a member and not an error, and neither is one whose items over the run all have a single take
// (nothing to comp): they go into `skipped` with their reason, and the reply names them
// (skipped_tracks).
// Where a refusal that comes from a member of the edit group points: /members/<track id>, and
// /items/<item id> after it when one item is the cause. The caller's own pieces keep the paths
// into the call's arguments (/item, /items/<i>); a member's items are not in the arguments, so
// this names the member in the shape of the reply's `members` (the bus roots every handler path at
// /args, so a consumer sees /args/members/tr_2/items/it_5).
std::string memberPath(Id track, std::optional<Id> item = std::nullopt) {
    return "/members/" + track.str() + (item ? "/items/" + item->str() : std::string());
}

Result<std::vector<Member>> groupMembers(const model::Session& s,
                                         const std::vector<model::CompPiece>& run,
                                         std::vector<Id>* off, std::vector<SkippedOut>* skipped) {
    const model::Item& leadItem = *s.items.find(run.front().item);
    const Id lead = leadItem.track;
    const double rate = s.project->sampleRate;
    const std::int64_t runStart = run.front().coreStart, runEnd = run.back().coreEnd;
    std::vector<Member> out;
    for (const Id track : model::linkedTracks(s, lead, "edit")) {
        if (track == lead) continue;
        std::vector<Id> items;
        for (const auto& e : s.items) {
            if (e.value->track != track || e.value->lane != leadItem.lane) continue;
            const auto [from, to] = itemSamples(s, *e.value, rate);
            if (from < runEnd && to > runStart) items.push_back(e.id);
        }
        if (items.empty()) {
            if (skipped) skipped->push_back({track.str(), "no_item"});
            continue;
        }
        // One take each: nothing to comp, and a bass or a DI beside takes of drums is ordinary.
        // The items stay as they are. (An item with several takes but fewer than a span plays is
        // comp.group_takes, below.)
        if (std::all_of(items.begin(), items.end(),
                        [&](Id id) { return s.items.find(id)->takes.size() < 2; })) {
            if (skipped) skipped->push_back({track.str(), "one_take"});
            continue;
        }
        const std::string who = trackNamed(s, track);
        std::optional<Error> problem;
        Member m{track, {}};
        auto theirs = model::compRun(s, std::nullopt, items);
        if (!theirs) {
            const Error& inner = theirs.error();
            // compRun names the item it refused as /items/<i> of the list it was given.
            std::optional<Id> culprit;
            if (inner.path.rfind("/items/", 0) == 0)
                if (const auto at = std::strtoul(inner.path.c_str() + 7, nullptr, 10);
                    at < items.size())
                    culprit = items[at];
            if (inner.code == "comp.takes")
                problem = Error("comp.group_takes", who + " has an item with fewer than two takes",
                                memberPath(track, culprit),
                                inner.hint + "; or comp it alone with bypass_groups");
            else
                problem = Error("comp.group_mismatch", who + ": " + inner.message,
                                memberPath(track, culprit),
                                inner.hint + "; or comp it alone with bypass_groups");
        } else if (theirs->front().coreStart != runStart || theirs->back().coreEnd != runEnd) {
            problem = Error("comp.group_mismatch",
                            who +
                                "'s items do not cover the same stretch as the comp (they start "
                                "or end elsewhere)",
                            memberPath(track),
                            "make its items span the same stretch, or comp it alone with "
                            "bypass_groups");
        } else {
            m.run = std::move(*theirs);
        }
        if (problem) {
            if (!off) return *problem;
            off->push_back(track);
            continue;
        }
        out.push_back(std::move(m));
    }
    return out;
}

MemberOut memberOf(Id track, const CompResult& r) {
    MemberOut m;
    m.track = track.str();
    m.pieces = r.pieces;
    m.crossfade = r.crossfade;
    m.shape = r.shape;
    m.uniform = r.uniform;
    m.differing = r.differing;
    return m;
}

// Members that read back differently from the named run: other spans, takes or crossfade.
// Then `uniform` of the whole group.
void finishGroup(CompResult& lead, std::vector<std::string> notLikeIt) {
    for (const MemberOut& m : lead.members) {
        bool same = m.pieces.size() == lead.pieces.size() && m.crossfade == lead.crossfade &&
                    m.shape == lead.shape;
        for (std::size_t k = 0; same && k < m.pieces.size(); ++k)
            same = m.pieces[k].from == lead.pieces[k].from && m.pieces[k].to == lead.pieces[k].to &&
                   m.pieces[k].index == lead.pieces[k].index;
        if (!same) notLikeIt.push_back(m.track);
    }
    std::sort(notLikeIt.begin(), notLikeIt.end());
    lead.differingMembers = std::move(notLikeIt);
    bool uniform = lead.uniform && lead.differingMembers.empty();
    for (const MemberOut& m : lead.members) uniform = uniform && m.uniform;
    lead.uniform = uniform;
}

// The members of the run's edit group can play what the edit asks for.
Status checkMembers(const model::Session& s, const std::vector<Member>& members,
                    const std::vector<CompSpan>& spans) {
    std::size_t highest = 0;
    for (const CompSpan& span : spans) highest = std::max(highest, span.index);
    for (const Member& m : members) {
        // The item with the fewest takes: the one that cannot play the highest index.
        const auto takes = [&](const model::CompPiece& p) {
            return s.items.find(p.item)->takes.size();
        };
        const Id fewest = std::ranges::min_element(m.run, {}, takes)->item;
        const std::size_t count = s.items.find(fewest)->takes.size();
        if (highest >= count)
            return Error("comp.group_takes",
                         trackNamed(s, m.track) + " has " + std::to_string(count) +
                             " takes, and a span plays take index " + std::to_string(highest),
                         memberPath(m.track, fewest),
                         "comp it alone with bypass_groups, or give spans that use indices 0.." +
                             std::to_string(count - 1));
        for (const auto& p : m.run)
            SUPPLE_TRY(checkUnlocked(s, p.item, memberPath(m.track, p.item)));
    }
    return {};
}

const schema::Schema<CompArgs>& compArgsSchema() {
    static const auto span =
        schema::object<SpanArg>("take_comp_span")
            .field("from", &SpanArg::from, schema::number().min(0).unit(units::Unit::beats))
            .field("to", &SpanArg::to, schema::number().min(0).unit(units::Unit::beats))
            .field("take", &SpanArg::take, idArg("tk", "Take"))
            .field("index", &SpanArg::index, schema::integer().min(0))
            .build();
    static const auto args =
        schema::object<CompArgs>("take_comp_args")
            .field("item", &CompArgs::item, timelineItemArg())
            .field("items", &CompArgs::items, schema::arrayOf(timelineItemArg()).maxItems(4096))
            .field("spans", &CompArgs::spans, schema::arrayOf(span).minItems(1).maxItems(4096))
            .field("crossfade", &CompArgs::crossfade, schema::number().min(0).doc("Seconds."))
            .field("crossfade_shape", &CompArgs::shape,
                   schema::enumeration<std::string>({{"cos", "cos"}, {"linear", "linear"}}))
            .field("bypass_groups", &CompArgs::bypassGroups)
            .defaultValue(false)
            .build();
    return args;
}

// The named run and, without bypass_groups, the run of every other member of its
// edit group, with the same spans and take indices. Everything is checked before
// anything is written.
Result<CompResult> takeComp(const CompArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto which = whichPieces(s, a.item, a.items);
    if (!which) return std::move(which).error();
    auto run = model::compRun(s, which->first, which->second);
    if (!run) return std::move(run).error();
    for (const auto& piece : *run) {
        const auto given = std::find(which->second.begin(), which->second.end(), piece.item);
        SUPPLE_TRY(checkUnlocked(
            s, piece.item,
            a.item ? "/item" : "/items/" + std::to_string(given - which->second.begin())));
    }
    auto spans = resolveSpans(s, *run, a.spans);
    if (!spans) return std::move(spans).error();
    // Another take may have an index on a branch that this is merged into.
    CompArgs meant = a;
    const auto& takes = s.items.find(run->front().item)->takes;
    for (std::size_t i = 0; i < meant.spans.size(); ++i)
        if (meant.spans[i].index) {
            meant.spans[i].index.reset();
            meant.spans[i].take = takes[(*spans)[i].index].str();
        }
    ctx.setResolvedArgs(compArgsSchema().encode(meant));
    std::vector<SkippedOut> skipped;
    std::vector<Member> members;
    if (!a.bypassGroups) {
        auto found = groupMembers(s, *run, nullptr, &skipped);
        if (!found) return std::move(found).error();
        members = std::move(*found);
        SUPPLE_TRY(checkMembers(s, members, *spans));
    }
    CompEdit edit{std::move(*spans), a.crossfade, {}};
    if (a.shape)
        edit.shape = *a.shape == "linear" ? model::FadeShape::Linear : model::FadeShape::Cos;
    auto lead = comp(ctx, s, *run, edit, "");
    if (!lead) return std::move(lead).error();
    CompResult out = describe(app(ctx).view(), *lead);
    for (const Member& m : members) {
        auto theirs = comp(ctx, s, m.run, edit, "on " + trackNamed(s, m.track) + ": ");
        if (!theirs) return std::move(theirs).error();
        out.members.push_back(memberOf(m.track, describe(app(ctx).view(), *theirs)));
    }
    if (!members.empty()) finishGroup(out, {});
    out.skippedTracks = std::move(skipped);
    return out;
}

void addTakeComp(cmd::Registry& registry) {
    Command<CompArgs, CompResult> c("take.comp", Kind::Edit);
    c.summary = "Comp an item's takes: each span plays one take, crossfaded at the seams.";
    c.description =
        "item (any piece, or an item with several takes to start one) or items (the pieces, in "
        "any "
        "order). Spans {from, to, take|index} (beats; index is the take's 0-based place in the "
        "item's "
        "take order) choose which take plays; what no span covers keeps its take. The item is "
        "split where the take changes into pieces that each keep all the takes, and a "
        "crossfade is centred on every seam between different takes: the pieces overlap and "
        "fade, so nothing new reaches the audio path. crossfade (seconds) and crossfade_shape "
        "(cos is equal power, linear for phase-coherent material): given, every seam of the "
        "run is rebuilt from them (cos when only a length is given, the run's own length when "
        "only a shape is), which makes them all alike; omitted, the seams the spans do not "
        "touch stay exactly as they are, hand-set lengths and shapes included, and the "
        "seams the call makes or moves get the run's own crossfade (crossfade and "
        "crossfade_shape of take.comp.get), or, for a seam moved alone between the same two "
        "takes, its own (its longer fade); a kept seam a span edge leaves too little room "
        "beside a new one is rebuilt and clamped. Call it again on any piece (or items: the "
        "pieces) to move seams; "
        "the same call twice changes nothing. Audio only: a seam is a hard cut, with "
        "the warning comp.crossfade_skipped, when a take is MIDI or empty or has "
        "envelopes. Pieces of one take beside each other are joined (comp.midi_boundary warns "
        "of "
        "MIDI ones that cannot be, where a held note sounds again). "
        "take.activate {index} on a piece changes its take and keeps the seams. "
        "One undo step. Returns the pieces in time order. An item in an edit group (a "
        "multitrack recording, drums): without bypass_groups the same spans, take indices "
        "and crossfade apply to the run of every other track of the group that has items over "
        "the same stretch (however they are cut, however long their crossfades: a whole item "
        "beside a split lead is comped to the spans too); the result lists them under "
        "members, each with its track and pieces. A track whose items over the comp do not "
        "form a run starting and ending where it does (comp.group_mismatch, with the inner "
        "reason and hint), or that has several takes but lacks a take index a span plays "
        "(comp.group_takes), or is locked, refuses the whole call before anything changes, "
        "with the error path naming the member (/args/members/<track id>[/items/<item id>]). "
        "A track with no item over the comp, or whose items over it have one take each (a "
        "bass grouped with drums), is left alone and named in skipped_tracks with its reason "
        "(no_item, one_take). bypass_groups true comps only the named item.";
    c.tags = {"take"};
    c.args = compArgsSchema();
    c.result = resultSchema();
    c.errors = {
        {"comp.item", "neither or both of item and items, or an empty items",
         "give item (any piece) or items (the pieces)"},
        {"comp.takes", "an item has fewer than two takes",
         "record several passes or take.add, or use take.activate"},
        {"comp.mismatch", "the pieces cannot be followed as one comp, or two could continue it",
         "name the pieces in items (take.comp.get lists a comp's pieces)"},
        {"comp.span", "a span is empty, out of order, overlapping or outside the comp",
         "give from before to, inside the comp, in time order without overlap"},
        {"comp.take", "a span has no or both of take and index, or one not in the item",
         "give take (an id of the item) or index (0..takes-1); take.list lists them"},
        {"comp.loop", "a looped item", "comp an item that does not loop"},
        {"comp.group_mismatch",
         "a track of the edit group has items over the comp that do not form a run starting "
         "and ending where it does (the inner reason and hint are in the message; the path "
         "names "
         "the member)",
         "make its items span the same stretch, or comp it alone with bypass_groups"},
        {"comp.group_takes",
         "a track of the edit group has several takes but fewer than a span's index needs, or "
         "has a one-take item beside items with several (a track whose items all have one take "
         "is skipped instead)",
         "comp it alone with bypass_groups, give the item more takes (take.add), or use "
         "indices it has"},
        {"item.locked", "a piece is locked (a member's: the path names the member)",
         "item.set {locked: false}"},
        {"item.kind", "a clip", "lay the clip on the timeline first (item.add {clip})"}};
    c.examples = {{"Take the second take for bars 2 to 3",
                   j(R"({"item":"it_1","crossfade":0,"spans":[{"from":1,"to":3,"index":1}]})"),
                   j(R"({"pieces":"<any>","crossfade":0,"crossfade_shape":"cos","uniform":true,
                          "differing_seams":[],"members":[],"differing_members":[],
                          "skipped_tracks":[]})"),
                   "song_with_takes"}};
    c.run = takeComp;
    addChecked(registry, std::move(c));
}

Result<CompResult> takeCompGet(const WhichArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto which = whichPieces(s, a.item, a.items);
    if (!which) return std::move(which).error();
    auto run = model::compRun(s, which->first, which->second);
    if (!run) return std::move(run).error();
    CompResult out = describe(s, *run);
    // The other members of its edit group, read the same way; one that does not line up
    // is listed in differing_members.
    std::vector<Id> off;
    std::vector<SkippedOut> left;
    auto members = groupMembers(s, *run, &off, &left);
    if (!members) return std::move(members).error();
    for (const Member& m : *members) out.members.push_back(memberOf(m.track, describe(s, m.run)));
    std::vector<std::string> notLikeIt;
    for (Id track : off) notLikeIt.push_back(track.str());
    out.skippedTracks = left;
    finishGroup(out, std::move(notLikeIt));
    return out;
}

void addTakeCompGet(cmd::Registry& registry) {
    Command<WhichArgs, CompResult> c("take.comp.get", Kind::Query);
    c.summary = "List the pieces of a comp: spans, takes and fades.";
    c.description =
        "The pieces of the comp that item belongs to (or items), in time order: from and to "
        "are the seams in beats (crossfades taken out), take and index the take each plays, "
        "fade_in and fade_out the crossfades in seconds. crossfade and crossfade_shape are the "
        "run's own: its longest seam fade (seconds) and that fade's shape, which a seam "
        "shortened by short pieces does not shrink (the default 0.01 and cos for one piece or "
        "a "
        "run with no seam between different takes, 0 for seams between takes that are all hard "
        "cuts); it is what the seams a take.comp makes or moves take when it "
        "gives no crossfade. fade_in_shape and fade_out_shape are each fade's. When a seam "
        "fade was set by hand to another length or shape, uniform is false and "
        "differing_seams lists the seams that depart from crossfade (seam 0 is between the "
        "first two pieces; at in beats; left and right the items; crossfade and "
        "crossfade_shape the seam's own, its longer fade): informational, since a take.comp "
        "without crossfade leaves them as they are, and one that gives the crossfade values "
        "rewrites them. For an item in an edit group, members reads every other track of the "
        "group that has items over the same stretch like the item's own comp, "
        "differing_members lists tracks whose comp reads differently or cannot follow, and "
        "skipped_tracks the group tracks it leaves alone, each with a reason: no_item, or "
        "one_take (they do not affect uniform, which is false while a member differs or "
        "is not uniform itself). An item with several "
        "takes and no seams is a comp of one piece.";
    c.tags = {"take"};
    c.args =
        schema::object<WhichArgs>("take_comp_get_args")
            .field("item", &WhichArgs::item, timelineItemArg())
            .field("items", &WhichArgs::items, schema::arrayOf(timelineItemArg()).maxItems(4096))
            .build();
    c.result = resultSchema();
    c.examples = {{"Read a comp", j(R"({"item":"it_1"})"),
                   j(R"({"pieces":"<any>","crossfade":0.01,"crossfade_shape":"cos","uniform":true,
                          "differing_seams":[],"members":[],"differing_members":[],
                          "skipped_tracks":[]})"),
                   "song_with_takes"}};
    c.run = takeCompGet;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerCompCommands(cmd::Registry& registry) {
    addTakeComp(registry);
    addTakeCompGet(registry);
}

}  // namespace supple::engine

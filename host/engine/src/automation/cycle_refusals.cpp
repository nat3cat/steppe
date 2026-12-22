// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "automation/cycle_refusals.h"

#include <algorithm>
#include <tuple>
#include <vector>

#include "supple/model/session_edits.h"

namespace supple::engine::detail {
using K = model::CycleEdgeKind;
const std::array<CycleRow, 29> kCycleRows{{
    // A parent send: the child feeds its parent.
    {K::ParentSend, "track.move", "parent", "/parent",
     "the track's parent send would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or choose another parent"},
    {K::ParentSend, "track.set", "parent_send", "/parent_send",
     "the parent send would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or leave the parent send off"},
    // A route: its source feeds its destination (a track, a key's FX, a
    // rack's In; a rack's Out its channel).
    {K::Route, "route.add", "fx", "/fx", "the key route would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or key another plug-in"},
    {K::Route, "route.add", "to", "/to", "the send would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or send to another track"},
    {K::Route, "route.set", "to", "/to", "the send would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or keep the route's destination"},
    {K::Route, "route.set", "fx", "/fx", "the key route would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or keep the route's plug-in"},
    {K::Route, "route.set", "from", "/from", "the send would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or keep the route's source"},
    {K::Route, "route.set", "", "/route", "the route would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or leave the route as it was"},
    {K::Route, "track.set", "record_rack", "/record_rack",
     "the rack's Out as the channel's input would feed a rack what it modulates",
     "remove the modulation route first (modulation.remove), or pick another rack's Out"},
    // A MIDI send heard by a Notes module that follows the send's
    // destination (with its source's sends on): the send's source feeds
    // the module's rack.
    {K::NotesFollow, "route.add", "to", "/to",
     "the MIDI send would reach a Notes module in a rack that modulates its source",
     "remove the modulation route first (modulation.remove), or send to another track"},
    {K::NotesFollow, "route.set", "to", "/to",
     "the MIDI send would reach a Notes module in a rack that modulates its source",
     "remove the modulation route first (modulation.remove), or keep the route's destination"},
    {K::NotesFollow, "route.set", "from", "/from",
     "the MIDI send would reach a Notes module in a rack that modulates its source",
     "remove the modulation route first (modulation.remove), or keep the route's source"},
    {K::NotesFollow, "module.add", "source", "/source",
     "the Notes module would hear a MIDI send from what its rack modulates",
     "remove the modulation route first (modulation.remove), or choose another source"},
    {K::NotesFollow, "module.add", "", "/rack",
     "the Notes module, following its rack's channel, would hear a MIDI send from what its rack "
     "modulates",
     "remove the modulation route first (modulation.remove), or give the Notes module a source"},
    {K::NotesFollow, "module.set", "source", "/source",
     "the Notes module would hear a MIDI send from what its rack modulates",
     "remove the modulation route first (modulation.remove), or choose another source"},
    {K::NotesFollow, "module.set", "source_sends", "/source_sends",
     "the Notes module would hear a MIDI send from what its rack modulates",
     "remove the modulation route first (modulation.remove), or leave its source's sends off"},
    {K::NotesFollow, "rack.set", "track", "/track",
     "on that channel the rack's Notes module would hear what the rack modulates",
     "remove the modulation route first (modulation.remove), or keep the rack on its channel"},
    {K::NotesFollow, "track.remove", "", "/track",
     "the Notes modules that played the track would follow their rack's channel and hear what "
     "the rack modulates",
     "remove the modulation route first (modulation.remove), or give those Notes modules another "
     "source (module.set) first"},
    {K::NotesFollow, "rack.paste", "", "/rack",
     "a pasted Notes module would hear a MIDI send from what the rack modulates",
     "remove the modulation route (modulation.remove) or the MIDI send the Notes module would "
     "hear, or paste into another rack"},
    {K::NotesFollow, "rack.preset.load", "", "/rack",
     "the preset's Notes module, following the rack's channel, would hear a MIDI send from what "
     "the rack modulates",
     "remove the modulation route (modulation.remove) or the MIDI send into the rack's channel, "
     "or load the preset into another rack"},
    {K::NotesFollow, "rack.patch", "modules", "/modules",
     "a Notes module of the patch would hear a MIDI send from what the rack modulates",
     "refused as module.add refuses, at the module's entry (/modules/<name>/source or "
     "/modules/<name>/rack): remove the modulation route first (modulation.remove), or give "
     "the Notes module another source",
     CycleBy::Nested},
    // A modulation route: its source's rack feeds the node of its target.
    {K::Modulation, "modulation.add", "", "/target", "", "", CycleBy::Own},
    {K::Modulation, "modulation.set", "", "/target", "", "", CycleBy::Own},
    {K::Modulation, "modulate", "", "/target", "", "", CycleBy::Own},
    {K::Modulation, "item.move", "track", "/track",
     "the move puts a modulated take or FX where its rack hears it",
     "remove the route, or choose another track"},
    {K::Modulation, "clip.move", "track", "/track",
     "the move puts a modulated take or FX where its rack hears it",
     "remove the route, or choose another track"},
    {K::Modulation, "take.extract", "track", "/track",
     "the move puts a modulated take or FX where its rack hears it",
     "remove the route, or choose another track"},
    {K::Modulation, "fx.move", "track", "/track",
     "the move puts a modulated take or FX where its rack hears it",
     "remove the route, or choose another track"},
    {K::Modulation, "item.explode-takes", "", "/item",
     "the move puts a modulated take or FX where its rack hears it",
     "remove the route, or use mode serial"},
}};

namespace {
// Whether a set command's argument leaves the stored value as it is: then it
// makes no edge. Another command's arguments are new.
bool leavesStored(const CycleRow& r, const json::Value& fields, const model::Session& before) {
    const json::Value* v = fields.find(std::string(r.field));
    if (!v) return true;
    const auto id = [&](std::string_view key) -> std::optional<model::Id> {
        const json::Value* f = fields.find(std::string(key));
        return f && f->isString() ? model::Id::parse(f->asString()) : std::nullopt;
    };
    const auto same = [&](const std::optional<model::Id>& stored) {
        if (v->isNull()) return !stored;
        return v->isString() && stored && stored->str() == v->asString();
    };
    if (r.command == "route.set") {
        const auto route = id("route");
        const model::Route* x = route ? before.routes.find(*route) : nullptr;
        if (!x) return false;
        if (r.field == "from") return same(x->from.module ? x->from.module : x->from.track);
        if (r.field == "fx") return same(x->to.fx);
        if (r.field == "to")
            return same(x->to.module ? x->to.module
                        : x->to.fx   ? model::trackOfFx(before, *x->to.fx)
                                     : x->to.track);
    } else if (r.command == "module.set") {
        const auto module = id("module");
        const model::RackModule* m = module ? before.modules.find(*module) : nullptr;
        if (!m) return false;
        if (r.field == "source_sends") return v->isBool() && v->asBool() == m->sourceSends;
        if (r.field == "source") {
            if (v->isString() && v->asString() == "none") return m->sourceOff;
            return !m->sourceOff && same(m->source);
        }
    } else if (r.command == "track.set") {
        const auto track = id("track");
        const model::Track* t = track ? before.tracks.find(*track) : nullptr;
        if (!t) return false;
        if (r.field == "parent_send") return v->isBool() && v->asBool() == t->parentSend.enabled;
        if (r.field == "record_rack") {
            const model::Route* in =
                t->record.input ? before.routes.find(*t->record.input) : nullptr;
            return same(in ? in->from.module : std::nullopt);
        }
    } else if (r.command == "rack.set" && r.field == "track") {
        const auto rack = id("rack");
        const model::Rack* k = rack ? before.racks.find(*rack) : nullptr;
        return k && same(k->track);
    }
    return false;
}

// Whether an argument, as given, can make an edge: a parent send or a source's
// sends turned off, or a record rack cleared, cannot. A Notes source cleared
// can: the module then follows its rack's channel.
bool makesEdge(const CycleRow& r, const json::Value& fields) {
    const json::Value* v = fields.find(std::string(r.field));
    if (!v) return false;
    if (r.field == "record_rack") return !v->isNull();
    if (r.field == "parent_send" || r.field == "source_sends") return !v->isBool() || v->asBool();
    return true;
}

// The edges `after` has that `before` lacks.
std::vector<model::CycleEdge> addedCycleEdges(const model::Session& before,
                                              const model::Session& after) {
    auto old = model::cycleEdges(before);
    const auto key = [](const model::CycleEdge& e) {
        return std::tuple(static_cast<int>(e.kind), e.from.str(), e.to.str());
    };
    const auto less = [&](const model::CycleEdge& a, const model::CycleEdge& b) {
        return key(a) < key(b);
    };
    std::sort(old.begin(), old.end(), less);
    std::vector<model::CycleEdge> out;
    for (const model::CycleEdge& e : model::cycleEdges(after))
        if (!std::binary_search(old.begin(), old.end(), e, less)) out.push_back(e);
    return out;
}

// The row a refused edit points at: the first argument whose new edges the
// cycle needs (without them there is none); else the first argument that makes
// one (two edges that each close it: either is a fix); else the command's row
// without an argument; else an argument that left its value as it was.
const CycleRow& closingRow(const std::vector<const CycleRow*>& rows, const json::Value& fields,
                           const model::Session& before, const model::Session& after) {
    const auto added = addedCycleEdges(before, after);
    const CycleRow *whole = nullptr, *given = nullptr;
    for (const CycleRow* r : rows) {
        if (r->field.empty()) {
            if (!whole) whole = r;
            continue;
        }
        if (leavesStored(*r, fields, before)) continue;
        if (!given) given = r;
        std::vector<model::CycleEdge> mine;
        for (const model::CycleEdge& e : added)
            if (e.kind == r->edge) mine.push_back(e);
        if (!mine.empty() && !model::hasCycleWithout(after, mine)) return *r;
    }
    return given ? *given : whole ? *whole : *rows.front();
}
}  // namespace

std::optional<CycleRefusal> closesCycle(std::string_view command) {
    std::vector<const CycleRow*> rows;
    for (const CycleRow& r : kCycleRows)
        if (r.by != CycleBy::Own && r.command == command &&
            std::none_of(rows.begin(), rows.end(),
                         [&](const CycleRow* x) { return x->path == r.path && x->hint == r.hint; }))
            rows.push_back(&r);
    if (rows.empty()) return std::nullopt;
    if (rows.size() == 1)
        return CycleRefusal{std::string(rows[0]->message), std::string(rows[0]->hint)};
    CycleRefusal out{"the edit would feed a rack what it modulates", ""};
    for (const CycleRow* r : rows)
        out.hint += (out.hint.empty() ? "" : "; ") + std::string("at ") + std::string(r->path) +
                    ": " + std::string(r->hint);
    return out;
}

Status refuseCycle(std::string_view command, const std::function<const json::Value&()>& fields,
                   const model::Session& before, const model::Session& after) {
    if (before.modulations.empty()) return {};
    std::vector<const CycleRow*> rows;
    for (const CycleRow& r : kCycleRows)
        if (r.by == CycleBy::Wrapper && r.command == command &&
            (r.field.empty() || makesEdge(r, fields())))
            rows.push_back(&r);
    if (rows.empty()) return {};
    const Status ok = model::checkInvariants(after);
    if (ok || ok.error().code != "modulation.cycle") return {};
    const CycleRow& row = closingRow(rows, fields(), before, after);
    Error e = ok.error();
    e.path = std::string(row.path);
    e.hint = std::string(row.hint);
    return e;
}
}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Linked rack captures (ADR-0156, music-racks.md#linked-captures): a take rack.capture
// {link: true} printed, notes (kind midi) or a port's samples (kind audio), keeps what renders
// it again and fingerprints of what it heard. The listing says which links are stale (the rack
// or what it hears changed) or edited (the take's notes or samples are not the ones it wrote),
// and what plays or reads the take; only an explicit refresh renders again, never over hand
// edits unless asked, in one undo step; detach keeps the take as it is and drops the link.
#include "rack/rack_links.h"

#include <set>
#include <utility>

#include "music/music_hash.h"
#include "music/music_midi.h"
#include "supple/json/write.h"
#include "supple/model/schemas.h"
#include "supple/rack/module_type.h"

namespace supple::engine::rack_capture {
namespace {

using json::Value;
using model::Id;

// The window the link renders, in seconds of `s`.
std::pair<double, double> window(const model::Session& s, const model::RackCapture& link) {
    return {s.timeMap->secondsAt(link.fromBeat), s.timeMap->secondsAt(link.fromBeat + link.beats)};
}

template <class T>
void row(json::Value& rows, Id id, const T& value) {
    json::Value entry = json::Value::array();
    entry.push_back(id.str());
    entry.push_back(model::toJson(value));
    rows.push_back(std::move(entry));
}

std::string digest(const json::Value& rows) {
    return music_code::sha256Text(json::writeCompact(rows));
}

// Whether `port` ("mo_N.key") is still an output of a module in `rack`.
bool outputOf(EngineApp& e, const model::Session& s, Id rack, const std::string& port) {
    const auto end = model::CableEnd::parse(port);
    const model::RackModule* m = end ? s.modules.find(end->object) : nullptr;
    if (!m || m->rack != rack) return false;
    const auto* type = e.modules()->find(m->type);
    return type && type->type->output(end->key) >= 0;
}

// What plays or reads a linked take downstream, without rendering: scores whose saved part
// (midi) or input (audio) came from its item, with their own status (current or changed, as
// music.list says), the racks whose Notes modules play its track (midi), and the routes that
// carry its track's MIDI (midi) or audio into a rack's In module (audio). A refresh changes
// the take; these do not change with it until they are revised.
Value consumers(const model::Session& s, const Reading& r, music_code::PartHashes& parts) {
    auto out = Value::array();
    const bool audio = r.link->kind == "audio";
    const auto& tk = *s.takes.find(r.take);
    const std::string current = outputHashOf(s, tk);
    const model::TakeOwners owners(s);
    auto score = [&](const char* holder, Id id, const std::optional<model::MusicRecipe>& music) {
        if (!music || id == r.take) return;
        Value row;
        if (audio && music->input &&
            ((r.item && music->input->item == r.item) ||
             (!current.empty() && music->input->hash == current))) {
            const auto info = music_code::describeInput(s, *music->input);
            row = Value::object({{"via", "music_input"},
                                 {"status", info.find("status") ? info.find("status")->asString()
                                            : music->input->hash == current ? "current"
                                                                            : "changed"}});
        } else if (!audio && music->part && r.item && music->part->item == r.item) {
            const auto info = music_code::describePart(s, *music->part, false, &parts);
            row =
                Value::object({{"via", "music_part"}, {"status", info.find("status")->asString()}});
        } else {
            return;
        }
        row[holder] = id.str();
        if (id.kind == model::Kind::Take)
            if (const auto owner = owners.of(id)) row["owner"] = owner->str();
        out.push_back(std::move(row));
    };
    for (const auto& entry : s.takes) score("take", entry.id, entry.value->music);
    for (const auto& entry : s.autoItems) score("auto_item", entry.id, entry.value->music);
    if (!r.item) return out;
    const Id track = s.items.find(*r.item)->track;
    if (!audio)
        for (const auto& m : s.modules) {
            if (m.value->type != model::kNotesModule) continue;
            const auto* rack = s.racks.find(m.value->rack);
            if (rack && m.value->source.value_or(rack->track) == track)
                out.push_back(Value::object(
                    {{"via", "notes"}, {"rack", m.value->rack.str()}, {"module", m.id.str()}}));
        }
    for (const auto& route : s.routes) {
        const auto& rt = *route.value;
        if (rt.from.track != track || (audio ? !rt.to.module : !rt.midi)) continue;
        auto row = Value::object({{"via", "route"}, {"route", route.id.str()}});
        if (rt.to.module) row["module"] = rt.to.module->str();
        if (rt.to.track) row["track"] = rt.to.track->str();
        out.push_back(std::move(row));
    }
    return out;
}

const char* statusOf(const Reading& r) {
    return r.unsupported ? "unsupported"
           : r.missing   ? "missing"
           : r.edited    ? "edited"
           : r.stale     ? "stale"
                         : "current";
}

}  // namespace

model::RackCaptureFingerprint fingerprint(const rack::Catalog& catalog, const model::Session& s,
                                          const model::RackCapture& link, std::optional<Id> except,
                                          bool* sibling) {
    const Id rack = link.rack;
    std::set<Id> modules, fx, envelopes, notesTracks;
    std::set<std::string> types;
    json::Value graph = json::Value::array(), automation = json::Value::array(),
                timing = json::Value::array(), inputs = json::Value::array();
    if (const auto* r = s.racks.find(rack)) row(graph, rack, model::Rack{r->track, {}, r->align});
    for (const auto& m : s.modules) {
        if (m.value->rack != rack) continue;
        modules.insert(m.id);
        auto module = *m.value;
        module.x = module.y = 0;
        module.label.clear();
        module.learn.clear();
        row(graph, m.id, module);
        // A library edit can change the sound without touching any project object.
        // Carry the source digest once per type, independent of its installation path.
        if (types.insert(m.value->type).second) {
            const auto* entry = catalog.find(m.value->type);
            if (entry && !entry->type->source().empty())
                graph.push_back(music_code::sha256Text(entry->type->source()));
        }
        if (m.value->type == model::kNotesModule && !m.value->sourceOff)
            notesTracks.insert(m.value->source.value_or(s.racks.find(rack)->track));
    }
    for (const auto& f : s.fx)
        if (const auto owner = model::moduleOfFx(s, f.id); owner && modules.contains(*owner)) {
            fx.insert(f.id);
            row(graph, f.id, *f.value);
        }
    for (const auto& c : s.cables)
        if (modules.contains(c.value->from.object) || modules.contains(c.value->to.object))
            row(graph, c.id, *c.value);
    // Knob and parameter automation of the rack's modules and plug-ins, with its items.
    for (const auto& e : s.envelopes)
        if (modules.contains(e.value->target.object) || fx.contains(e.value->target.object)) {
            envelopes.insert(e.id);
            row(automation, e.id, *e.value);
        }
    // The clock the render keeps: tempo, meters, sample rate and the master playrate.
    for (const auto& t : s.tempo) row(timing, t.id, *t.value);
    for (const auto& m : s.meters) row(timing, m.id, *m.value);
    timing.push_back(s.project->sampleRate);
    timing.push_back(model::toJson(s.project->playrate));
    for (const auto& e : s.envelopes)
        if (e.value->target.object == model::kMaster && e.value->target.param == "playrate") {
            envelopes.insert(e.id);
            row(timing, e.id, *e.value);
        }
    for (const auto& a : s.autoItems)
        if (envelopes.contains(a.value->envelope)) {
            const auto* env = s.envelopes.find(a.value->envelope);
            row(env->target.object == model::kMaster ? timing : automation, a.id, *a.value);
        }
    // What the rack hears in the window: the items its Notes modules play (with the active
    // take and its notes), and the routes into its In modules and into those tracks. The
    // link's own item is never one of its inputs: the capture that wrote it did not hear it.
    const auto [first, last] = window(s, link);
    for (const auto& i : s.items) {
        if (!notesTracks.contains(i.value->track) || i.id == except) continue;
        const auto span = model::itemSpan(s, *i.value);
        if (span.startSec >= last || span.endSec <= first) continue;
        row(inputs, i.id, *i.value);
        if (!i.value->activeTake) continue;
        const auto* take = s.takes.find(*i.value->activeTake);
        if (!take) continue;
        if (sibling && !i.value->mute && take->rackCapture && take->rackCapture->rack == rack &&
            take->rackCapture->outputHash == link.outputHash)
            *sibling = true;
        auto heard = *take;
        heard.name.clear();
        heard.rackCapture.reset();  // a link's own bookkeeping plays nothing
        row(inputs, *i.value->activeTake, heard);
        if (take->source)
            if (const auto* midi = s.midi.find(*take->source)) {
                model::MidiSource notes{midi->sequence, false};
                row(inputs, *take->source, notes);
            }
    }
    for (const auto& r : s.routes)
        if ((r.value->to.module && modules.contains(*r.value->to.module)) ||
            (r.value->to.track && notesTracks.contains(*r.value->to.track) && r.value->midi))
            row(inputs, r.id, *r.value);
    return {digest(graph), digest(automation), digest(timing), digest(inputs)};
}

std::string outputHashOf(const model::Session& s, const model::Take& take) {
    if (!take.source) return {};
    if (const auto* midi = s.midi.find(*take.source)) return music_code::midiHash(*midi);
    if (const auto* media = s.media.find(*take.source)) return media->hash;
    return {};
}

Reading read(EngineApp& e, const model::Session& s, const model::TakeOwners& owners, Id take) {
    Reading r;
    r.take = take;
    const auto& tk = *s.takes.find(take);
    r.link = &*tk.rackCapture;
    if (const auto owner = owners.of(take)) {
        if (owner->kind == model::Kind::Item)
            r.item = *owner;
        else
            r.clip = *owner;
    }
    // Notes for a midi link, the media's file hash for an audio one: a replaced or re-rendered
    // source, or MIDI edited by hand, no longer hashes to what the capture wrote.
    const std::string current = outputHashOf(s, tk);
    r.edited = current != r.link->outputHash;
    r.unsupported = r.link->kind != "midi" && r.link->kind != "audio";
    if (!s.racks.contains(r.link->rack)) {
        r.missing = true;
        r.missingWhy = r.link->rack.str() + " is gone";
    } else {
        for (const auto& [role, port] : r.link->ports)
            if (!outputOf(e, s, r.link->rack, port)) {
                r.missing = true;
                r.missingWhy = "the " + role + " port " + port + " is gone";
                break;
            }
    }
    r.now = fingerprint(*e.modules(), s, *r.link, r.item, &r.sibling);
    const auto& was = r.link->fingerprint;
    if (r.now.rack != was.rack) r.changed.push_back("rack");
    if (r.now.automation != was.automation) r.changed.push_back("automation");
    if (r.now.timing != was.timing) r.changed.push_back("timing");
    if (r.now.inputs != was.inputs) r.changed.push_back("inputs");
    r.stale = !r.changed.empty();
    auto state = Value::object({{"link", model::toJson(*r.link)},
                                {"rack", r.now.rack},
                                {"automation", r.now.automation},
                                {"timing", r.now.timing},
                                {"inputs", r.now.inputs},
                                {"notes", current},
                                {"take", take.str()}});
    r.stateHash = music_code::sha256Text(json::writeCompact(state));
    return r;
}

Value describe(const model::Session& s, const Reading& r, music_code::PartHashes& parts) {
    const auto& link = *r.link;
    auto out = Value::object({{"take", r.take.str()}});
    if (r.item) {
        const auto& item = *s.items.find(*r.item);
        out["item"] = r.item->str();
        out["track"] = item.track.str();
        out["position"] = model::itemSpan(s, item).startBeat;
        out["active"] = item.activeTake == r.take;
    }
    if (r.clip) out["clip"] = r.clip->str();
    out["name"] = s.takes.find(r.take)->name;
    out["rack"] = link.rack.str();
    out["kind"] = link.kind;
    out["ports"] = Value::object();
    for (const auto& [role, port] : link.ports) out["ports"][role] = port;
    out["from_beat"] = link.fromBeat;
    out["beats"] = link.beats;
    if (link.quantize) out["quantize"] = *link.quantize;
    if (link.notes) out["notes"] = *link.notes;
    out["status"] = statusOf(r);
    out["stale"] = r.stale;
    out["edited"] = r.edited;
    out["changed"] = Value::array();
    for (const auto& c : r.changed) out["changed"].push_back(c);
    if (r.missing) out["missing"] = r.missingWhy;
    out["state_hash"] = r.stateHash;
    if (r.sibling) out["warning"] = kSiblingWarning;
    out["consumers"] = consumers(s, r, parts);
    return out;
}

}  // namespace supple::engine::rack_capture

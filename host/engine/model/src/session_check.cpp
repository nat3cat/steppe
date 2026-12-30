// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What must hold of a session: its invariants, and the signal graph they walk.
#include "session_check.h"
#include "music_recipe.h"
#include "note_turns.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"
#include "supple/model/groups.h"
#include "supple/model/launcher.h"
#include "supple/model/numeric.h"
#include "supple/model/session.h"
#include "supple/model/take_owner.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <span>
#include <tuple>

#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
#include "supple/model/signal_paths.h"

namespace supple::model {

namespace {

// Keep the information needed for a refusal alongside the edge instead
// of maintaining separate indexes for MIDI and modulation.
struct Connection {
    Id to;
    bool midi;
    std::optional<Id> modulation;
};
using CycleGraph = std::map<Id, std::vector<Connection>>;

// The nodes of the first cycle a depth-first walk finds, its first node
// repeated at the end; empty when there is none.
std::vector<Id> findCycle(const CycleGraph& g) {
    std::map<Id, int> colour;
    for (const auto& [start, unused] : g) {
        (void)unused;
        if (colour[start]) continue;
        std::vector<std::pair<Id, std::size_t>> stack{{start, 0}};
        colour[start] = 1;
        while (!stack.empty()) {
            auto& [node, i] = stack.back();
            auto it = g.find(node);
            if (it == g.end() || i >= it->second.size()) {
                colour[node] = 2;
                stack.pop_back();
                continue;
            }
            const Id next = it->second[i++].to;
            if (colour[next] == 1) {
                const auto first = std::find_if(stack.begin(), stack.end(), [&](const auto& frame) {
                    return frame.first == next;
                });
                std::vector<Id> nodes;
                for (auto at = first; at != stack.end(); ++at) nodes.push_back(at->first);
                nodes.push_back(next);
                return nodes;
            }
            if (!colour[next]) {
                colour[next] = 1;
                stack.push_back({next, 0});
            }
        }
    }
    return {};
}

struct Checker {
    const Session& s;
    std::vector<Error> errors;
    // Each FX a route may target, to its track: those in a track's chain or
    // input chain, and those in a take's chain, to the track of the take's
    // item or clip (ADR-0096). Built once per check, on the first
    // modulation route that asks (it scans every chain).
    std::optional<std::map<Id, Id>> chainFx;
    // Routes the cycle check leaves out (modulationsClosingCycles).
    const std::set<Id>* skipRoutes = nullptr;

    std::optional<Id> trackOfChainFx(Id fx) {
        if (!chainFx) {
            chainFx.emplace();
            for (const auto& e : s.tracks) {
                for (Id id : e.value->chain) chainFx->emplace(id, e.id);
                for (Id id : e.value->inputChain) chainFx->emplace(id, e.id);
            }
            const auto takes = [&](const std::vector<Id>& ids, Id track) {
                for (Id take : ids)
                    if (const Take* tk = s.takes.find(take))
                        for (Id id : tk->chain) chainFx->emplace(id, track);
            };
            for (const auto& e : s.items) takes(e.value->takes, e.value->track);
            for (const auto& e : s.clips) takes(e.value->takes, e.value->track);
        }
        const auto found = chainFx->find(fx);
        if (found == chainFx->end()) return std::nullopt;
        return found->second;
    }
    // modulationTargetNode, through the map.
    std::optional<Id> targetNode(const EnvTarget& target) {
        if (target.object.kind == Kind::Fx) return trackOfChainFx(target.object);
        return modulationTargetNode(s, target);
    }

    void fail(std::string path, std::string message) {
        if (errors.size() < 50)
            errors.emplace_back("model.invariant", std::move(message), std::move(path));
    }
    static std::string at(const char* coll, Id id, const char* field = nullptr) {
        std::string p = std::string("/") + coll + "/" + id.str();
        if (field) p += std::string("/") + field;
        return p;
    }

    void music(const std::optional<MusicRecipe>& recipe, const char* coll, Id id) {
        if (!recipe) return;
        detail::checkMusicRecipe(
            *recipe, [&](std::string path, std::string message, std::string hint) {
                if (errors.size() < 50)
                    errors.emplace_back("model.invariant", std::move(message),
                                        at(coll, id, "music") + path, std::move(hint));
            });
    }

    void counters() {
        forEachCollection(s, [&]<class T>(const IdMap<T>& map) {
            const Kind k = Traits<T>::kind;
            for (const auto& e : map)
                if (e.id.n >= s.next[k])
                    fail("/project/next_ids/" + std::string(prefix(k)),
                         "counter " + std::to_string(s.next[k]) + " is not past " + e.id.str());
        });
    }

    void tracks() {
        const Track* master = s.tracks.find(kMaster);
        if (!master) {
            fail("/tracks/tr_0", "the master track tr_0 is missing");
            return;
        }
        if (master->parent) fail(at("tracks", kMaster, "parent"), "the master has no parent");
        for (const auto& e : s.tracks) {
            const Track& t = *e.value;
            if (t.type != StripType::Master) {
                if (!t.parent) {
                    fail(at("tracks", e.id, "parent"), e.id.str() + " has no parent");
                } else if (const Track* p = s.tracks.find(*t.parent); !p) {
                    fail(at("tracks", e.id, "parent"),
                         "parent " + t.parent->str() + " does not exist");
                } else if (std::count(p->children.begin(), p->children.end(), e.id) != 1) {
                    fail(at("tracks", e.id, "parent"),
                         t.parent->str() + " does not list " + e.id.str() + " exactly once");
                }
            }
            std::set<Id> seen;
            for (Id c : t.children) {
                if (!seen.insert(c).second)
                    fail(at("tracks", e.id, "children"), "duplicate child " + c.str());
                const Track* child = s.tracks.find(c);
                if (!child)
                    fail(at("tracks", e.id, "children"), "child " + c.str() + " does not exist");
                else if (child->parent != e.id)
                    fail(at("tracks", e.id, "children"), c.str() + " names another parent");
            }
            // Walk to a master root, with a bound to reject parent cycles.
            std::size_t steps = 0;
            std::optional<Id> cur = e.id;
            while (cur && steps <= s.tracks.size()) {
                const Track* x = s.tracks.find(*cur);
                if (x && x->type == StripType::Master) break;
                cur = x ? x->parent : std::nullopt;
                ++steps;
            }
            if (!cur || steps > s.tracks.size())
                fail(at("tracks", e.id, "parent"), e.id.str() + " is not under a master");
            if (t.record.input && !s.routes.contains(*t.record.input))
                fail(at("tracks", e.id, "record"),
                     "record input " + t.record.input->str() + " does not exist");
        }
    }

    void itemsAndTakes() {
        // Each take has one owner (ADR-0097): a later claim is a fault, and a
        // take nothing holds is an orphan.
        const TakeOwners owners(s);
        std::set<Id> claimed;
        for (const auto& e : s.items) {
            const Item& it = *e.value;
            if (!s.tracks.contains(it.track))
                fail(at("items", e.id, "track"), "track " + it.track.str() + " does not exist");
            for (Id t : it.takes) {
                if (!s.takes.contains(t))
                    fail(at("items", e.id, "takes"), "take " + t.str() + " does not exist");
                if (!claimed.insert(t).second)
                    fail(at("items", e.id, "takes"),
                         t.str() + " also belongs to " + owners.of(t)->str());
            }
            if (it.activeTake &&
                std::find(it.takes.begin(), it.takes.end(), *it.activeTake) == it.takes.end())
                fail(at("items", e.id, "active_take"),
                     it.activeTake->str() + " is not one of the item's takes");
            if (!it.takes.empty() && !it.activeTake)
                fail(at("items", e.id, "active_take"), "an item with takes needs an active take");
            if (!(it.length >= 0)) fail(at("items", e.id, "length"), "negative length");
        }
        for (const auto& e : s.takes) {
            if (!owners.of(e.id))
                fail(at("takes", e.id), e.id.str() + " belongs to no item or clip");
            const Take& t = *e.value;
            if (t.source) {
                const bool ok = (t.source->kind == Kind::Media && s.media.contains(*t.source)) ||
                                (t.source->kind == Kind::Midi && s.midi.contains(*t.source));
                if (!ok)
                    fail(at("takes", e.id, "source"),
                         "source " + t.source->str() + " does not exist");
            }
            music(t.music, "takes", e.id);
            // A rack capture link (ADR-0156) names the take's notes: never beside a score, and
            // a midi capture's take holds MIDI.
            if (t.rackCapture && t.music)
                fail(at("takes", e.id, "rack_capture"), "a take holds a score or a rack capture");
            if (t.rackCapture && t.rackCapture->kind == "midi" &&
                (!t.source || t.source->kind != Kind::Midi))
                fail(at("takes", e.id, "rack_capture"), "a midi rack capture needs a MIDI source");
            if (t.rackCapture && t.rackCapture->kind == "audio" &&
                (!t.source || t.source->kind != Kind::Media))
                fail(at("takes", e.id, "rack_capture"),
                     "an audio rack capture needs a media source");
        }
    }

    void fx() {
        std::map<Id, std::string> owner;
        auto claim = [&](const std::vector<Id>& chain, const std::string& where) {
            for (Id f : chain) {
                if (!s.fx.contains(f)) {
                    fail(where, "fx " + f.str() + " does not exist");
                    continue;
                }
                auto [pos, fresh] = owner.emplace(f, where);
                if (!fresh) fail(where, f.str() + " is also in " + pos->second);
            }
        };
        for (const auto& e : s.tracks) {
            claim(e.value->chain, at("tracks", e.id, "chain"));
            claim(e.value->inputChain, at("tracks", e.id, "input_chain"));
        }
        for (const auto& e : s.takes) claim(e.value->chain, at("takes", e.id, "chain"));
        for (const auto& e : s.modules)
            if (e.value->fx) claim({*e.value->fx}, at("modules", e.id, "fx"));
        for (const auto& e : s.fx)
            if (!owner.count(e.id))
                fail(at("fx", e.id), e.id.str() + " is in no chain and no plugin module");
    }

    // One ordered edge list for validation, route previews and modulation.
    void visitEdges(auto visit, SignalPaths::Scope scope = SignalPaths::Scope::All,
                    std::optional<Id> ignored = {}) {
        const auto add = [&](CycleEdgeKind kind, Id from, Id to, bool midi = false,
                             std::optional<Id> modulation = {}) {
            visit(CycleEdge{kind, from, to}, Connection{to, midi, modulation});
        };
        for (const auto& e : s.tracks)
            if (e.value->parent && e.value->parentSend.enabled)
                add(CycleEdgeKind::ParentSend, e.id, *e.value->parent);
        for (const auto& e : s.routes) {
            if (e.id == ignored) continue;
            const Route& r = *e.value;
            // Racks are nodes too: a track feeds the rack of an In module it
            // sends to, and a rack its Out modules' channels.
            auto rackOf = [&](Id module) -> std::optional<Id> {
                const RackModule* m = s.modules.find(module);
                return m ? std::optional<Id>(m->rack) : std::nullopt;
            };
            std::optional<Id> source = r.from.track;
            if (r.from.module) source = rackOf(*r.from.module);
            std::optional<Id> target = r.to.fx ? trackOfFx(s, *r.to.fx) : r.to.track;
            if (r.to.module) target = rackOf(*r.to.module);
            if (source && target) add(CycleEdgeKind::Route, *source, *target, r.midi.has_value());
            // The source track's MIDI is available before its audio input is
            // mixed: its incoming sends also feed Notes, without depending on
            // the track's audio node (a rack may supply that very audio input).
            if (scope != SignalPaths::Scope::Direct && source && r.midi && r.to.track)
                for (Id module : midiFollowers(s, *r.to.track, source))
                    add(CycleEdgeKind::NotesFollow, *source, s.modules.find(module)->rack, true);
        }
        if (scope != SignalPaths::Scope::All) return;
        // A modulation route is an edge from its source's rack to the node
        // that applies its target.
        for (const auto& e : s.modulations) {
            if (skipRoutes && skipRoutes->count(e.id)) continue;
            const RackModule* m = s.modules.find(e.value->source.module);
            const auto target = targetNode(e.value->target);
            if (!m || !target) continue;  // reported by modulations()
            add(CycleEdgeKind::Modulation, m->rack, *target, false, e.id);
        }
    }

    CycleGraph cycleGraph(const std::vector<CycleEdge>& removed = {}) {
        CycleGraph g;
        visitEdges([&](CycleEdge edge, Connection connection) {
            if (removed.empty() || std::find(removed.begin(), removed.end(), edge) == removed.end())
                g[edge.from].push_back(connection);
        });
        return g;
    }

    void routes() {
        for (const auto& e : s.routes) {
            const Route& r = *e.value;
            auto endOk = [&](const RouteEnd& x, const char* field, bool from) {
                const int n = (x.track ? 1 : 0) + (x.hwChannels ? 1 : 0) + (x.midiDevice ? 1 : 0) +
                              (x.fx ? 1 : 0) + (x.module ? 1 : 0);
                if (n != 1)
                    fail(at("routes", e.id, field),
                         "exactly one of track, fx, hw_channels, midi_device, module");
                if (x.module) {
                    const RackModule* m = s.modules.find(*x.module);
                    const std::string_view want = from ? (r.midi ? kNotesOutModule : kOutModule)
                                                       : (r.midi ? kNotesModule : kInModule);
                    if (!m)
                        fail(at("routes", e.id, field),
                             "module " + x.module->str() + " does not exist");
                    else if (m->type != want)
                        fail(
                            at("routes", e.id, field),
                            x.module->str() + (from ? (r.midi ? " is not a Note Out module (MIDI "
                                                                "routes come from Note Out modules)"
                                                              : " is not an Out module (routes "
                                                                "come from Out modules)")
                                                    : " is not an In module (routes go to In "
                                                      "modules)"));
                }
                if (!from && x.midiDevice && x.midiDevice->empty())
                    fail(at("routes", e.id, field), "a MIDI device name must not be empty");
                if (!from && x.midiDevice && !r.midi)
                    fail(at("routes", e.id, field), "a MIDI output requires MIDI routing");
                if (from && x.fx)
                    fail(at("routes", e.id, field), "a route cannot come from a plug-in's key");
                if (x.track && !s.tracks.contains(*x.track))
                    fail(at("routes", e.id, field), "track " + x.track->str() + " does not exist");
                if (x.fx && !trackOfFx(s, *x.fx))
                    fail(at("routes", e.id, field),
                         x.fx->str() + " is not in a track's FX chain (a key route needs one)");
            };
            endOk(r.from, "from", true);
            endOk(r.to, "to", false);
            const auto* sourceModule = r.from.module ? s.modules.find(*r.from.module) : nullptr;
            const bool notesOut = sourceModule && sourceModule->type == kNotesOutModule;
            if (r.to.midiDevice && (r.from.midiDevice || r.from.hwChannels))
                fail(at("routes", e.id, "from"),
                     "a hardware MIDI output requires a channel or Note Out source");
            if (r.midi && !r.from.midiDevice) {
                const Track* source = r.from.track ? s.tracks.find(*r.from.track) : nullptr;
                const Track* target = r.to.track ? s.tracks.find(*r.to.track) : nullptr;
                const RackModule* destination =
                    r.to.module ? s.modules.find(*r.to.module) : nullptr;
                if (!(notesOut || (source && source->type == StripType::Channel)) ||
                    !(r.to.midiDevice ||
                      (destination ? destination->type == kNotesModule
                                   : target && target->type == StripType::Channel)))
                    fail(at("routes", e.id),
                         "MIDI sends connect channels/Note Out to channels/Notes");
                if (r.volumeDb != 0 || r.pan.percent || r.mono || r.phaseInvert ||
                    !r.channels.from.empty() || !r.channels.to.empty())
                    fail(at("routes", e.id), "MIDI sends have no audio controls");
                for (const auto& learn : r.learn)
                    if (learn.param != "mute")
                        fail(at("routes", e.id, "learn"), "MIDI sends can learn mute only");
            } else if (r.from.module && r.to.track) {
                // A channel takes an Out as its input; a buss or master takes
                // it as a rack send, level and mute only (ADR-0062).
                const Track* t = s.tracks.find(*r.to.track);
                if (t && t->type == StripType::Channel && t->record.input != e.id)
                    fail(at("routes", e.id, "to"),
                         "a route from an Out module is its channel's record input");
                if (t && t->type != StripType::Channel &&
                    (r.tap != Tap::PostFader || r.pan.percent || r.mono || r.phaseInvert ||
                     !r.channels.from.empty() || !r.channels.to.empty()))
                    fail(at("routes", e.id), "a rack send has level and mute only");
                if (t && t->type != StripType::Channel)
                    for (const auto& learn : r.learn)
                        if (learn.param != "volume" && learn.param != "mute")
                            fail(at("routes", e.id, "learn"),
                                 "a rack send can learn level and mute only");
            } else if (r.from.module && !r.to.track) {
                fail(at("routes", e.id, "to"), "an Out module feeds a channel, buss or master");
            }
            if (r.to.module && !r.midi && !r.from.track)
                fail(at("routes", e.id, "from"), "an In module takes a send from a track");
        }
        const CycleGraph g = cycleGraph();
        const std::vector<Id> cycle = findCycle(g);
        if (cycle.empty()) return;
        const Id next = cycle.back();
        bool midi = false;
        std::optional<Id> modulation;
        std::string path;
        for (std::size_t k = 0; k + 1 < cycle.size(); ++k) {
            for (const auto& edge : g.at(cycle[k])) {
                if (edge.to != cycle[k + 1]) continue;
                midi |= edge.midi;
                if (!modulation) modulation = edge.modulation;
            }
            path += (path.empty() ? "" : " -> ") + cycle[k].str();
        }
        if (modulation) {
            // A rack's own rack send has its level applied at the rack: a
            // cycle of one node.
            const bool self = cycle.size() == 2;
            errors.emplace_back("modulation.cycle",
                                "modulation " + modulation->str() + " closes a cycle: " + path +
                                    " -> " + next.str(),
                                "/modulations/" + modulation->str(),
                                self
                                    ? "a rack cannot modulate its own rack send's level, which "
                                      "it applies itself: modulate the destination's volume instead"
                                    : "a rack cannot modulate what it hears: modulate another "
                                      "track, or remove the send into the rack's In module");
            return;
        }
        if (midi) {
            errors.emplace_back("route.cycle", "routing cycle: " + path + " -> " + next.str(),
                                "/routes",
                                "change the MIDI route or Notes source so the "
                                "destination does not feed the source");
            return;
        }
        fail("/routes", next.kind == Kind::Rack ? "routing cycle through rack " + next.str() +
                                                      " (a track that feeds it hears it)"
                                                : "routing cycle through " + next.str());
    }

    void context() {
        std::set<std::pair<ContextType, double>> seen;
        std::size_t keys = 0, chords = 0;
        for (const auto& e : s.context) {
            const ContextPoint& p = *e.value;
            (p.type == ContextType::Key ? keys : chords)++;
            if (!seen.insert({p.type, p.beat}).second)
                fail(at("context/points", e.id, "beat"),
                     std::string("two ") + (p.type == ContextType::Key ? "key" : "chord") +
                         " points at beat " + std::to_string(p.beat));
        }
        if (keys > kMaxContextPoints || chords > kMaxContextPoints)
            fail("/context/points",
                 "more than " + std::to_string(kMaxContextPoints) + " context points of one type");
    }

    void racks() {
        if (s.racks.size() > kMaxRacks)
            fail("/racks", "more than " + std::to_string(kMaxRacks) + " racks");
        struct Count {
            std::size_t modules = 0, cables = 0, outs = 0, ins = 0, modOuts = 0;
        };
        std::map<Id, Count> counts;
        for (const auto& e : s.racks) {
            const Track* t = s.tracks.find(e.value->track);
            if (!t)
                fail(at("racks", e.id, "track"),
                     "track " + e.value->track.str() + " does not exist");
            else if (t->type != StripType::Channel)
                fail(at("racks", e.id, "track"), "a rack's home is a channel");
        }
        for (const auto& e : s.modules) {
            const RackModule& m = *e.value;
            if (!s.racks.contains(m.rack))
                fail(at("modules", e.id, "rack"), "rack " + m.rack.str() + " does not exist");
            if (m.type.empty()) fail(at("modules", e.id, "type"), "a module has a type");
            if (!std::isfinite(m.x) || !std::isfinite(m.y) || std::abs(m.x) > kMaxRackCoordinate ||
                std::abs(m.y) > kMaxRackCoordinate)
                fail(at("modules", e.id, "x"), "a module's place is finite, within ±1e6");
            if (!m.params.isObject()) fail(at("modules", e.id, "params"), "params is an object");
            if (m.fx && m.type != kPluginModule)
                fail(at("modules", e.id, "fx"), "only a plugin module holds a plug-in");
            if (!m.fx && m.type == kPluginModule)
                fail(at("modules", e.id, "fx"), "a plugin module holds a plug-in (fx)");
            if ((m.source || m.sourceOff) && m.type != kNotesModule)
                fail(at("modules", e.id, "source"), "only a Notes module plays a track's MIDI");
            if (!m.sourceSends && m.type != kNotesModule)
                fail(at("modules", e.id, "source_sends"),
                     "only a Notes module hears its source track's sends");
            if (m.device && m.type != kNotesModule)
                fail(at("modules", e.id, "device"), "only a Notes module plays a MIDI input");
            if (m.source && !s.tracks.contains(*m.source))
                fail(at("modules", e.id, "source"), "track " + m.source->str() + " does not exist");
            Count& c = counts[m.rack];
            ++c.modules;
            if (m.type == kOutModule) ++c.outs;
            if (m.type == kInModule) ++c.ins;
            if (m.type == kModOutModule) ++c.modOuts;
        }
        std::set<std::pair<std::string, std::string>> joined;
        for (const auto& e : s.cables) {
            const Cable& cable = *e.value;
            const auto from = rackOfEnd(s, cable.from), to = rackOfEnd(s, cable.to);
            if (cable.from.object.kind != Kind::Module || !from)
                fail(at("cables", e.id, "from"), "from " + cable.from.str() + " is not a module's");
            if (!to)
                fail(at("cables", e.id, "to"),
                     "to " + cable.to.str() + " is not a module's or a plugin module's plug-in");
            if (from && to && *from != *to)
                fail(at("cables", e.id, "to"), "a cable joins modules of one rack");
            if (cable.from.key.empty() || cable.to.key.empty())
                fail(at("cables", e.id), "a cable's ends name a port or parameter");
            if (cable.to.object.kind == Kind::Fx && !cable.amount)
                fail(at("cables", e.id, "amount"), "a cable to a parameter has an amount");
            if (cable.amount && !std::isfinite(*cable.amount))
                fail(at("cables", e.id, "amount"), "the amount is finite");
            if (!joined.insert({cable.from.str(), cable.to.str()}).second)
                fail(at("cables", e.id),
                     "another cable joins " + cable.from.str() + " and " + cable.to.str());
            if (from) ++counts[*from].cables;
        }
        for (const auto& [rack, c] : counts) {
            const std::string p = "/racks/" + rack.str();
            if (c.modules > kMaxRackModules)
                fail(p, "more than " + std::to_string(kMaxRackModules) + " modules");
            if (c.cables > kMaxRackCables)
                fail(p, "more than " + std::to_string(kMaxRackCables) + " cables");
            if (c.outs > kMaxRackOuts)
                fail(p, "more than " + std::to_string(kMaxRackOuts) + " Out modules");
            if (c.ins > kMaxRackIns)
                fail(p, "more than " + std::to_string(kMaxRackIns) + " In modules");
            if (c.modOuts > kMaxRackModOuts)
                fail(p, "more than " + std::to_string(kMaxRackModOuts) + " Mod Out modules");
        }
    }

    // Modulation routes. Cycles are
    // found with the routes.
    void modulations() {
        if (s.modulations.size() > kMaxModulations)
            fail("/modulations",
                 "more than " + std::to_string(kMaxModulations) + " modulation routes");
        std::set<std::tuple<Id, std::string, Id, std::string>> seen;
        for (const auto& e : s.modulations) {
            const Modulation& m = *e.value;
            const RackModule* source = s.modules.find(m.source.module);
            if (!source || source->type != kModOutModule)
                fail(at("modulations", e.id, "source"),
                     m.source.module.str() + " is not a Mod Out module");
            else if (!modOutInput(m.source.input))
                fail(at("modulations", e.id, "source"),
                     "\"" + m.source.input + "\" is not a Mod Out input (in_1 .. in_" +
                         std::to_string(kModOutInputs) + ")");
            const Id o = m.target.object;
            const std::string& param = m.target.param;
            double range = 0;  // the depth's bound; 0: not a target
            if (o.kind == Kind::Fx && trackOfChainFx(o)) {
                range = 1;
            } else if (const Track* t = o.kind == Kind::Track ? s.tracks.find(o) : nullptr) {
                if (param == "volume") range = 48;
                if (param == "pan") range = 200;
                if (param == "width" && t->type != StripType::Master) range = 200;
            } else if (const Route* r = o.kind == Kind::Route ? s.routes.find(o) : nullptr) {
                const bool send =
                    !r->midi && ((r->from.track && r->to.track) || rackSendHome(s, *r).has_value());
                if (send && param == "volume") range = 48;
            }
            if (range == 0) {
                fail(at("modulations", e.id, "target"),
                     o.str() + " " + param +
                         " cannot be modulated (a plug-in parameter in a track's chain or input "
                         "chain or a take's chain; a track's volume, pan or width; a send's "
                         "volume)");
                continue;
            }
            if (!std::isfinite(m.depth) || std::abs(m.depth) > range)
                fail(at("modulations", e.id, "depth"),
                     "depth must be within ±" + std::to_string(static_cast<int>(range)));
            if (!seen.emplace(m.source.module, m.source.input, o, param).second)
                fail(at("modulations", e.id), "another route joins " + m.source.module.str() + "." +
                                                  m.source.input + " and " + o.str() + " " + param);
        }
    }

    static bool modOutInput(const std::string& key) {
        for (int i = 1; i <= kModOutInputs; ++i)
            if (key == "in_" + std::to_string(i)) return true;
        return false;
    }

    void envelopes() {
        for (const auto& e : s.envelopes) {
            const Envelope& env = *e.value;
            const Id o = env.target.object;
            const bool ok =
                (o.kind == Kind::Track && s.tracks.contains(o)) ||
                (o.kind == Kind::Group && s.groups.contains(o) && s.groups.find(o)->vca) ||
                (o.kind == Kind::Route && s.routes.contains(o)) ||
                (o.kind == Kind::Fx && s.fx.contains(o)) ||
                (o.kind == Kind::Take && s.takes.contains(o)) ||
                (o.kind == Kind::Module && s.modules.contains(o));
            if (!ok) fail(at("envelopes", e.id, "target"), "target " + o.str() + " does not exist");
            for (std::size_t i = 1; i < env.points.size(); ++i)
                if (env.points[i].pos < env.points[i - 1].pos) {
                    fail(at("envelopes", e.id, "points"), "points are not sorted by position");
                    break;
                }
        }
        for (const auto& e : s.regions)
            if (e.value->end < e.value->start)
                fail(at("rulers/regions", e.id, "end"), "region ends before it starts");
        for (const auto& e : s.autoItems) {
            const AutomationItem& ai = *e.value;
            const Envelope* env = s.envelopes.find(ai.envelope);
            if (!env)
                fail(at("automation_items", e.id, "envelope"),
                     "envelope " + ai.envelope.str() + " does not exist");
            else if (env->target.object.kind == Kind::Take)
                fail(at("automation_items", e.id, "envelope"),
                     "automation items sit on track, route and plugin envelopes");
            if (!(ai.length > 0) || !(ai.sourceLength > 0))
                fail(at("automation_items", e.id, "length"), "lengths must be positive");
            for (std::size_t i = 1; i < ai.points.size(); ++i)
                if (ai.points[i].pos < ai.points[i - 1].pos) {
                    fail(at("automation_items", e.id, "points"), "points are not sorted");
                    break;
                }
            music(ai.music, "automation_items", e.id);
        }
    }
};

}  // namespace

namespace {
// The outermost positions and values of a curve. They stand for all of its points: a curve may
// hold a million and is checked at every edit, whatever the edit changes.
struct Extent {
    double first = 0, last = 0;
    std::array<double, 2> value{};  // the lowest and the highest
    bool empty = true, finite = true;
    std::span<const double> values() const { return {value.data(), empty ? 0 : value.size()}; }
};
Extent extentOf(const std::vector<EnvPoint>& points) {
    Extent x;
    double before = 0;
    for (const EnvPoint& pt : points) {
        if (x.empty) {
            x.first = x.last = pt.pos;
            x.value = {pt.value, pt.value};
            before = pt.value;
            x.empty = false;
        }
        // A step between two values can overflow where neither does.
        x.finite &=
            std::isfinite(pt.pos) && std::isfinite(pt.tension) && std::isfinite(pt.value - before);
        x.first = std::min(x.first, pt.pos);
        x.last = std::max(x.last, pt.pos);
        x.value = {std::min(x.value[0], pt.value), std::max(x.value[1], pt.value)};
        before = pt.value;
    }
    return x;
}

Status validateNumbers(const Session& s) {
    const auto validPlayrate = [](double rate, const std::string& path) -> Status {
        if (!std::isfinite(rate) || rate < kMinPlayrate || rate > kMaxPlayrate)
            return Error("playrate.range", "master playrate is outside 0.25..4.0", path,
                         "provide a finite playback ratio from 0.25 to 4.0");
        return {};
    };
    SUPPLE_TRY(validPlayrate(s.project->playrate.rate, "/project/playrate/rate"));
    if (s.project->historyBudgetBytes == 0)
        return Error("history.budget", "history byte budget must be positive",
                     "/project/history_budget_bytes", "use a positive estimated byte budget");
    auto position = [&](double value, Timebase tb, const std::string& path) {
        return tb == Timebase::Time ? checkedSeconds(s, value, path) : checkedBeat(s, value, path);
    };
    for (const auto& e : s.tempo)
        SUPPLE_TRY(checkedBeat(s, e.value->beat, "/tempo/points/" + e.id.str() + "/beat"));
    for (const auto& e : s.meters)
        SUPPLE_TRY(checkedBeat(s, s.timeMap->beatOfBar(e.value->bar),
                               "/tempo/meter/" + e.id.str() + "/bar"));
    const auto& render = s.project->render;
    if (render.isObject() && render.size())
        if (auto valid = schemaOf<Project>().validate(toJson(*s.project)); !valid) {
            Error error = valid.error();
            auto prefix = [](auto&& self, Error& e) -> void {
                e.path = "/project" + e.path;
                for (auto& child : e.details) self(self, child);
            };
            prefix(prefix, error);
            return error;
        }
    if (!render.isObject())
        return Error("schema.type", "render must be an object", "/project/render");
    for (const auto& e : s.media) {
        const auto& md = *e.value;
        const std::string p = "/sources/media/" + e.id.str();
        if (!std::isfinite(md.sampleRate) || md.sampleRate <= 0 || md.frames < 0)
            return numericError(p);
        SUPPLE_TRY(checkedSamples(
            static_cast<long double>(md.frames) / static_cast<long double>(md.sampleRate),
            s.project->sampleRate, p + "/frames"));
        for (std::size_t i = 0; i < md.prints.size(); ++i) {
            const PrintedAudio& part = md.prints[i];
            const std::string at = p + "/prints/" + std::to_string(i);
            for (const double x : {part.start, part.end, part.from, part.to, part.startOffset,
                                   part.playrate, part.pitch, part.round.value_or(0)})
                if (!std::isfinite(x) || std::abs(x) > 1e12) return numericError(at);
            if (!(part.end > part.start))
                return Error("audio.source", "a print of no length", at, "leave it out");
            if (!s.media.contains(part.source))
                return Error("audio.source", "a print of a file that isn't here", at + "/source",
                             "leave it out");
            Take warped;
            warped.stretchMarkers = part.stretchMarkers;
            SUPPLE_TRY(validateWarpMap(warped, at));
        }
    }
    const auto checkSequence = [](const midi::Sequence& seq, const std::string& p) -> Status {
        constexpr auto limit = std::numeric_limits<std::int64_t>::max() / 4;
        if (seq.ppq < 1 || seq.ppq > 32767 || seq.length < 0 || seq.length > limit)
            return numericError(p + "/length");
        for (std::size_t i = 0; i < seq.notes.size(); ++i) {
            const auto& n = seq.notes[i];
            if (n.start < 0 || n.length < 0 || n.start > limit || n.length > limit - n.start)
                return numericError(p + "/notes/" + std::to_string(i));
            if (!n.turns.empty())
                SUPPLE_TRY(detail::checkTurns(n.turns, p + "/notes/" + std::to_string(i) + "/6"));
        }
        for (const auto& c : seq.controls)
            if (c.tick < 0 || c.tick > limit) return numericError(p + "/controls");
        for (const auto& x : seq.sysex)
            if (x.tick < 0 || x.tick > limit) return numericError(p + "/sysex");
        return {};
    };
    for (const auto& e : s.midi) {
        const std::string p = "/sources/midi/" + e.id.str();
        SUPPLE_TRY(checkSequence(e.value->sequence, p + "/sequence"));
        if (e.value->musicBase) SUPPLE_TRY(checkSequence(*e.value->musicBase, p + "/music_base"));
    }
    std::map<Id, long double> repeatedEvents;
    for (const auto& e : s.items) {
        const auto& it = *e.value;
        const std::string p = "/items/" + e.id.str();
        if (!std::isfinite(it.position) || it.position < 0) return numericError(p + "/position");
        if (!std::isfinite(it.length) || it.length < 0 || !std::isfinite(it.position + it.length))
            return numericError(p + "/length");
        const auto span = itemSpan(s, it);
        SUPPLE_TRY(checkedBeat(s, span.startBeat, p + "/position"));
        SUPPLE_TRY(checkedBeat(s, s.timeMap->beatAt(span.endSec), p + "/length"));
        SUPPLE_TRY(checkedSeconds(s, span.startSec, p + "/position"));
        SUPPLE_TRY(checkedSeconds(s, span.endSec, p + "/length"));
        for (auto [name, fade] :
             {std::pair{"fade_in", it.fadeIn}, std::pair{"fade_out", it.fadeOut}}) {
            if (!std::isfinite(fade.length) || fade.length < 0 || !std::isfinite(fade.curve))
                return numericError(p + "/" + name);
            SUPPLE_TRY(checkedSeconds(s, span.startSec + fade.length, p + "/" + name));
        }
        for (Id tk : it.takes) {
            const auto* take = s.takes.find(tk);
            if (!take) continue;  // reference checker supplies the missing-object error
            const std::string tp = "/takes/" + tk.str();
            if (!std::isfinite(take->startOffset)) return numericError(tp + "/start_offset");
            if (!std::isfinite(take->playrate) || !(take->playrate > 0))
                return numericError(tp + "/playrate");
            const double pitchRate = std::exp2(take->pitch / 12);
            if (!std::isfinite(take->pitch) || !std::isfinite(pitchRate) || !(pitchRate > 0))
                return numericError(tp + "/pitch");
            if (!take->source) continue;
            if (take->source->kind == Kind::Media) {
                const auto* md = s.media.find(*take->source);
                if (!md) continue;
                const double speed = take->playrate * (take->preservePitch ? 1 : pitchRate);
                if (!std::isfinite(speed) || !(speed > 0)) return numericError(tp + "/playrate");
                SUPPLE_TRY(checkedSamples(take->startOffset / speed, s.project->sampleRate,
                                          tp + "/start_offset"));
                SUPPLE_TRY(checkedSamples(take->startOffset + (span.endSec - span.startSec) * speed,
                                          md->sampleRate, tp + "/playrate"));
                const long double variantFrames = static_cast<long double>(md->frames) *
                                                  static_cast<long double>(s.project->sampleRate) /
                                                  static_cast<long double>(md->sampleRate) /
                                                  static_cast<long double>(speed);
                if (!std::isfinite(variantFrames) || variantFrames > kMaxMediaFrames)
                    return Error("media.budget", "the take would last more than 2^34 frames",
                                 tp + "/playrate", "increase playrate or use a shorter source");
            } else if (const auto* src = s.midi.find(*take->source)) {
                const auto& seq = src->sequence;
                const double loop = static_cast<double>(seq.length) / seq.ppq;
                const double offset =
                    it.loop && loop > 0 ? std::fmod(take->startOffset, loop) : take->startOffset;
                const double content =
                    (s.timeMap->beatAt(span.endSec) - span.startBeat) * take->playrate + offset;
                if (!std::isfinite(content) || !std::isfinite(take->startOffset * seq.ppq) ||
                    std::abs(take->startOffset * seq.ppq) > static_cast<double>(INT64_MAX / 4))
                    return numericError(tp + "/start_offset");
                const double reps = it.loop && loop > 0 ? 1 + std::floor(content / loop) : 1;
                if (!std::isfinite(reps) || reps < 0 || reps >= std::numeric_limits<int>::max())
                    return numericError(p + "/length");
                // A plan writes out every pass of a loop. What the source holds once is not
                // counted, nor a take that is not heard: a recording always finds its place.
                auto& count = repeatedEvents[it.track];
                if (it.activeTake == tk)
                    count += std::max(0.L, static_cast<long double>(reps) - 1) *
                             (2.L * seq.notes.size() + seq.controls.size());
                if (count > kMaxRepeatedMidiEvents || reps > 1000000)
                    return Error("midi.budget",
                                 "the loops of the track's MIDI items repeat more than " +
                                     std::to_string(kMaxRepeatedMidiEvents) +
                                     " events or 1000000 passes",
                                 p + "/length",
                                 "shorten the item, lengthen its source or thin its controllers");
            }
        }
    }
    // `early`: what is drawn on a take also lies on what its item leaves out before its start.
    auto points = [&](const std::vector<EnvPoint>& pts, const Extent& x, Timebase tb,
                      const std::string& p, bool early = false) -> Status {
        const auto placed = [&](double pos, const std::string& path) {
            return position(early ? std::abs(pos) : pos, tb, path);
        };
        if (x.empty || (x.finite && placed(x.first, p) && placed(x.last, p))) return {};
        // Something is wrong: the walk names the point.
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto at = p + "/" + std::to_string(i);
            SUPPLE_TRY(placed(pts[i].pos, at + "/beat"));
            if (!std::isfinite(pts[i].value) || !std::isfinite(pts[i].tension) ||
                (i && !std::isfinite(pts[i].value - pts[i - 1].value)))
                return numericError(at + "/value");
        }
        return {};
    };
    auto curveOutput = [&](const Envelope* env, double value, const std::string& path) -> Status {
        if (!env || env->target.object.kind == Kind::Fx) return {};
        if (env->target.param == "playrate") return validPlayrate(value, path);
        if (env->target.object.kind == Kind::Track) {
            const auto& param = env->target.param;
            const bool isPosition = param == "width" || param == "pan_left" || param == "pan_right";
            if ((isPosition && (value < -100 || value > 100)) ||
                (param == "pan_boost" && (value < 0 || value > 1)))
                return Error(
                    "env.value", "pan automation value is out of range", path,
                    isPosition ? "use -100 through 100 percent" : "use 0 through 1 (on at 0.5)");
        }
        if (env->target.param == "volume") {
            const double gain = value <= kSilenceDb ? 0 : std::pow(10, value / 20);
            if (!std::isfinite(gain) ||
                gain > static_cast<double>(std::numeric_limits<float>::max()))
                return numericError(path);
        } else if (env->target.param == "pitch") {
            const double speed = std::exp2(value / 12);
            if (!std::isfinite(speed) || !(speed > 0)) return numericError(path);
        }
        return {};
    };
    std::map<Id, std::pair<double, double>> curveBounds;
    for (const auto& e : s.envelopes) {
        const std::string p = "/envelopes/" + e.id.str() + "/points";
        const Extent x = extentOf(e.value->points);
        SUPPLE_TRY(points(e.value->points, x, e.value->timebase, p,
                          e.value->target.object.kind == Kind::Take));
        for (const double value : x.values()) SUPPLE_TRY(curveOutput(e.value.get(), value, p));
        const auto [low, high] =
            curveBounds[e.id] = {std::min(0., x.value[0]), std::max(0., x.value[1])};
        if (!std::isfinite(high - low)) return numericError(p);
    }
    for (const auto& e : s.autoItems) {
        const auto& ai = *e.value;
        const std::string p = "/automation_items/" + e.id.str();
        SUPPLE_TRY(checkedBeat(s, ai.position, p + "/position"));
        if (!(ai.length > 0) || !(ai.sourceLength > 0)) return numericError(p + "/length");
        SUPPLE_TRY(checkedBeat(s, ai.position + ai.length, p + "/length"));
        SUPPLE_TRY(checkedBeat(s, ai.sourceLength, p + "/source_length"));
        const Extent x = extentOf(ai.points);
        SUPPLE_TRY(points(ai.points, x, Timebase::Beats, p + "/points"));
        const auto* envelope = s.envelopes.find(ai.envelope);
        if (envelope &&
            ((envelope->target.object.kind == Kind::Track &&
              (envelope->target.param == "width" || envelope->target.param == "pan_left" ||
               envelope->target.param == "pan_right" || envelope->target.param == "pan_boost")) ||
             (envelope->target.object == kMaster && envelope->target.param == "playrate")))
            for (const double value : x.values())
                SUPPLE_TRY(curveOutput(envelope, value, p + "/points"));
        if (!std::isfinite(ai.baseline) || !std::isfinite(ai.amplitude))
            return numericError(p + "/amplitude");
        auto& bounds = curveBounds[ai.envelope];
        auto include = [&](double value) -> Status {
            if (!std::isfinite(value)) return numericError(p + "/points");
            SUPPLE_TRY(curveOutput(s.envelopes.find(ai.envelope), value, p + "/points"));
            bounds.first = std::min(bounds.first, value);
            bounds.second = std::max(bounds.second, value);
            if (!std::isfinite(bounds.second - bounds.first)) return numericError(p + "/points");
            return {};
        };
        if (ai.points.empty()) SUPPLE_TRY(include(ai.baseline));
        for (const double value : x.values())
            SUPPLE_TRY(include(ai.baseline + ai.amplitude * (value - ai.baseline)));
    }
    for (const auto& e : s.markers)
        SUPPLE_TRY(
            position(e.value->pos, e.value->timebase, "/rulers/markers/" + e.id.str() + "/pos"));
    for (const auto& e : s.regions) {
        const auto& r = *e.value;
        SUPPLE_TRY(position(r.start, r.timebase, "/rulers/regions/" + e.id.str() + "/start"));
        SUPPLE_TRY(position(r.end, r.timebase, "/rulers/regions/" + e.id.str() + "/end"));
    }
    for (const auto& e : s.context)
        SUPPLE_TRY(
            position(e.value->beat, Timebase::Beats, "/context/points/" + e.id.str() + "/beat"));
    return automationExpansionBudget(s);
}

}  // namespace

Status checkStructure(const Session& s, bool editValidated, EditTxn::Source source) {
    SUPPLE_TRY(validateAudioWarp(s));
    if (!editValidated) SUPPLE_TRY(validateNumbers(s));
    Checker c{s, {}, {}, nullptr};
    if (!(s.project->sampleRate >= 8000 && s.project->sampleRate <= 384000))
        c.fail("/project/sample_rate", "sample rate out of range");
    if (source == EditTxn::Source::Model) {
        if (auto strips = validateStripRules(s); !strips) {
            Error error = std::move(strips).error();
            error.code = "model.invariant";
            return error;
        }
    }
    if (!editValidated) SUPPLE_TRY(validateGroups(s));
    c.counters();
    c.tracks();
    c.itemsAndTakes();
    c.fx();
    c.routes();
    c.racks();
    c.modulations();
    c.context();
    c.envelopes();
    checkLauncher(s, c.errors);     // scenes and clips
    checkTakeContext(s, c.errors);  // a take's context and follow (ADR-0098)
    if (c.errors.empty()) return {};
    if (c.errors.size() == 1) return c.errors.front();
    Error e("model.invariant", std::to_string(c.errors.size()) + " invariant violations");
    e.details = std::move(c.errors);
    return e;
}

Status validateNumeric(const Session& s) {
    SUPPLE_TRY(validateAudioWarp(s, false));
    return validateNumbers(s);
}

Status checkInvariants(const Session& s) {
    SUPPLE_TRY(checkStructure(s, false, EditTxn::Source::Model));
    return validateFrozenState(s);
}

std::vector<std::pair<Id, std::string>> dropUnplayableModulations(Session& s) {
    std::vector<std::pair<Id, std::string>> dropped;
    const std::string prefix = "/modulations/mr_";
    while (!s.modulations.empty()) {
        Checker c{s, {}, {}, nullptr};
        c.modulations();  // gone or unfit referents first, then cycles
        if (c.errors.empty()) c.routes();
        std::optional<Id> id;
        std::string why;
        for (const Error& e : c.errors) {
            if (e.path.compare(0, prefix.size(), prefix) != 0) continue;
            const auto end = e.path.find('/', prefix.size());
            id = Id::parse(e.path.substr(1 + std::string("modulations/").size(),
                                         end == std::string::npos
                                             ? std::string::npos
                                             : end - 1 - std::string("modulations/").size()));
            why = e.message;
            break;
        }
        if (!id) break;
        IdMap<Modulation>::Builder b(s.modulations);
        b.erase(*id);
        s.modulations = b.build();
        dropped.emplace_back(*id, why);
    }
    return dropped;
}

std::vector<Id> modulationsClosingCycles(const Session& s, const std::vector<Id>& ordered) {
    std::set<Id> skip(ordered.begin(), ordered.end());
    std::vector<Id> closing;
    for (Id id : ordered) {
        skip.erase(id);
        Checker c{s, {}, {}, &skip};
        c.routes();
        if (std::any_of(c.errors.begin(), c.errors.end(),
                        [](const Error& e) { return e.code == "modulation.cycle"; })) {
            closing.push_back(id);
            skip.insert(id);
        }
    }
    return closing;
}

std::string_view cycleEdgeWord(CycleEdgeKind kind) {
    switch (kind) {
        case CycleEdgeKind::ParentSend:
            return "parent_send";
        case CycleEdgeKind::Route:
            return "route";
        case CycleEdgeKind::NotesFollow:
            return "notes_follow";
        case CycleEdgeKind::Modulation:
            return "modulation";
        case CycleEdgeKind::Count:
            break;
    }
    return "";
}

SignalPaths::SignalPaths(const Session& s, Scope scope, std::optional<Id> ignoredRoute) {
    Checker c{s, {}, {}, nullptr};
    c.visitEdges([this](CycleEdge edge, Connection) { next_[edge.from].push_back(edge.to); }, scope,
                 ignoredRoute);
}

bool SignalPaths::reaches(Id from, Id to) {
    // Matrix rows ask about many destinations from the same node. Retain
    // just that search tree, visiting siblings in the command's DFS order.
    if (from == to) return true;
    if (start_ != from) {
        start_ = from;
        parent_.clear();
        std::vector<std::pair<Id, Id>> pending{{from, from}};
        while (!pending.empty()) {
            const auto [at, via] = pending.back();
            pending.pop_back();
            if (!parent_.emplace(at, via).second) continue;
            if (auto it = next_.find(at); it != next_.end())
                for (auto child = it->second.rbegin(); child != it->second.rend(); ++child)
                    pending.emplace_back(*child, at);
        }
    }
    return parent_.contains(to);
}

std::optional<std::vector<Id>> SignalPaths::cycle(Id from, Id to) {
    if (!reaches(to, from)) return {};
    std::vector<Id> path{from};
    while (path.back() != to) path.push_back(parent_.at(path.back()));
    std::reverse(path.begin(), path.end());
    path.push_back(to);
    return path;
}

std::vector<CycleEdge> cycleEdges(const Session& s) {
    Checker c{s, {}, {}, nullptr};
    std::vector<CycleEdge> out;
    c.visitEdges([&](CycleEdge edge, Connection) { out.push_back(edge); });
    return out;
}

bool hasCycleWithout(const Session& s, const std::vector<CycleEdge>& removed) {
    Checker c{s, {}, {}, nullptr};
    return !findCycle(c.cycleGraph(removed)).empty();
}

std::vector<StrandedModulation> strandedModulations(const Session& s) {
    std::vector<StrandedModulation> out;
    Checker c{s, {}, {}, nullptr};
    c.modulations();
    const std::string prefix = "/modulations/";
    for (const Error& e : c.errors) {
        if (e.path.compare(0, prefix.size(), prefix) != 0) continue;
        const auto slash = e.path.find('/', prefix.size());
        if (slash == std::string::npos) continue;
        const std::string field = e.path.substr(slash + 1);
        if (field != "source" && field != "target") continue;
        const auto id = Id::parse(e.path.substr(prefix.size(), slash - prefix.size()));
        if (id && (out.empty() || out.back().route != *id))
            out.push_back({*id, field == "source", e.message});
    }
    return out;
}

}  // namespace supple::model

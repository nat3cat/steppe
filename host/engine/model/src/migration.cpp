// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "migration.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>

#include "project_warnings.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/env_curve.h"
#include "supple/model/follow.h"
#include "supple/model/stretched_together.h"
#include "supple/model/take_owner.h"
#include "take_sound.h"

namespace supple::model {
namespace {
std::string text(const json::Value* v) { return v && v->isString() ? v->asString() : ""; }

// Sets source_sends false on each Notes module whose source track (its
// `source`, else its rack's home track) receives a MIDI route from a track or
// module. Malformed entries are left to schema validation.
void migrateNotesSends(json::Value& doc) {
    auto* modules = doc.asObject().find("modules");
    const auto* routes = doc.find("routes");
    const auto* racks = doc.find("racks");
    if (!modules || !modules->isObject() || !routes || !routes->isObject()) return;
    std::set<std::string> fed;
    for (const auto& r : routes->asObject()) {
        const auto* midi = r.value.find("midi");
        const auto* from = r.value.find("from");
        const auto* to = r.value.find("to");
        if (!midi || midi->isNull() || !from || !to) continue;
        if (from->find("module") || from->find("track"))
            if (const std::string track = text(to->find("track")); !track.empty())
                fed.insert(track);
    }
    for (auto& m : modules->asObject()) {
        if (!m.value.isObject() || text(m.value.find("type")) != kNotesModule) continue;
        std::string track = text(m.value.find("source"));
        if (track.empty() && racks && racks->isObject())
            if (const auto* rack = racks->find(text(m.value.find("rack"))))
                track = text(rack->find("track"));
        if (fed.contains(track)) m.value["source_sends"] = false;
    }
}

// Before 2.10 only a chain's first plug-in with a note input heard the
// track's MIDI, and plug-ins' note output went nowhere. A chain of one
// plug-in sounds the same on the bus; a longer one keeps the old behaviour.
void migrateChainMidi(json::Value& doc) {
    auto* tracks = doc.asObject().find("tracks");
    if (!tracks || !tracks->isObject()) return;
    for (auto& t : tracks->asObject())
        if (const auto* chain = t.value.find("chain");
            t.value.isObject() && chain && chain->isArray() && chain->size() >= 2)
            t.value["chain_midi"] = "instrument";
}

// Before 2.9 a take's pan went by the sin/cos law too, and by none in the middle. It is a balance
// now, which leaves the near side as it is: each take gets the pan that has the same far side, and
// the level that the near side had. Those that an envelope pans, which cannot be told that way.
std::set<std::string> migrateTakePans(json::Value& doc) {
    auto* takes = doc.asObject().find("takes");
    if (!takes || !takes->isObject()) return {};
    for (auto& take : takes->asObject()) {
        const auto* pan = take.value.find("pan");
        const auto* gain = take.value.find("gain_db");
        if (!pan || !pan->isNumber() || pan->asDouble() == 0 || (gain && !gain->isNumber()))
            continue;
        const double p = std::min(1.0, std::fabs(pan->asDouble()) / 100);
        const double angle = (1 + p) * std::numbers::pi / 4;
        const double nearSide = std::sin(angle), farSide = p < 1 ? std::cos(angle) : 0;
        take.value["gain_db"] =
            std::max(kSilenceDb, (gain ? gain->asDouble() : 0) + 20 * std::log10(nearSide));
        // Next to the middle the sides may round to a far one that is louder.
        take.value["pan"] = std::copysign(
            200 / std::numbers::pi * std::acos(std::min(1.0, farSide / nearSide)), pan->asDouble());
    }
    std::set<std::string> byEnvelope;
    if (const auto* envelopes = doc.find("envelopes"); envelopes && envelopes->isObject())
        for (const auto& envelope : envelopes->asObject())
            if (const auto* target = envelope.value.find("target");
                target && text(target->find("param")) == "pan" &&
                takes->find(text(target->find("object"))))
                byEnvelope.insert(text(target->find("object")));
    return byEnvelope;
}

// Before 2.9 there was one pan law, sin/cos, and a loss of 3.5 dB at every sum beside it.
// The balance of a mix is in the law, so the file keeps that one. The loss was the same for
// every strip; only the user can take it back without rewriting what the faders and their
// envelopes say.
void migratePanLaw(json::Value& doc, const ProjectWarnings& warn) {
    auto* project = doc.asObject().find("project");
    if (!project || !project->isObject() || project->find("pan_law")) return;
    if (const auto takes = migrateTakePans(doc); !takes.empty()) {
        std::string names;
        std::size_t named = 0;
        for (const std::string& take : takes) {
            if (++named > 10) break;
            names += (names.empty() ? "" : ", ") + take;
        }
        if (takes.size() > 10) names += " and " + std::to_string(takes.size() - 10) + " more";
        warn("project.take_pan",
             "the project is from before a take's pan was a balance: with a pan envelope, " +
                 names + (takes.size() == 1 ? " plays" : " play") +
                 " up to 3 dB louder towards the middle",
             "/takes");
    }
    const auto* tracks = doc.find("tracks");
    if (!tracks || !tracks->isObject() ||
        std::none_of(tracks->asObject().begin(), tracks->asObject().end(), [](const auto& t) {
            return t.value.isObject() && text(t.value.find("type")) != "master";
        }))
        return;
    (*project)["pan_law"] = json::Value::object({{"db", -3}});
    warn("project.levels",
         "the project is from before pan laws could be chosen. It keeps the -3 dB law it was "
         "mixed with, but every strip on the way to the master now passes about 3.5 dB more "
         "level: lower the strips or the master to match",
         "/project/pan_law");
}

// Before 2.4 a master's hardware output could be written as a route to
// hw_channels, which nothing played (ADR-0056): it becomes the master's
// hw_output (its first such route), and the route goes.
void migrateMasterOutputs(json::Value& doc, const ProjectWarnings& warn) {
    if (auto* routes = doc.asObject().find("routes"); routes && routes->isObject()) {
        auto* tracks = doc.asObject().find("tracks");
        std::vector<std::string> moved;
        for (const auto& entry : routes->asObject()) {
            const json::Value* from = entry.value.find("from");
            const json::Value* to = entry.value.find("to");
            const json::Value* channels = to ? to->find("hw_channels") : nullptr;
            const json::Value* source = from ? from->find("track") : nullptr;
            if (!channels || !channels->isArray() || !source || !source->isString() || !tracks ||
                !tracks->isObject())
                continue;
            json::Value* track = tracks->asObject().find(source->asString());
            const json::Value* type = track ? track->find("type") : nullptr;
            if (!track || !track->isObject() || !type || !type->isString() ||
                type->asString() != "master")
                continue;
            if (!track->find("hw_output")) {
                json::Value out = json::Value::array();
                for (std::size_t i = 0; i < channels->size() && i < 2; ++i)
                    out.push_back(channels->at(i));
                (*track)["hw_output"] = std::move(out);
            }
            moved.push_back(entry.key);
        }
        for (const auto& id : moved) {
            routes->asObject().erase(id);
            warn("project.hw_output_route",
                 "moved a master's hardware-output route into its "
                 "hw_output",
                 json::pointerJoin("/routes", id));
        }
    }
}

// Before 2.2 "groups" was anyone's. What it holds never becomes a track group
// merely by opening the file: it is kept among the extensions, and new groups
// are numbered past its ids.
Status migrateOpaqueGroups(json::Value& doc, const ProjectWarnings& warn) {
    if (!doc.find("groups")) return okStatus();
    auto legacy = doc["groups"];
    std::uint32_t next = 1;
    if (legacy.isObject())
        for (const auto& entry : legacy.asObject())
            if (auto id = Id::parse(entry.key); id && id->kind == Kind::Group) {
                if (id->n == UINT32_MAX)
                    return Error("project.id", "legacy group id exhausted", "/groups/" + entry.key,
                                 "use a smaller group token");
                next = std::max(next, id->n + 1);
            }
    if (auto* extensions = doc.find("extensions"); extensions && !extensions->isObject())
        return Error("schema.type", "expected an extensions object", "/extensions",
                     "keep extensions as an object");
    std::string key = "legacy_track_groups";
    for (int suffix = 1; doc["extensions"].find(key); ++suffix)
        key = "legacy_track_groups_" + std::to_string(suffix);
    doc["extensions"][key] = std::move(legacy);
    doc.asObject().erase("groups");
    if (auto* project = doc.asObject().find("project"); project && project->isObject()) {
        json::Value& counters = (*project)["next_ids"];
        if (counters.isNull()) counters = json::Value::object();
        if (counters.isObject()) {
            const auto* saved = counters.find("gr");
            if (!saved || (saved->isInt() && saved->asInt() < static_cast<std::int64_t>(next)))
                counters["gr"] = next;
        }
    }
    warn("project.groups_legacy", "preserved inactive legacy groups in extensions." + key,
         "/groups");
    return okStatus();
}

// A rack said whether its cables wait for each other beside a plug-in with latency. They never do
// now; it is heard only where the rack has a plug-in.
void dropRackAlign(json::Value& doc, const ProjectWarnings& warn) {
    auto* racks = doc.asObject().find("racks");
    if (!racks || !racks->isObject()) return;
    std::set<std::string> withPlugins;
    if (const auto* modules = doc.find("modules"); modules && modules->isObject())
        for (const auto& m : modules->asObject())
            if (m.value.find("fx")) withPlugins.insert(text(m.value.find("rack")));
    for (auto& r : racks->asObject()) {
        const auto* align = r.value.find("align");
        if (!align) continue;
        const bool on = align->isBool() && align->asBool();
        r.value.asObject().erase("align");
        if (on && withPlugins.contains(r.key))
            warn("project.rack_align",
                 "the cables of rack " + r.key +
                     " no longer wait for a plug-in with latency: put an Align module where its "
                     "paths meet",
                 "/racks/" + r.key);
    }
}

}  // namespace

void migrateStep(Invocation& step) {
    // As dropRackAlign.
    if (*step.minor < 34 && (step.command == "rack.add" || step.command == "rack.set") &&
        step.args.isObject())
        step.args.asObject().erase("align");
}

namespace {
// What a track recorded from, for a warning.
std::string inputText(const Session& s, Id id) {
    const auto* r = s.routes.find(id);
    std::string text = "input";
    if (r && r->from.midiDevice)
        text = "MIDI input " + (r->from.midiDevice->empty() ? "*" : *r->from.midiDevice);
    else if (r && r->from.module)
        text = "rack input " + r->from.module->str();
    else if (r && r->from.hwChannels) {
        text = "audio input";
        for (int channel : *r->from.hwChannels) text += " " + std::to_string(channel);
    }
    return text + " (" + id.str() + ")";
}

void removeInput(const Session& s, EditTxn& tx, Id id) {
    for (const auto& env : s.envelopes)
        if (env.value->target.object == id) {
            for (const auto& item : s.autoItems)
                if (item.value->envelope == env.id) tx.remove<AutomationItem>(item.id);
            tx.remove<Envelope>(env.id);
        }
    tx.remove<Route>(id);
}

void warnInput(const ProjectWarnings& warn, const Session& s, Id track, const std::string& kept,
               const std::string& dropped) {
    const auto* t = s.tracks.find(track);
    warn("project.input_conflict",
         "track " + (t ? t->name : "") + " (" + track.str() + "): kept " + kept + "; dropped " +
             dropped +
             ". Use another channel for the dropped input; send MIDI to the rack's Notes.",
         "/tracks/" + track.str() + "/record");
}

// Before 2.12 a track could have an audio and a MIDI input at once (ADR-0062).
// A MIDI-only record.input alias is one input; distinct references must be
// resolved.
Result<Session> keepOneInput(Session s, const ProjectWarnings& warn) {
    EditTxn migrated(s, 0);
    bool changed = false;
    for (const auto& entry : s.tracks) {
        const auto& track = *entry.value;
        if (!track.record.input || !track.record.midiInput ||
            track.record.input == track.record.midiInput)
            continue;
        const auto* audio = s.routes.find(*track.record.input);
        const auto* midi = s.routes.find(*track.record.midiInput);
        if (!audio || !midi) continue;  // retain reference errors for validation
        const bool keepMidi = !audio->from.module && !track.chain.empty();
        const Id keep = keepMidi ? *track.record.midiInput : *track.record.input;
        const Id drop = keepMidi ? *track.record.input : *track.record.midiInput;
        migrated.modify<Track>(entry.id, [&](Track& t) {
            t.record.input = keep;
            t.record.midiInput = keepMidi ? std::optional<Id>(keep) : std::nullopt;
        });
        const auto dropped = inputText(s, drop);
        removeInput(s, migrated, drop);
        warnInput(warn, s, entry.id,
                  keepMidi             ? "MIDI input"
                  : audio->from.module ? "rack input"
                                       : "audio input",
                  dropped);
        changed = true;
    }
    if (!changed) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Before 2.19 the points of an envelope on a clip take's FX were timeline
// positions (ADR-0097). They are in clip time, from the clip's start: beats on
// a MIDI clip, seconds on an audio clip. They convert with the clip at 0.
Result<Session> placeClipEnvelopes(Session s) {
    EditTxn migrated(s, 0);
    const auto time = migrated.preview().timeMap;  // a decoded session has none of its own yet
    bool changed = false;
    for (const auto& take : s.takes) {
        const auto owner = takeOwner(s, take.id);
        const Clip* clip = owner && owner->kind == Kind::Clip ? s.clips.find(*owner) : nullptr;
        if (!clip || take.value->chain.empty()) continue;
        for (const auto& e : s.envelopes) {
            const auto& chain = take.value->chain;
            if (std::find(chain.begin(), chain.end(), e.value->target.object) == chain.end())
                continue;
            migrated.modify<Envelope>(e.id, [&](Envelope& env) {
                const bool seconds = env.timebase == Timebase::Time;
                for (auto& p : env.points)
                    p.pos = clip->kind == ClipKind::Midi
                                ? (seconds ? time->beatAt(p.pos) : p.pos)
                                : (seconds ? p.pos : time->secondsAt(p.pos));
                env.timebase = clip->kind == ClipKind::Midi ? Timebase::Beats : Timebase::Time;
            });
            changed = true;
        }
    }
    if (!changed) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Before 2.32 an item that looped played its takes as if they had no stretch
// markers. It keeps sounding that way without them.
Result<Session> dropUnheardWarps(Session s, const ProjectWarnings& warn) {
    EditTxn migrated(s, 0);
    bool changed = false;
    for (const auto& item : s.items) {
        if (!item.value->loop) continue;
        for (const Id id : item.value->takes) {
            const Take* take = s.takes.find(id);
            if (!take || !activeWarp(*take)) continue;
            migrated.modify<Take>(id, [](Take& t) { t.stretchMarkers.clear(); });
            changed = true;
            warn("project.loop_unwarped",
                 "removed the stretch markers of " + id.str() +
                     (take->name.empty() ? "" : " (" + take->name + ")") + ", which " +
                     item.id.str() + " didn't play because it loops: it sounds as before",
                 "/takes/" + id.str() + "/stretch_markers");
        }
    }
    if (!changed) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Before 2.33 a take that didn't keep its pitch was played as if it had no stretch markers. It
// keeps sounding that way without them.
Result<Session> dropUnheardTapeWarps(Session s, const ProjectWarnings& warn) {
    EditTxn migrated(s, 0);
    bool changed = false;
    for (const auto& e : s.takes) {
        const Take& take = *e.value;
        if (keepsPitch(take) || !activeWarp(take)) continue;
        migrated.modify<Take>(e.id, [](Take& t) { t.stretchMarkers.clear(); });
        changed = true;
        warn("project.tape_unwarped",
             "removed the stretch markers of " + e.id.str() +
                 (take.name.empty() ? "" : " (" + take.name + ")") +
                 ", which had no effect because its pitch follows its speed: it sounds as before",
             "/takes/" + e.id.str() + "/stretch_markers");
    }
    if (!changed) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Before 2.32 a take with stretch markers was stretched from where its item begins, alone or with
// its warp peers: a cut was heard, and so was a copy of one microphone without the other. Files
// whose takes would sound different by now keep that sound.
Result<Session> keepWarpStarts(Session s) {
    const StretchedTogether together(s);
    std::set<Id> differ;
    for (const auto& item : s.items)
        for (const Id id : item.value->takes) {
            const Take* take = s.takes.find(id);
            if (!take || !take->source || !activeWarp(*take)) continue;
            std::set<std::pair<Id, double>> heard{{*take->source, take->startOffset}};  // then
            for (const Id with : take->warpPeers)
                if (const Take* peer = s.takes.find(with); peer && peer->source)
                    heard.emplace(*peer->source, peer->startOffset);
            const StretchedRun run = together.of(id);
            const bool begins = std::abs(run.from + take->stretchMarkers.front().itemPos) < 1e-9;
            if (!run.recording || (begins && run.files.size() == heard.size())) continue;
            for (const auto& file : run.files) differ.insert(file.source);
        }
    if (differ.empty()) return s;
    EditTxn migrated(s, 0);
    for (const Id id : differ)
        migrated.modify<MediaSource>(id, [](MediaSource& md) { md.recording = kRecordingUnknown; });
    return migrated.commit(EditTxn::Source::Migration);
}

// Before 2.33 a take was told only by its warp peers what else goes through its stretcher.
Result<Session> keepWarpPeers(Session s) {
    std::set<Id> warped;
    for (const auto& e : s.takes)
        if (!e.value->warpPeers.empty()) warped.insert(e.id);
    if (warped.empty()) return s;
    EditTxn migrated(s, 0);
    keepWarpedWith(migrated, warped);
    if (migrated.changes().empty()) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

double bothGains(double a, double b) {
    return a <= kSilenceDb || b <= kSilenceDb ? kSilenceDb : std::clamp(a + b, kSilenceDb, 24.0);
}

// Before 2.33 the gain of a MIDI take, and of its item or clip, was heard only where the take had
// an instrument of its own. The notes keep the strength they were played with. An owner that also
// has takes that were heard with its gain gives it to those. Where it can't be known the gain
// stays, since one that was set and is gone would be hard to notice, and the warning says what to
// do.
template <class Owner>
bool dropUnheardGains(const Session& s, const IdMap<Owner>& owners, EditTxn& migrated,
                      const ProjectWarnings& warn, const char* section) {
    bool changed = false;
    for (const auto& owner : owners) {
        const double gain = owner.value->gainDb;
        const auto at = std::string("/") + section + "/" + owner.id.str() + "/gain_db";
        std::vector<Id> heard;
        std::vector<std::pair<Id, std::string>> unknown;
        bool dropped = false;
        for (const Id id : owner.value->takes) {
            const Take* take = s.takes.find(id);
            if (!take) continue;
            const TakeSound was =
                takeIsMidi(*take) ? takeSound(s, *take) : TakeSound{Sounds::Yes, {}};
            if (was.how != Sounds::No) {
                heard.push_back(id);
                if (was.how == Sounds::Unknown && bothGains(take->gainDb, gain) != 0)
                    unknown.emplace_back(id, was.plugin);
                continue;
            }
            if (take->gainDb == 0 && gain == 0) continue;
            migrated.modify<Take>(id, [](Take& t) { t.gainDb = 0; });
            dropped = true;
        }
        if (dropped) {
            changed = true;
            if (gain != 0) {
                for (const Id id : heard)
                    migrated.modify<Take>(id,
                                          [&](Take& t) { t.gainDb = bothGains(t.gainDb, gain); });
                migrated.modify<Owner>(owner.id, [](Owner& o) { o.gainDb = 0; });
            }
            warn("project.midi_gain",
                 "removed the gain of " + owner.id.str() +
                     "'s MIDI, which was not heard: it sounds as before",
                 at);
        }
        for (const auto& [id, plugin] : unknown)
            warn("project.midi_gain",
                 "kept the gain of " + owner.id.str() + "'s MIDI, which was heard if " + plugin +
                     " plays its notes. If the track's instrument does, the gain is new to them: "
                     "set it to 0 dB for the sound it had",
                 gain != 0 && !dropped ? at : "/takes/" + id.str() + "/gain_db");
    }
    return changed;
}

Result<Session> dropUnheardGains(Session s, const ProjectWarnings& warn) {
    EditTxn migrated(s, 0);
    const bool items = dropUnheardGains(s, s.items, migrated, warn, "items");
    const bool clips = dropUnheardGains(s, s.clips, migrated, warn, "clips");
    if (!items && !clips) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Before 2.33 a state read while an envelope moved a parameter had the envelope's value, and only
// `params` the plug-in's own. Nothing said so, except that the envelope is there.
Result<Session> markDisplaced(Session s) {
    EditTxn migrated(s, 0);
    bool changed = false;
    for (const auto& entry : s.envelopes) {
        const Envelope& env = *entry.value;
        if (env.target.object.kind != Kind::Fx || !env.active ||
            (env.points.empty() && effectivePoints(s, entry.id).empty()))
            continue;
        const FxInstance* fx = s.fx.find(env.target.object);
        if (!fx || !fx->state) continue;
        for (const auto& [param, value] : fx->params) {
            if (std::to_string(param) != env.target.param) continue;
            migrated.modify<FxInstance>(env.target.object,
                                        [&](FxInstance& x) { x.displaced.insert(param); });
            changed = true;
        }
    }
    if (!changed) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Channels with sound of their own before their effects, items and clips, each with the plug-in
// that decides it where that isn't certain.
std::map<Id, TakeSound> ownSounds(const Session& s) {
    std::map<Id, TakeSound> out;
    const auto add = [&](const auto& owners) {
        for (const auto& e : owners) {
            const Take* take = activeTake(s, e.value.get());
            const TakeSound sound = take ? takeSound(s, *take) : TakeSound{};
            if (sound.how == Sounds::No) continue;
            TakeSound& own = out[e.value->track];
            if (own.how != Sounds::Yes) own = sound;
        }
    };
    add(s.items);
    add(s.clips);
    return out;
}

// Tracks that something plays into.
std::set<Id> fedTracks(const Session& s) {
    std::set<Id> out;
    for (const auto& e : s.tracks) {
        if (e.value->parent && e.value->parentSend.enabled) out.insert(*e.value->parent);
        if (e.value->record.armed) out.insert(e.id);
    }
    for (const auto& e : s.routes)
        if (e.value->to.track && !e.value->midi) out.insert(*e.value->to.track);
    return out;
}

// Whether a drawn mute, which counts in place of the route's own, lets it sound anywhere. None: no
// curve plays.
std::optional<bool> drawnOpen(const Session& s, const EnvTarget& mute) {
    const auto playing = playingEnvelope(s, mute);
    const auto points = playing ? effectivePoints(s, *playing) : std::vector<EnvPoint>{};
    if (points.empty()) return {};
    return std::any_of(points.begin(), points.end(),
                       [](const EnvPoint& point) { return point.value < .5; });
}

// Mutes a route for good: a drawn mute would count in its place, so it is turned off. What was,
// for the message; empty: nothing was drawn.
std::string muteDrawn(const Session& s, EditTxn& to, Id route) {
    to.modify<Route>(route, [](Route& r) { r.mute = true; });
    std::string off;
    for (const auto& e : s.envelopes) {
        if (!e.value->active || e.value->target != EnvTarget{route, "mute"}) continue;
        to.modify<Envelope>(e.id, [](Envelope& env) { env.active = false; });
        off += (off.empty() ? "" : ", ") + e.id.str();
    }
    return off;
}

// Before 2.33 a send before a channel's effects carried what plays into the channel, but not its
// own items and clips, and it took the channels past the pair behind the effects. The song sounds
// as it did where one send can do that, and the rest is said.
Result<Session> keepEarlySends(Session s, const ProjectWarnings& warn) {
    const std::map<Id, TakeSound> own = ownSounds(s);
    const std::set<Id> fed = fedTracks(s);
    EditTxn migrated(s, 0);
    bool changed = false;
    for (const auto& e : s.routes) {
        const Route& r = *e.value;
        const Track* from = r.from.track ? s.tracks.find(*r.from.track) : nullptr;
        if (!from || r.midi || r.tap != Tap::PreFx) continue;
        const auto past = [](int channel) { return channel > 2; };
        const std::vector<int>& takes = r.channels.from;
        const bool more = std::any_of(takes.begin(), takes.end(), past);
        if (more && std::all_of(takes.begin(), takes.end(), past)) {
            migrated.modify<Route>(e.id, [](Route& route) { route.tap = Tap::PreFader; });
            changed = true;
            continue;
        }
        const auto drawn = drawnOpen(s, {e.id, "mute"});
        if (drawn ? !*drawn : r.mute) continue;
        const auto found = own.find(*r.from.track);
        const TakeSound items =
            found != own.end() && from->type == StripType::Channel ? found->second : TakeSound{};
        const std::string at = "/routes/" + e.id.str();
        const std::string what = e.id.str() + " takes " + from->name + " (" + r.from.track->str() +
                                 ") before its effects";
        const bool silent = items.how == Sounds::Yes && !fed.contains(*r.from.track);
        if (more && silent) {
            migrated.modify<Route>(e.id, [&](Route& route) {
                route.tap = Tap::PreFader;
                ChannelMap heard;
                for (std::size_t k = 0; k < std::min(takes.size(), r.channels.to.size()); ++k) {
                    if (!past(takes[k])) continue;
                    heard.from.push_back(takes[k]);
                    heard.to.push_back(r.channels.to[k]);
                }
                route.channels = std::move(heard);
            });
            changed = true;
            warn("project.pre_fx",
                 what +
                     ", and carried only its channels past the pair, from behind them: it goes "
                     "on with those, before the fader. Add a send of channels 1 and 2 to hear "
                     "its items",
                 at + "/channels");
            continue;
        }
        if (more && !from->chain.empty())
            warn("project.pre_fx",
                 what +
                     ", and took its channels past the pair from behind them: now it takes them "
                     "all before. Give those a send of their own, before the fader, for the "
                     "sound it had",
                 at + "/channels");
        if (items.how == Sounds::No) continue;
        if (!silent) {
            warn("project.pre_fx",
                 what + ", and did not carry its items" +
                     (items.how == Sounds::Unknown
                          ? ": now it does, if " + items.plugin + " plays their notes"
                          : std::string(": now it does")) +
                     ". Mute it for the sound it had",
                 at + "/tap");
            continue;
        }
        const std::string off = muteDrawn(s, migrated, e.id);
        changed = true;
        warn("project.pre_fx",
             what + ", and did not carry its items: it was silent, and is muted now. " +
                 (off.empty() ? "Unmute it" : "Turn on its drawn mute (" + off + ")") +
                 " to hear them",
             at + "/mute");
    }
    if (!changed) return s;
    return migrated.commit(EditTxn::Source::Migration);
}

// Up to 2.8, selecting a keyboard could replace the rack Out's route. Restores
// only the rack input, so loading such a file agrees with loading what a later
// build saved of it.
Session restoreRackInputs(Session s, const ProjectWarnings& warn) {
    struct Repair {
        Id track, midi, out;
    };
    std::map<Id, std::vector<Repair>> candidates;
    for (const auto& rk : s.racks) {
        const auto* home = s.tracks.find(rk.value->track);
        if (!home || home->type != StripType::Channel || home->record.midiInput ||
            !home->record.input)
            continue;
        const auto* midi = s.routes.find(*home->record.input);
        if (!midi || !midi->from.midiDevice || midi->to.track != rk.value->track) continue;
        std::vector<Id> outs;
        for (const auto& m : s.modules)
            if (m.value->rack == rk.id && m.value->type == kOutModule) outs.push_back(m.id);
        if (outs.size() != 1) {
            const auto unrouted = std::count_if(outs.begin(), outs.end(), [&](Id out) {
                return std::none_of(s.routes.begin(), s.routes.end(),
                                    [&](const auto& r) { return r.value->from.module == out; });
            });
            if (unrouted >= 2)
                warn("project.rack_input_unrepaired",
                     "track " + home->name + " (" + rk.value->track.str() + "): rack " +
                         rk.id.str() + " has multiple unrouted Outs; kept " +
                         inputText(s, *home->record.input) +
                         ". Choose the intended Out in the channel's input menu to reconnect "
                         "the rack.",
                     "/tracks/" + rk.value->track.str() + "/record");
            continue;
        }
        const bool routed = std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& r) {
            return r.value->from.module == outs.front();
        });
        if (!routed)
            candidates[rk.value->track].push_back(
                {rk.value->track, *home->record.input, outs.front()});
    }
    for (const auto& [track, repairs] : candidates) {
        if (repairs.size() != 1) continue;
        const auto& r = repairs.front();
        const auto dropped = inputText(s, r.midi);
        EditTxn tx(s, 0);
        Route out;
        out.from.module = r.out;
        out.to.track = track;
        const Id route = tx.create(out);
        tx.modify<Track>(track, [&](auto& t) {
            t.record.input = route;
            t.record.midiInput.reset();
        });
        removeInput(s, tx, r.midi);
        auto restored = tx.commit();
        if (restored) {
            s = std::move(*restored);
            warnInput(warn, s, track, "rack input " + r.out.str(), dropped);
        } else
            warn("project.rack_input_unrepaired",
                 "track " + track.str() + ": could not reconnect " + r.out.str() + "; kept " +
                     dropped + ". Choose another rack Out or remove the feedback path.",
                 "/tracks/" + track.str() + "/record");
    }
    return s;
}
}  // namespace

Status migrateDocument(json::Value& doc, int minor, std::vector<schema::Warning>* warnings) {
    const ProjectWarnings warn(warnings);
    if (minor < 9) migratePanLaw(doc, warn);
    if (minor < 10) {
        migrateNotesSends(doc);
        migrateChainMidi(doc);
    }
    if (minor < 4) migrateMasterOutputs(doc, warn);
    if (minor < 2) SUPPLE_TRY(migrateOpaqueGroups(doc, warn));
    if (minor >= 30 && minor < 34) dropRackAlign(doc, warn);
    return okStatus();
}

Result<Session> migrateSession(Session s, int minor, std::vector<schema::Warning>* warnings) {
    const ProjectWarnings warn(warnings);
    Result<Session> out = std::move(s);
    if (minor < 12) out = keepOneInput(std::move(*out), warn);
    if (out && minor < 19) out = placeClipEnvelopes(std::move(*out));
    if (out && minor < 9) out = restoreRackInputs(std::move(*out), warn);
    if (out && minor < 32) out = dropUnheardWarps(std::move(*out), warn);
    // A tape's markers go first: they are none that keepWarpStarts could hear.
    if (out && minor < 33) out = dropUnheardTapeWarps(std::move(*out), warn);
    if (out && minor < 32) out = keepWarpStarts(std::move(*out));
    if (out && minor < 33) out = keepWarpPeers(std::move(*out));
    if (out && minor < 33) out = dropUnheardGains(std::move(*out), warn);
    if (out && minor < 33) out = markDisplaced(std::move(*out));
    if (out && minor < 33) out = keepEarlySends(std::move(*out), warn);
    return out;
}
}  // namespace supple::model

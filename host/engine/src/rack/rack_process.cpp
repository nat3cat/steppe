// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_process.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

#include "midi/midi_message.h"
#include "midi/midi_order.h"
#include "midi/track_midi.h"
#include "playback/plan_events.h"
#include "playback/plan_process.h"
#include "supple/console/console9.h"

namespace supple::engine::detail {

double RackCurve::at(std::int64_t position) SUPPLE_RT {
    if (held) return std::numeric_limits<double>::quiet_NaN();
    return curve.at(rack->sampleAt(position));
}

namespace {
script::Transport scriptTransport(const RackNode& rack, const host::Transport& t) SUPPLE_RT {
    script::Transport out;
    out.playing = rack.playing;
    out.tempo = t.tempo;
    out.beats = t.beat;
    out.barStart = t.barStartBeat;
    out.timeSigNumerator = t.numerator;
    out.timeSigDenominator = t.denominator;
    return out;
}
}  // namespace

script::Transport RackClock::transport(std::int64_t position) SUPPLE_RT {
    const std::int64_t sample = rack->sampleAt(position);
    // Without playrate, the time of a timeline sample, computed alike whatever
    // the plan's start: an offline render from a seek and the real-time plan
    // then agree on every frame's song position to the bit.
    const host::Transport t =
        plan->rateEnabled
            ? transportAt(*plan, sample, nullptr, rack->live)
            : transportAtSeconds(
                  *plan, double(rack->origin + plan->fold(rack->live).song(sample)) / plan->rate);
    return scriptTransport(*rack, t);
}

// transport() as modules have always read it: from the plan's start plus the
// samples since, which can round apart in the last bit from the absolute
// time above at a nonzero start.
script::Transport RackClock::callTransport(std::int64_t position) SUPPLE_RT {
    return scriptTransport(*rack,
                           transportAt(*plan, rack->sampleAt(position), nullptr, rack->live));
}

void locateRack(Node& n, std::int64_t pos, RackLocate how) SUPPLE_RT {
    RackNode& r = *n.rack;
    const bool wraps = how == RackLocate::Wrap, seeks = how == RackLocate::Seek,
               ringsOn = how == RackLocate::RingOn;
    if (wraps || how == RackLocate::RateWrap) r.wrapped = r.resetOutputs = true;
    if (wraps) r.resetNotes = true;
    if (seeks) {
        ++r.midiEpoch;
        r.resetNotes = r.resetOutputs = r.resetModules = true;
    }
    if (seeks || ringsOn) r.cut = ringsOn;
    for (NotesFeed& feed : r.notes) {
        auto it =
            std::lower_bound(feed.events.begin(), feed.events.end(), pos,
                             [](const TimedEvent& e, std::int64_t x) { return e.sample < x; });
        feed.next = static_cast<std::size_t>(it - feed.events.begin());
        if (wraps || seeks || ringsOn) feed.midiStage.voices.clear();
        if (wraps) feed.chasing.due = true;
        if (seeks || ringsOn) feed.chasing.restart();
        if (seeks) feed.controls.forget();
    }
    for (auto& curve : r.curves) curve->curve.cursor = 0;
}

namespace {

// Another executor still runs the rack's modules, whose DSP and port bindings
// every plan shares: a new renderer plan can come before the callback adopts
// it. Until it lets go of all of them, this plan touches only its own output:
// silence, and Mod Outs that hold (ADR-0096).
void processUnowned(Plan& p, Node& n, std::uint32_t frames) SUPPLE_RT {
    RackNode& r = *n.rack;
    if (std::exchange(r.wrapped, false)) ++r.midiEpoch;
    for (auto& out : n.rackOuts) out.clear(frames);
    for (auto& output : r.notesOut) {
        output.before = {};
        output.count = 0;
    }
    for (auto ei : n.out)
        if (p.edges[ei].rackSend) p.edges[ei].encoded.clear(frames);
    for (std::size_t i = 0; i < r.modValues.size(); ++i)
        if (!r.modValues[i].empty()) std::fill_n(r.modValues[i].data(), frames, r.modHeld[i]);
}

// What locateRack asked for, now that the modules are this executor's.
void restartRack(Node& n) SUPPLE_RT {
    RackNode& r = *n.rack;
    if (r.resetModules) {
        // As the plug-ins' reset (ADR-0062): what follows is the offline
        // render's, whatever the modules played. The feedback cables' last
        // samples are the schedule's, not a module's.
        for (rack::Instance* in : r.instances) in->restart();
        for (AlignBinding& b : r.aligns) b.state.clear();
        if (r.schedule) r.schedule->restart();
        for (std::size_t k = 0; k < r.modOuts.size(); ++k)
            for (int i = 0; i < rack::host::kModOutInputs; ++i)
                r.modOuts[k]->await(
                    i, n.timelineShift + r.modOutInputLatencies[k][static_cast<std::size_t>(i)]);
        r.resetModules = false;
    }
    if (r.resetNotes)
        for (auto& feed : r.notes) feed.notes->endAll();
    if (r.resetOutputs)
        for (auto& output : r.notesOut) output.module->endAll();
    r.resetNotes = r.resetOutputs = false;
}

// The notes a rack someone is heard through has from the song: its source
// tracks' and those of the sends from strips that nobody plays.
void endSongNotes(const Plan& p, const Node& n) SUPPLE_RT {
    for (NotesFeed& feed : n.rack->notes) feed.notes->cutSource(0);
    for (const std::size_t ei : n.in)
        if (const Edge& e = p.edges[ei]; e.midi && !p.nodes[e.from].heard)
            n.rack->notes[static_cast<std::size_t>(e.midiNotes)].notes->cutSource(
                routeNamespace(e));
}

// Whether a note of someone's is held in the rack: from the device, or by a send
// from a strip they are heard through, whose block is over.
bool playerHolds(const Plan& p, const Node& n) SUPPLE_RT {
    for (const NotesFeed& feed : n.rack->notes)
        if (feed.notes->holds(1)) return true;
    for (const std::size_t ei : n.in) {
        const Edge& e = p.edges[ei];
        const Node& from = p.nodes[e.from];
        if (!e.midi || !from.heard) continue;
        // A rack that has just found a note of theirs kept its epoch.
        if (from.rack && from.rack->midiEpoch != e.midiEpoch) continue;
        for (std::size_t v = 0; v < e.midiVoices.size(); ++v)
            if (e.midiVoices[v].delivered &&
                (from.rack || v >= from.midiHeld.size() ||
                 (from.midiHeld[v].high && from.midiHeld[v].kind != MidiSlot::Kind::Timeline)))
                return true;
    }
    return false;
}

// A loop wrapped: what `locateRack` asked for, or only the song's part of it. On
// a playrate plan that part has ended already.
void wrapRack(const Plan& p, Node& n) SUPPLE_RT {
    RackNode& r = *n.rack;
    if (r.resetModules || !n.heard || !playerHolds(p, n)) {
        ++r.midiEpoch;
        return;
    }
    if (r.resetNotes) endSongNotes(p, n);
    r.resetNotes = r.resetOutputs = false;
}

// The modules outlive this plan: what it gives them is attached here, on the
// audio thread, every block (a previous plan may have run them).
void attachModules(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames,
                   const host::Transport& transport, const void* self) SUPPLE_RT {
    RackNode& r = *n.rack;
    r.clock.plan = &p;
    for (PluginBinding& b : r.plugins) {
        PluginModule* plugin = b.module;
        plugin->plan = &p;
        plugin->node = &n;
        plugin->binding = &b;
        plugin->transport = &transport;
        plugin->self = self;
        plugin->pos = pos;
        plugin->failed = false;
    }
    for (auto& output : r.notesOut) {
        output.before = output.module->held();
        output.module->hear(n.heard);
        output.module->bind(output.events, output.count);
    }
    for (std::size_t k = 0; k < r.outs.size(); ++k) {
        n.rackOuts[k].clear(frames);
        r.outs[k]->bind(n.rackOuts[k].l.data(), n.rackOuts[k].r.data());
    }
    // A bypassed Mod Out does not run: its routed inputs read 0.
    for (std::size_t k = 0; k < r.modOuts.size(); ++k) {
        rack::host::ModOut::Buffers buffers{};
        for (int i = 0; i < rack::host::kModOutInputs; ++i) {
            auto& v = r.modValues[k * rack::host::kModOutInputs + static_cast<std::size_t>(i)];
            if (v.empty()) continue;
            std::fill_n(v.data(), frames, 0.0);
            buffers[static_cast<std::size_t>(i)] = v.data();
        }
        r.modOuts[k]->bind(buffers);
    }
    for (AlignBinding& b : r.aligns) b.module->bind(&b.state);
}

// Sends into the In modules, each through its compensation delay.
void mixInputs(Plan& p, Node& n, SongClock song, std::uint32_t frames) SUPPLE_RT {
    RackNode& r = *n.rack;
    for (Stereo& in : n.rackIns) in.clear(frames);
    for (std::size_t k = 0; k < r.ins.size() && k < n.rackIns.size(); ++k)
        r.ins[k]->bind(n.rackIns[k].l.data(), n.rackIns[k].r.data());
    for (std::size_t ei : n.in) {
        Edge& e = p.edges[ei];
        if (e.rackIn < 0 || static_cast<std::size_t>(e.rackIn) >= n.rackIns.size()) continue;
        Stereo& in = n.rackIns[static_cast<std::size_t>(e.rackIn)];
        if (!e.auxOnly) addEdge(p, e, in, song, frames);
        for (Edge::AuxLink& link : e.auxLinks)
            addLink(p, e, link, link.to == 0 ? in.l.data() : in.r.data(), frames);
    }
    for (std::size_t k = 0; k < n.goneIn.size(); ++k) {
        n.goneIn[k][0].run(n.rackIns[k].l.data(), frames);
        n.goneIn[k][1].run(n.rackIns[k].r.data(), frames);
    }
}

// Appends a host event as a short message, where it is one and there is room.
void append(NotesFeed& feed, const host::Event& e, std::uint32_t frame) SUPPLE_RT {
    std::uint8_t bytes[3];
    if (feed.block.size() == feed.block.capacity() || !shortMidiOf(e, bytes)) return;
    rack::host::MidiEvent out;
    out.frame = frame;
    out.noteId = e.noteId;
    out.status = bytes[0];
    out.data1 = bytes[1];
    out.data2 = bytes[2];
    out.chased = chasedMark(e);
    feed.block.push_back(out);
}

// As NodeBlock::putControlsBack, for a Notes module.
void putControlsBack(NotesFeed& feed) SUPPLE_RT {
    feed.controls.putBack(
        [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2, bool) SUPPLE_RT {
            if (feed.block.size() < feed.block.capacity())
                feed.block.push_back({0, status, data1, data2, true, 1, -1, kBeforeStart});
        });
}

// What its source track held ends at the block's start, where a launch
// switched it (ADR-0097).
void releaseSource(NotesFeed& feed) SUPPLE_RT {
    if (!feed.releaseHeld) return;
    feed.notes->endSource(0);
    feed.releaseHeld = false;
}

// The module plays on through a new plan: of the notes that it holds, the song has these still.
void keepHeld(NotesFeed& feed, const StreamPast& past) SUPPLE_RT {
    feed.heldNotes.clear();
    feed.midiStage.voices.clear();  // what a loop's end ends on a playrate plan
    for (const StreamPast::Held& h : past.held) {
        if (h.event.kind != host::Event::Kind::NoteOn) continue;
        if (feed.heldNotes.size() < feed.heldNotes.capacity())
            feed.heldNotes.push_back(h.event.noteId);
        if (feed.midiStage.voices.size() == feed.midiStage.voices.capacity()) continue;
        HeldVoice voice;
        voice.sourceId = h.event.noteId;
        voice.channel = h.event.channel;
        voice.key = h.event.key;
        feed.midiStage.voices.push_back(voice);
    }
    feed.notes->endOthers(feed.heldNotes);
}

// What an edit has changed of the notes and the controllers that the source track holds.
void mendFeed(const Plan& p, const Node& n, NotesFeed& feed, std::int64_t pos) SUPPLE_RT {
    feed.past.mend(
        feed.chasing,
        [&](StreamPast& past) SUPPLE_RT {
            feedPast(p, n, feed, pos, past);
            keepHeld(feed, past);
        },
        [&](const host::Event& e) SUPPLE_RT {
            append(feed, e, e.time);
            feed.chasing.hear(e);
        });
}

// The timeline's MIDI for a Notes module, while playing. While a clip, a stop
// or a held clip holds the source track, the timeline's events pass unplayed
// and the clip's play instead.
void timelineMidi(Plan& p, Node& n, NotesFeed& feed, std::int64_t pos,
                  std::uint32_t frames) SUPPLE_RT {
    mendFeed(p, n, feed, pos);
    const bool arrangement = feed.launch.kind == LaunchState::Kind::Arrangement;
    if (!arrangement) {
        feedClipMidi(p, n, feed, pos, frames);
        for (const auto& e : feed.clipEvents) append(feed, e, e.time);
    }
    pos = p.clockAt(pos, n.timelineShift, n.live);
    const std::int64_t end = pos + static_cast<std::int64_t>(frames);
    const auto send = [&](const host::Event& e) SUPPLE_RT {
        append(feed, e, e.time);
        feed.chasing.hear(e);
    };
    if (arrangement && feed.chasing.due) streamOf(feed).start(feed.next, double(pos), 0, send);
    for (; feed.next < feed.events.size() && feed.events[feed.next].sample < end; ++feed.next) {
        if (!arrangement) continue;
        host::Event e = feed.events[feed.next].event;
        e.time = static_cast<std::uint32_t>(
            std::clamp<std::int64_t>(feed.events[feed.next].sample - pos, 0, frames - 1));
        send(e);
    }
}

// The same on a playrate plan. A launch's release comes first: the clip's
// notes at the switch follow it, and the stage holds none of the old.
void ratedTimelineMidi(Plan& p, Node& n, NotesFeed& feed, std::int64_t pos, std::uint32_t frames,
                       bool playing) SUPPLE_RT {
    if (feed.releaseHeld) feed.midiStage.voices.clear();
    releaseSource(feed);
    if (!playing) return;
    mendFeed(p, n, feed, pos);
    rackTimelineEvents(p, n, feed, pos, frames);
    for (const auto& e : feed.midiStage.blockEvents) append(feed, e, e.time);
}

// A device's MIDI: the feed's own, and its source track's while that monitors. The keys of that one
// have ids, so that they alone end where it isn't heard any more: with automatic monitoring as the
// song starts.
void deviceMidi(const Plan& p, NotesFeed& feed, std::uint32_t frames, bool playing) SUPPLE_RT {
    const bool hearSource =
        feed.sourceDevice && (!feed.sourceAuto || !playing || p.deviceRecording);
    feed.controls.hear(feed.device || hearSource);
    static constexpr int kOwnKeys[] = {-1};
    if (!hearSource) feed.notes->retainSource(1, kOwnKeys);
    if ((!feed.device && !hearSource) || p.deviceMidi.empty()) return;
    const std::size_t before = feed.block.size();
    for (const MidiInputEvent& ev : p.deviceMidi) {
        if (ev.frame < p.deviceMidiOffset) continue;
        if (ev.frame >= p.deviceMidiOffset + frames || feed.block.size() >= feed.block.capacity())
            break;
        std::uint8_t m[3];
        const bool direct = feed.device && routeMidi(ev, feed.ports, 0, 0, m);
        if (!direct &&
            !(hearSource && routeMidi(ev, feed.sourcePorts, feed.fromChannel, feed.toChannel, m)))
            continue;
        const bool ofKey = (m[0] & 0xf0) <= 0xa0;
        feed.block.push_back({ev.frame - p.deviceMidiOffset, m[0], m[1], m[2], true, 1,
                              direct || !ofKey ? -1 : (m[0] & 15) * 128 + m[1]});
    }
    if (feed.block.size() > before)
        stableTimeSortWithScratch(
            feed.block, &feed.sortScratch,
            [](const rack::host::MidiEvent& e) noexcept SUPPLE_RT { return e.frame; });
}

// By time, and at one frame a voice's release before its controllers and its
// next note.
void orderFeed(NotesFeed& feed) SUPPLE_RT {
    feed.order.sort(
        feed.block, feed.sortScratch, [](const auto& e) { return e.frame; },
        [](const auto& e) {
            return std::tuple{e.source, e.noteId, int(e.status & 15), int(e.data1)};
        },
        [](const auto& e) {
            if (e.chased) return chasedRank(e.chased);
            return (e.status & 0xf0) == 0x80 || ((e.status & 0xf0) == 0x90 && !e.data2)
                       ? kReleaseRank
                   : (e.status & 0xf0) == 0x90 ? kOnsetRank
                                               : kControllerRank;
        },
        [](const auto& e) {
            return (e.status & 0xf0) == 0x90 && e.data2 ? onsetKey(e.source, e.status & 15, e.data1)
                                                        : messageKey(e.source, e.status, e.data1);
        });
}

// MIDI for the Notes modules: the timeline's while playing, a device's always,
// and the sends into them. `cut`: the song has just stopped or jumped.
void feedNotes(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames, bool playing,
               bool cut) SUPPLE_RT {
    RackNode& r = *n.rack;
    for (NotesFeed& feed : r.notes) feed.block.clear();
    leaveSends(p, n, cut);
    for (NotesFeed& feed : r.notes) {
        feed.chasing.player = &feed.controls;
        if (cut) putControlsBack(feed);
        feed.ownControls.begin(feed.chasing, feed.block.size());
        if (p.rateEnabled) ratedTimelineMidi(p, n, feed, pos, frames, playing);
        releaseSource(feed);
        if (playing && !p.rateEnabled) timelineMidi(p, n, feed, pos, frames);
        if (!playing) feed.chasing.due = true;  // its notes have ended
        deviceMidi(p, feed, frames, playing);
        feed.notes->trackInput(feed.source ? feed.source->n : UINT64_MAX);
        feed.notes->retainRoutes(feed.routes);
        feed.notes->liveInput(feed.liveGeneration);
    }
    addRackMidi(p, n, pos, frames, playing);
    for (NotesFeed& feed : r.notes) {
        orderFeed(feed);
        feed.notes->bind(feed.block);
    }
}

// Runs the schedule. The rack's grid follows the timeline at its input while
// playing; while stopped it runs on from where it was, its clock and curves
// reading where the transport stands.
void runSchedule(const Plan& p, Node& n, std::int64_t pos, std::uint32_t frames,
                 bool playing) SUPPLE_RT {
    RackNode& r = *n.rack;
    r.passed = p.clockAt(pos, n.timelineShift, n.live) - pos;
    if (playing || !r.started) r.own = r.origin + pos + r.passed - n.timelineShift;
    if (!playing) r.stoppedAt = pos - n.timelineShift;
    r.started = true;
    r.playing = playing;
    r.schedule->process(r.own, static_cast<int>(frames), r.clock);
    r.own += frames;
    if (frames > 0)
        for (std::size_t i = 0; i < r.modValues.size(); ++i)
            if (!r.modValues[i].empty()) r.modHeld[i] = r.modValues[i][frames - 1];
    for (std::size_t k = 0; k < r.outSteps.size(); ++k) {
        r.outSteps[k][0].run(n.rackOuts[k].l.data(), frames);
        r.outSteps[k][1].run(n.rackOuts[k].r.data(), frames);
    }
}

// A rack send: an Out's signal at its route's level and mute, following its
// home channel's mute and solo, linear (never console encoded). The
// destination adds it after its decode.
void sendOut(const Plan& p, const Node& n, Edge& e, SongClock song,
             std::uint32_t frames) SUPPLE_RT {
    const Stereo& out = n.rackOuts[static_cast<std::size_t>(e.rackOut)];
    const bool volumeCurve = e.volumeCurve(), modulated = e.modVolume >= 0;
    LevelMark mark;
    mark.add(e.volumeDb).add(e.autoVolume.mark(volumeCurve)).add(n.modSet(e.modVolume));
    e.fader.follow(mark, p.smoothFrames);
    for (std::uint32_t i = 0; i < frames; ++i) {
        bool homeMute = e.stripMute.active() ? e.stripMute.at(song, i) >= .5 : e.homeMute;
        double unused = 0;
        e.vcas.evaluate(song, i, unused, homeMute);
        const bool muted = e.homeSilenced || homeMute ||
                           (e.autoMute.active() ? e.autoMute.at(song, i) >= .5 : e.muted);
        double g = e.staticGain;
        if (volumeCurve || modulated) {
            double db = volumeCurve ? e.autoVolume.at(song, i) : e.volumeDb;
            // Modulation after automation, kept in range.
            if (modulated && db > model::kSilenceDb)
                db = std::clamp(db + n.modOffset(e.modVolume, i), model::kSilenceDb, kMixMaxDb);
            g = db <= model::kSilenceDb ? 0.0 : console9::faderGain(db);
        }
        e.fader.set(g, PanMatrix{}, muted, volumeCurve || modulated, p.smoothFrames);
        const double level = e.fader.gain.next() * e.fader.gate.next();
        e.encoded.l[i] = static_cast<float>(double(out.l[i]) * level);
        e.encoded.r[i] = static_cast<float>(double(out.r[i]) * level);
    }
}

}  // namespace

bool processRack(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames,
                 const host::Transport& transport, const void* self) SUPPLE_RT {
    RackNode& r = *n.rack;
    // Read once the block is over: also of a plug-in that does not run in this one.
    for (Stage& stage : n.rackStages) stage.outEvents.clear();
    r.modStale = self && std::any_of(r.instances.begin(), r.instances.end(),
                                     [&](const auto* in) { return in->owner() != self; });
    if (r.modStale) {
        processUnowned(p, n, frames);
        return true;
    }
    if (std::exchange(r.wrapped, false)) wrapRack(p, n);
    const bool cut = std::exchange(r.cut, false) && !r.resetModules;
    restartRack(n);
    if (cut) {
        endSongNotes(p, n);
        r.schedule->rewind();
    }
    attachModules(p, n, pos, frames, transport, self);
    const SongClock song = p.songAt(pos, transport.playing, n.live);
    mixInputs(p, n, song, frames);
    feedNotes(p, n, pos, frames, transport.playing, cut);
    runSchedule(p, n, pos, frames, transport.playing);
    for (AlignBinding& b : r.aligns) b.module->unbind();
    for (const PluginBinding& b : r.plugins)
        if (b.module->failed) return false;
    for (std::size_t ei : n.out) {
        Edge& e = p.edges[ei];
        if (e.rackSend && static_cast<std::size_t>(e.rackOut) < n.rackOuts.size())
            sendOut(p, n, e, song, frames);
    }
    return true;
}

void claimRackModules(const std::vector<rack::Instance*>& next, const void* self) SUPPLE_RT {
    for (auto* in : next)
        if (!in->owner()) in->claimOwner(self);
}

void adoptRackModules(const std::vector<rack::Instance*>* previous,
                      const std::vector<rack::Instance*>* next, const void* self) SUPPLE_RT {
    if (previous)
        for (auto* in : *previous)
            if (in->owner() == self &&
                (!next || !std::binary_search(next->begin(), next->end(), in)))
                in->releaseOwner();
    if (next) claimRackModules(*next, self);
}

}  // namespace supple::engine::detail

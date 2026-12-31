// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A stage's block: its plug-in behind the bypass, wet level, oversampling and
// quarantine, its parameter automation, and its modulation (ADR-0096).
#include "playback/plan_stage_run.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>

#include "launcher/clip_launch.h"
#include "midi/track_midi.h"
#include "playback/plan_internal.h"
#include "playback/plan_process.h"
#include "playrate/rate_sources.h"
#include "realtime/sample_safety.h"

namespace supple::engine::detail {

bool stageQuarantined(const Stage& st) noexcept SUPPLE_RT {
    return st.instance && st.instance->processFault() != host::Instance::ProcessFault::None;
}

bool stageUnavailable(const Stage& st, const void* self) noexcept SUPPLE_RT {
    return !st.instance || (self && st.instance->owner() != self) || !st.instance->processing() ||
           stageQuarantined(st);
}

namespace {

// What a stage hears: its pair's invalid samples (a file's, the device's, a
// send's, an earlier stage's overflow) zeroed before its plug-in, resamplers
// or delay lines keep any. True if there were some.
bool scrubbed(Stereo& s, std::uint32_t n) noexcept SUPPLE_RT {
    return (scrubNonFinite(s.l.data(), n) | scrubNonFinite(s.r.data(), n)) != 0;
}

// One on the engine's error counter. Every plan the engine publishes carries
// it; only a plan built directly (offline, or a test's) may run without.
void countError(Plan& p, [[maybe_unused]] const void* self) noexcept SUPPLE_RT {
    assert(!self || p.generation == 0 || p.processErrors);
    if (p.processErrors) p.processErrors->fetch_add(1, std::memory_order_release);
}

// Count a continuous run of blocks whose invalid samples were zeroed (heard,
// or made by the stage's resamplers or wet/dry sums) once. The processor
// only receives finite samples, so it can keep its state and active notes.
void noteInput(Plan& p, Stage& st, const void* self, bool bad) noexcept SUPPLE_RT {
    if (bad && !st.badInput) countError(p, self);
    st.badInput = bad;
}

// The plug-in no longer holds any note it was sent: none is tracked, nor
// this block's, which it heard before it forgot. `processed` lets
// trackVoices recount the held keys from nothing.
void forgetVoices(Stage& st) SUPPLE_RT {
    st.voices.clear();
    st.blockEvents.clear();
    st.releases = 0;
    st.processed = true;
}

// A quarantined stage, once: what its output held ends at the block's start
// (stageMidiBus reads `lost`), its open gestures and holds end, and it holds
// no voice. Its buffers, resamplers and automation memory are left: the
// fault is sticky, so nothing reads them again, and its compensation delays
// keep time.
void clearStageFault(Stage& st) SUPPLE_RT {
    st.outEvents.clear();
    st.outEvents.lost = true;
    st.openGestures = 0;
    for (ParamLane& ln : st.lanes) ln.gesture = ln.latched = false;
    forgetVoices(st);
    st.faultCleared = true;
}

// The frame of the block at which the first value of a run comes to a stage's routes; `n`: none.
std::uint32_t modArrival(const Stage& st, const SongClock& song, std::uint32_t n) SUPPLE_RT {
    return !song.before && st.modArrives >= 0 && st.modArrives < n
               ? static_cast<std::uint32_t>(st.modArrives)
               : n;
}
void passModArrival(Stage& st, std::uint32_t n) SUPPLE_RT {
    if (st.modArrives >= 0) st.modArrives = st.modArrives < n ? -1 : st.modArrives - n;
}

}  // namespace

// Plugin parameter automation: an initial value (ParamLane::resend after a
// new plan, else the curve's), the absolute timeline kAutomationStep grid and each point, in time
// order (the lane's cursor only moves forward), merged into the block's sorted events.
void automateStage(Stage& st, SongClock song, std::uint32_t n, std::int64_t origin, const Plan* p,
                   const ClipLaneSource* clip, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    if ((st.lanes.empty() && st.returns.empty()) || stageQuarantined(st)) return;
    const std::int64_t pos = song.pos;
    const std::size_t before = st.blockEvents.size();
    for (const auto& [param, value] : st.returns) {
        if (st.blockEvents.size() == st.blockEvents.capacity()) break;
        host::Event event;
        event.kind = host::Event::Kind::Param;
        event.paramId = param;
        event.value = value;
        st.blockEvents.push_back(event);
    }
    st.returns.clear();
    // The value a lane sends at a frame of the block: its curve's, plus the
    // sum of the routes it carries, clamped to the parameter's range. While a
    // source rack's modules are owned elsewhere, the last sum holds (as
    // modulateStage's Mod Outs do).
    const auto modulated = [&](ParamLane& ln, double base, std::uint32_t frame) {
        // A rack's stage: the sum of the cables into the parameter (PluginModule::moveLanes).
        if (!p) return ln.modRange > 0 ? std::clamp(base + ln.modSum, ln.lo, ln.hi) : base;
        if (!ln.modCount) return base;
        double sum = 0.0;
        bool held = false;
        for (std::uint32_t k = 0; k < ln.modCount; ++k) {
            const ModEdge& me = p->modEdges[st.laneModRoutes[ln.modFirst + k]];
            held = held || p->nodes[me.from].rack->modStale;
            if (me.enabled) sum += me.values[song.modulated(frame)] * me.depth * ln.modRange;
        }
        if (held) {
            sum = ln.modSum;
        } else {
            ln.modSum = sum;
            if (ln.telemetry >= 0 && ln.modRange > 0)
                p->modOffsets[static_cast<std::size_t>(ln.telemetry)].store(
                    sum / ln.modRange, std::memory_order_relaxed);
        }
        return std::clamp(base + sum, ln.lo, ln.hi);
    };
    const auto valueAt = [&](ParamLane& ln, std::uint32_t frame) {
        return modulated(ln, ln.clapAt(song, frame), frame);
    };
    const auto send = [&](ParamLane& ln, double value, std::uint32_t frame) {
        if (value == ln.lastSent || st.blockEvents.size() >= st.blockEvents.capacity()) return;
        host::Event event;
        event.kind = host::Event::Kind::Param;
        event.time = frame;
        event.paramId = ln.clapId;
        event.value = value;
        st.blockEvents.push_back(event);
        ln.lastSent = value;
    };
    const auto phase = ((song.grid % kAutomationStep + origin % kAutomationStep) % kAutomationStep +
                        kAutomationStep) %
                       kAutomationStep;
    const auto firstGrid = static_cast<std::uint32_t>((kAutomationStep - phase) % kAutomationStep);
    const std::uint32_t modulates = modArrival(st, song, n);
    for (ParamLane& ln : st.lanes) {
        // Held by a write pass: the plug-in keeps the hand's value. Released, the
        // lane sends its value at once.
        const double resend = std::exchange(ln.resend, std::numeric_limits<double>::quiet_NaN());
        if (ln.holding()) {
            ln.lastSent = std::numeric_limits<double>::quiet_NaN();
            continue;
        }
        if (std::isnan(ln.lastSent) && !std::isnan(resend)) send(ln, resend, 0);
        if (ln.clipTime) {
            // Clip time: the clip position its input will be heard at, at
            // each point it crosses, on the absolute grid, and afresh at each
            // new pass or anchor; nothing while its input reads nothing.
            for (std::uint32_t i = 0; clip && i < n; ++i) {
                std::int64_t at = 0;
                if (!clipLanePosition(*clip, i, at)) continue;
                const std::size_t cursor = ln.curve.cursor;
                const double value = modulated(ln, ln.clapAt(at), i);
                const bool moved = at < ln.clipLast || ln.curve.cursor != cursor;
                ln.clipLast = at;
                if (std::isnan(ln.lastSent) || moved || (pos + i + origin) % kAutomationStep == 0)
                    send(ln, value, i);
            }
            continue;
        }
        if (!song.playing) {  // its curve stands: only what modulation adds to it moves
            if (std::isnan(ln.lastSent)) send(ln, valueAt(ln, 0), 0);
            for (std::uint32_t i = firstGrid; i < n; i += kAutomationStep)
                send(ln, valueAt(ln, i), i);
            continue;
        }
        if (ln.curve.timeline) {
            const auto pts = ln.curve.points();
            const auto& timeline = *ln.curve.timeline;
            const auto shift = ln.curve.deviceShift;
            const double projectOrigin = timeline.origin();
            double previous = timeline.absolutePosition(pos - 1 - shift) + double(shift);
            const auto place = [&](const Curve::Pt& pt) {
                return double(ln.curve.sampleOf(pt)) + projectOrigin;
            };
            const auto after = [&](double at) {
                return std::upper_bound(
                    pts.begin(), pts.end(), at,
                    [&](double sample, const Curve::Pt& pt) { return sample < place(pt); });
            };
            auto point = after(previous);
            for (std::uint32_t i = 0; i < n; ++i) {
                const double at = timeline.absolutePosition(pos + i - shift) + double(shift);
                const bool wrapped = at < previous;
                if (wrapped) point = pts.begin();
                const bool crossed = point != pts.end() && place(*point) <= at;
                if (wrapped) point = after(at);
                while (point != pts.end() && place(*point) <= at) ++point;
                if (std::isnan(ln.lastSent) || wrapped || crossed ||
                    (ln.modCount && i == modulates) || (pos + i + origin) % kAutomationStep == 0)
                    send(ln, valueAt(ln, i), i);
                previous = at;
            }
            continue;
        }
        const auto pts = ln.curve.points();
        const std::int64_t from = ln.curve.drawnAt(pos);  // the block, as the curve is drawn
        auto pi = static_cast<std::size_t>(
            std::lower_bound(pts.begin(), pts.end(), from,
                             [](const Curve::Pt& pt, std::int64_t x) { return pt.sample < x; }) -
            pts.begin());
        std::uint32_t grid = firstGrid;
        bool initial = std::isnan(ln.lastSent);
        std::uint32_t arrives = ln.modCount ? modulates : n;
        for (;;) {
            const std::uint32_t atPoint = pi < pts.size() && pts[pi].sample < from + n
                                              ? static_cast<std::uint32_t>(pts[pi].sample - from)
                                              : n;
            const std::uint32_t at = std::min({initial ? 0u : n, grid, atPoint, arrives});
            if (at >= n) break;
            send(ln, valueAt(ln, at), at);
            if (at == grid) grid += kAutomationStep;
            if (at == atPoint) ++pi;
            if (at == arrives) arrives = n;
            initial = false;
        }
    }
    if (st.blockEvents.size() > before) sortEventsByTime(st.blockEvents, sortScratch);
}

// Modulation, after the stage's automation: at each point of the absolute
// kAutomationStep grid, one PARAM_MOD per slot whose routes' sum differs
// from the memo, or for every slot while the memo is stale; and at a run's
// first frame (Stage::modRunStart: a restarting locate, a loop wrap, an
// offline render's first block), on the grid or not, where the memo is
// stale. An adoption or a handoff keeps to the grid. A slot with no route
// this plan is sent one 0 if the memo lists it, then leaves it. Only a
// stage that will process is sent anything; otherwise the memo goes stale,
// as it does when the instance or its modulationEpoch() moves. A slot fed
// by a rack whose modules the other executor still owns sends nothing this
// block (its Mod Outs hold).
void modulateStage(Plan& p, Stage& st, const SongClock& song, std::uint32_t n, std::int64_t origin,
                   const void* self, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    // A run's start is this block's whatever is sent: a stage with no route
    // yet, or not processing, leaves it, so a route an edit adds later (an
    // adoption) or a stage that processes later keeps to the grid. A chain
    // that does not run leaves it too (skipModulation).
    const bool runStart = st.modRunStart;
    st.modRunStart = false;
    const std::uint32_t arrives = modArrival(st, song, n);
    if (!song.before) passModArrival(st, n);
    if (st.mods.empty()) return;
    const host::Instance* in = st.instance;
    if (in != st.modHeard || (in && in->modulationEpoch() != st.modEpoch)) {
        st.modHeard = in;
        st.modEpoch = in ? in->modulationEpoch() : 0;
        for (ModParam& m : st.mods) m.stale = true;
    }
    if (stageUnavailable(st, self)) {
        for (ModParam& m : st.mods) m.stale = true;
        return;
    }
    const std::size_t sent = st.blockEvents.size();
    // A bridged block carries at most kBridgeBlockEvents: past that the
    // event waits here instead of being cut there.
    const std::size_t room =
        in->isolated()
            ? std::min<std::size_t>(st.blockEvents.capacity(), host::Instance::kBridgeBlockEvents)
            : st.blockEvents.capacity();
    const auto phase = ((song.grid % kAutomationStep + origin % kAutomationStep) % kAutomationStep +
                        kAutomationStep) %
                       kAutomationStep;
    const auto grid = static_cast<std::uint32_t>((kAutomationStep - phase) % kAutomationStep);
    // A run's first frame, then the grid: the plug-in does not keep what it
    // was sent before the locate up to the first grid point (n > 0).
    const auto after = [&](std::uint32_t g) SUPPLE_RT {
        const std::uint32_t next =
            g < grid ? grid : g + kAutomationStep - (g - grid) % kAutomationStep;
        return g < arrives ? std::min(next, arrives) : next;
    };
    const std::uint32_t first = runStart ? 0 : std::min(grid, arrives);
    for (std::uint32_t g = first; g < n; g = after(g))
        for (ModParam& m : st.mods) {
            if (!m.count && (!m.listed || (!m.stale && m.sent == 0.0))) {
                m.listed = false;  // nothing owed
                continue;
            }
            double sum = 0.0;
            bool held = false;
            for (std::uint32_t k = 0; k < m.count; ++k) {
                const ModEdge& me = p.modEdges[st.modRoutes[m.first + k]];
                held = held || p.nodes[me.from].rack->modStale;
                if (me.enabled) sum += me.values[song.modulated(g)] * me.depth * m.range;
            }
            // Telemetry: the sum at every grid point, sent or not (a carried
            // memo may not need to send it again).
            if (!held && m.telemetry >= 0 && m.range > 0)
                p.modOffsets[static_cast<std::size_t>(m.telemetry)].store(
                    sum / m.range, std::memory_order_relaxed);
            if (held || (!m.stale && m.listed && sum == m.sent)) continue;
            if (st.blockEvents.size() >= room) {  // tried again at the next grid point
                ++st.modDeferred;
                continue;
            }
            host::Event e;
            e.kind = host::Event::Kind::ParamMod;
            e.time = g;
            e.paramId = m.clapId;
            e.value = sum;
            st.blockEvents.push_back(e);
            m.sent = sum;
            m.stale = false;
            m.listed = m.count > 0;
        }
    if (st.blockEvents.size() > sent) sortEventsByTime(st.blockEvents, sortScratch);
}

// A chain that does not run this block (an input chain while its track is
// not armed with an input, a take's chain while its clip is not playing)
// consumes a run's start as modulateStage does, so when it first runs, in
// a plan an adoption brings (an arm while playing), it keeps to the grid.
// The run's first value is on its way for these `n` frames too: one that runs
// before it has come waits for it.
void skipModulation(std::vector<Stage>& chain, std::uint32_t n) SUPPLE_RT {
    for (Stage& st : chain) {
        st.modRunStart = false;
        passModArrival(st, n);
    }
}

namespace {

// The half-band resamplers of an oversampled stage (dsp::HalfbandOversampler: one
// sample in, `os` out, and back). They sum in double: a finite signal near
// float's limit can overshoot it, and such a sample, infinite as a float, is
// zeroed (narrowFinite). Each returns how many it zeroed.
std::uint32_t upsample(dsp::HalfbandOversampler& f, const float* x, float* y, std::uint32_t n,
                       std::uint32_t os) SUPPLE_RT {
    std::array<double, 8> tmp{};
    std::uint32_t bad = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        f.upsample(static_cast<double>(x[i]), std::span<double>(tmp.data(), os));
        for (std::uint32_t j = 0; j < os; ++j) y[i * os + j] = narrowFinite(tmp[j], bad);
    }
    return bad;
}

std::uint32_t downsample(dsp::HalfbandOversampler& f, const float* x, float* y, std::uint32_t n,
                         std::uint32_t os) SUPPLE_RT {
    std::array<double, 8> tmp{};
    std::uint32_t bad = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        for (std::uint32_t j = 0; j < os; ++j) tmp[j] = static_cast<double>(x[i * os + j]);
        y[i] = narrowFinite(f.downsample(std::span<const double>(tmp.data(), os)), bad);
    }
    return bad;
}

// Write holds: the plug-in's own gesture on a writing lane holds it from
// the next block, until the gesture ends or, latching, until the transport
// stops. A stop ends every hold of the pass.
void holdGestures(Stage& st, bool playing) SUPPLE_RT {
    for (ParamLane& ln : st.lanes) {
        if (!ln.writes) continue;
        if (!playing) {
            ln.gesture = ln.latched = false;
            continue;
        }
        for (std::size_t k = 0; k < st.outEvents.count; ++k) {
            const host::OutputEvent& e = st.outEvents.storage[k];
            if (e.paramId != ln.clapId) continue;
            if (e.kind == host::OutputEvent::Kind::GestureBegin) {
                ln.gesture = true;
            } else if (e.kind == host::OutputEvent::Kind::GestureEnd && ln.gesture) {
                ln.gesture = false;
                ln.latched = ln.latches;
            }
        }
    }
}

// This block's parameter values, sent by the stage's lanes: each lane that
// sends one notes the block (ParamLane::sentBlock, Stage::blocks).
void noteSentValues(Stage& st) SUPPLE_RT {
    ++st.blocks;
    for (const host::Event& e : st.blockEvents) {
        if (e.kind != host::Event::Kind::Param) continue;
        for (ParamLane& ln : st.lanes)
            if (ln.clapId == e.paramId) {
                ln.sentBlock = st.blocks;
                break;
            }
    }
}

// Drops the plug-in's echoes of what the host sent it: a global parameter
// value outside the plug-in's own gesture on that parameter, for a parameter
// its lane sent a value this block or the one before (by the lane, not by a
// store of values, so no count of lanes or points can overflow it, and a
// plug-in that rounds what it repeats is caught too). Gestures, other
// parameters and notes stay. An echo later than the next block, after the
// lane stopped sending, passes: the main thread then takes the route's offset
// off it (PluginEdits::modulationOn), so a lane holding still is not an edit
// either.
void dropEchoes(Stage& st) SUPPLE_RT {
    using Kind = host::OutputEvent::Kind;
    const auto open = [&](std::uint32_t id) {
        for (std::size_t g = 0; g < st.openGestures; ++g)
            if (st.openGesture[g] == id) return true;
        return false;
    };
    const auto sent = [&](std::uint32_t id) {
        for (const ParamLane& ln : st.lanes)
            if (ln.clapId == id) return ln.sentBlock != 0 && st.blocks - ln.sentBlock <= 1;
        return false;
    };
    std::size_t kept = 0;
    for (std::size_t k = 0; k < st.outEvents.count; ++k) {
        const host::OutputEvent e = st.outEvents.storage[k];
        if (e.kind == Kind::GestureBegin && !open(e.paramId)) {
            if (st.openGestures < Stage::kOpenGestures)
                st.openGesture[st.openGestures++] = e.paramId;
        } else if (e.kind == Kind::GestureEnd) {
            for (std::size_t g = 0; g < st.openGestures; ++g)
                if (st.openGesture[g] == e.paramId) {
                    st.openGesture[g] = st.openGesture[--st.openGestures];
                    break;
                }
        } else if (e.kind == Kind::ParamValue && e.noteId == -1 && e.port == -1 &&
                   e.channel == -1 && e.key == -1 && !open(e.paramId) && sent(e.paramId))
            continue;  // the host's own value, repeated
        st.outEvents.storage[kept++] = e;
    }
    st.outEvents.count = kept;
}

}  // namespace

// Parallel groups: before a stage runs, the group's first stage keeps its
// input and the later branches start from it; after it, each channel it writes
// is aligned to the group's latency and summed, the sum leaving the last one.
// The channels that no stage of the group writes stay as they are till then,
// and the last one delays them (layoutGroup).
void enterGroup(std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                std::uint32_t n) SUPPLE_RT {
    if (st.group < 0) return;
    Stage& first = chain[static_cast<std::size_t>(st.group)];
    for (std::size_t k = 0; k < first.groupChannels.size(); ++k) {
        float* x = audio.channel(first.groupChannels[k]);
        if (&first == &st) {
            std::copy_n(x, n, first.groupIn[k].begin());
            std::fill_n(first.groupOut[k].begin(), n, 0.0f);
        } else {
            std::copy_n(first.groupIn[k].begin(), n, x);
        }
    }
}

namespace {

void leaveGroup(std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                std::uint32_t n) SUPPLE_RT {
    if (st.group < 0) return;
    Stage& first = chain[static_cast<std::size_t>(st.group)];
    for (Stage::Branch& b : st.branch) {
        float* x = audio.channel(b.channel);
        b.align.process(x, n);
        float* sum = first.groupOut[b.at].data();
        for (std::uint32_t i = 0; i < n; ++i) sum[i] += x[i];
    }
    if (st.groupEnd)
        for (std::size_t k = 0; k < first.groupChannels.size(); ++k)
            std::copy_n(first.groupOut[k].begin(), n, audio.channel(first.groupChannels[k]));
}

}  // namespace

void clearStageDelays(Stage& st) SUPPLE_RT {
    st.dry.clear();
    for (Stage::Branch& b : st.branch) b.align.clear();
    for (auto* channels : {&st.osIn, &st.osKey, &st.osOut})
        for (OversampledChannel& c : *channels) {
            c.filter->reset();
            c.pad.clear();
        }
    for (MonoDelay& d : st.chanDelay) d.clear();
}

namespace {

// `from`'s channels at the oversampled rate (none where nothing is connected); false when a
// resampler made samples invalid (zeroed).
bool upsampleAll(const Stage& st, const float* const* from, std::vector<OversampledChannel>& to,
                 std::vector<const float*>& high, std::uint32_t n) SUPPLE_RT {
    bool valid = true;
    for (std::size_t c = 0; c < to.size(); ++c) {
        high[c] = from[c] ? to[c].high.data() : nullptr;
        if (from[c] && upsample(*to[c].filter, from[c], to[c].high.data(), n,
                                static_cast<std::uint32_t>(st.os)) != 0)
            valid = false;
    }
    return valid;
}

// What the plug-in put out at the oversampled rate, at the plan's, as upsampleAll. An auxiliary
// output that no pin takes is left.
bool downsampleOutputs(Stage& st, std::uint32_t n) SUPPLE_RT {
    const auto os = static_cast<std::uint32_t>(st.os);
    bool valid = true;
    for (std::size_t c = 0; c < st.osOut.size(); ++c) {
        if (c >= 2 && st.auxOutPin[c - 2] < 0) continue;
        float* to = c == 0 ? st.out.l.data() : c == 1 ? st.out.r.data() : st.auxOut[c - 2].data();
        OversampledChannel& from = st.osOut[c];
        from.pad.process(from.high.data(), n * os);
        if (n > 0) from.last = from.high[std::size_t{n} * os - 1];
        if (downsample(*from.filter, from.high.data(), to, n, os) != 0) valid = false;
    }
    return valid;
}

// The transport at the stage's input: where the song is in the sound that comes in there. (No
// block crosses the start of a loop pass there: Plan::passShifts.)
host::Transport stageTransport(const Plan& p, const Stage& st, const host::Transport& transport,
                               std::int64_t pos) SUPPLE_RT {
    host::Transport mappedTransport = transportAt(p, pos - st.inputLatency, nullptr, st.rateLive);
    mappedTransport.playing = transport.playing;
    mappedTransport.loopActive = transport.loopActive;
    mappedTransport.loopStartSeconds = transport.loopStartSeconds;
    mappedTransport.loopEndSeconds = transport.loopEndSeconds;
    mappedTransport.loopStartBeat = transport.loopStartBeat;
    mappedTransport.loopEndBeat = transport.loopEndBeat;
    if (p.rateEnabled) {
        const auto control =
            pos - static_cast<std::int64_t>(static_cast<std::uint64_t>(pos - p.rateOrigin) & 63) -
            st.inputLatency;
        const auto beat = p.timeMap->beatAt(p.rateSeconds(control, st.rateLive));
        mappedTransport.tempo =
            p.timeMap->bpmAt(beat) * p.timelines[st.rateLive ? 1 : 0]->rate(control);
    }
    return mappedTransport;
}

// The place in the song, in samples, of the sound that comes in at the stage in the block's first
// frame.
double placeAt(const Plan& p, const Stage& st, const SongClock& song) SUPPLE_RT {
    const std::int64_t pos = song.at(0), late = st.inputLatency;
    return p.rateEnabled ? p.timelines[st.rateLive ? 1 : 0]->absolutePosition(pos - late)
                         : static_cast<double>(p.fold(st.rateLive).song(pos - late));
}

// Frames [from, to) of the stage's block, all of it or a part, as a call of its own: the transport
// holds for a whole call. `in` and `out`: the pair's channels, where the block lists them.
host::Instance::ProcessResult processPart(Stage& st, host::ProcessBlock block,
                                          const float* (&in)[2], float* (&out)[2],
                                          std::uint32_t from, std::uint32_t to,
                                          const host::Transport& transport) SUPPLE_RT {
    // The channels move on in the lists, and back again.
    const auto move = [&](std::ptrdiff_t by) SUPPLE_RT {
        const auto all = [by](auto& channels) SUPPLE_RT {
            for (auto*& channel : channels)
                if (channel) channel += by;
        };
        if (st.os > 1) {
            all(st.osInPtr);
            all(st.osKeyPtr);
            all(st.osOutPtr);
        } else {
            all(in);
            all(out);
            all(st.inPtr);
            all(st.keyPtr);
            all(st.auxOutPtr);
        }
    };
    const auto eventAt = [&](std::uint32_t time) SUPPLE_RT {
        return std::ranges::find_if(st.blockEvents,
                                    [&](const host::Event& e) { return e.time >= time; });
    };
    const auto first = eventAt(from), end = to < block.frames ? eventAt(to) : st.blockEvents.end();
    block.frames = to - from;
    block.events = {first, end};
    block.transport = &transport;
    if (from == 0) return st.instance->processBlock(block, &st.outEvents);
    for (auto e = first; e != end; ++e) e->time -= from;
    move(from);
    block.steadyTime += from;
    const std::size_t said = st.outEvents.count;
    const auto result = st.instance->processBlock(block, &st.outEvents);
    for (std::size_t k = said; k < st.outEvents.count; ++k) st.outEvents.storage[k].time += from;
    move(-std::ptrdiff_t{from});
    for (auto e = first; e != end; ++e) e->time += from;
    return result;
}

// A plug-in goes to sleep at multiples of this in the song (or, while that stands, in the frames
// since), and once it has been idle for as long. So it does at the same frame in blocks of every
// size: the calls end there, and what it answered to the last was about frames in which nothing
// happened, however many of them that had.
constexpr std::uint32_t kRestGrid = 1024;

// The first of the plug-in's frames [from, to) at which it hears something: `to` if none.
std::uint32_t firstHeard(const host::ProcessBlock& b, std::uint32_t from,
                         std::uint32_t to) SUPPLE_RT {
    for (const host::Event& e : b.events)
        if (const std::uint32_t at = std::min(e.time, b.frames - 1); at >= from) {
            to = std::min(to, at);
            break;
        }
    const auto look = [&](const float* const* channels, std::uint32_t count) SUPPLE_RT {
        for (std::uint32_t c = 0; channels && c < count; ++c)
            for (std::uint32_t i = from; channels[c] && i < to; ++i)
                if (channels[c][i] != 0) to = i;
    };
    look(b.inputs, b.inputChannels);
    look(b.sidechain, b.sidechainChannels);
    return to;
}

// The frame behind the last of them at which it does: `from` if none.
std::uint32_t lastHeard(const host::ProcessBlock& b, std::uint32_t from,
                        std::uint32_t to) SUPPLE_RT {
    for (const host::Event& e : b.events)
        if (const std::uint32_t at = std::min(e.time, b.frames - 1); at >= from && at < to)
            from = at + 1;
    const auto look = [&](const float* const* channels, std::uint32_t count) SUPPLE_RT {
        for (std::uint32_t c = 0; channels && c < count; ++c)
            for (std::uint32_t i = to; channels[c] && i > from; --i)
                if (channels[c][i - 1] != 0) from = i;
    };
    look(b.inputs, b.inputChannels);
    look(b.sidechain, b.sidechainChannels);
    return from;
}

void playNothing(const host::ProcessBlock& b, std::uint32_t from, std::uint32_t to) SUPPLE_RT {
    const auto clear = [&](float* const* channels, std::uint32_t count) SUPPLE_RT {
        for (std::uint32_t c = 0; channels && c < count; ++c)
            if (channels[c]) std::fill(channels[c] + from, channels[c] + to, 0.0f);
    };
    clear(b.outputs, b.outputChannels);
    clear(b.auxOutputs, b.auxOutputChannels);
}

// The block of a plug-in that may rest (FxInstance::autoBypassOnSilence). Asleep it isn't called,
// and its silence takes the way that its sound would have taken. One that runs on by itself, an
// oscillator, stands still meanwhile, so when it sleeps is heard: that is to be the same in every
// executor and in blocks of every size. It goes to sleep on kRestGrid and wakes at the very frame
// at which something comes.
host::Instance::ProcessResult processOrRest(const Plan& p, Stage& st, const host::ProcessBlock& b,
                                            const float* (&in)[2], float* (&out)[2],
                                            std::uint32_t n, const host::Transport& transport,
                                            const SongClock& song, bool requested) SUPPLE_RT {
    using Result = host::Instance::ProcessResult;
    const auto os = static_cast<std::uint32_t>(st.os);
    const std::int64_t phase = song.grid + time::samplesAt(p.startSeconds, p.rate);
    const auto next = [&](std::uint32_t at) SUPPLE_RT {  // the grid's next frame, past `at`
        const std::int64_t past = (phase + at) % kRestGrid;
        return at + static_cast<std::uint32_t>(past < 0 ? -past : kRestGrid - past);
    };
    const auto onGrid = [&](std::uint32_t at) SUPPLE_RT { return next(at) == at + kRestGrid; };
    const auto transportIn = [&](std::uint32_t at) SUPPLE_RT {
        return at == 0 ? *b.transport : stageTransport(p, st, transport, song.after(at).at(0));
    };
    const auto told = [](const host::Transport& t) SUPPLE_RT {
        return Stage::ToldSong{t.playing, t.tempo, t.numerator, t.denominator};
    };
    const auto place = [&](std::uint32_t at) SUPPLE_RT { return placeAt(p, st, song.after(at)); };
    // Whether nothing comes in these frames of the block, as far as they are in it.
    const auto still = [&](std::int64_t from, std::int64_t to) SUPPLE_RT {
        const auto first = static_cast<std::uint32_t>(std::max<std::int64_t>(from, 0)) * os;
        const auto end = static_cast<std::uint32_t>(std::min<std::int64_t>(to, n)) * os;
        return firstHeard(b, first, end) == end;
    };
    Result result = Result::Ok;
    bool played = false;
    for (std::uint32_t at = 0, to = 0; at < n; at = to) {
        const host::Transport here = transportIn(at);
        const bool jumps =
            here.playing != st.toldSong.playing || !(std::fabs(place(at) - st.songNext) < .5);
        bool stirred = jumps;
        if (jumps || onGrid(at)) {  // another tempo is looked for there, wherever the blocks begin
            const Stage::ToldSong now = told(here);
            stirred |= now != st.toldSong;
            st.toldSong = now;
        }
        to = std::min(n, next(at));
        std::uint32_t from = at;
        if (st.sleeping) {
            requested = st.instance->takeProcessRequest() || requested;
            if (!stirred && !requested && !st.instance->needsAudioFlush())
                from = firstHeard(b, at * os, to * os) / os;
            playNothing(b, at * os, from * os);
            st.slept += from - at;
        }
        if (from < to) {
            // While it hears something it can't go to sleep, and gets the block in one.
            while (to < n && !still(std::int64_t{to} - kRestGrid, to) &&
                   !still(to, std::int64_t{to} + kRestGrid) && told(transportIn(to)) == st.toldSong)
                to = std::min(n, next(to));
            // A call ends where what it hears does, for it may count those in which it hears
            // nothing.
            if (stirred || requested) to = from + 1;
            if (const auto heard = lastHeard(b, from * os, to * os); heard > from * os)
                to = (heard + os - 1) / os;
            if (!played) noteSentValues(st);
            played = true;
            host::ProcessBlock part = b;
            part.askRest = true;
            part.stirred = stirred || requested;
            part.leftOut = st.sleeping ? st.slept * os : 0;
            const Result called = processPart(st, part, in, out, from * os, to * os,
                                              from == at ? here : transportIn(from));
            if (called != Result::Ok) result = called;
            if (called != Result::Ok && called != Result::Late) return result;
            st.sleeping = onGrid(to) && called == Result::Ok &&
                          st.instance->restsFor() >= std::uint64_t{kRestGrid} * os;
            st.slept = 0;
            requested = false;
        }
        st.songNext = place(at);
        if (song.playing)
            st.songNext += p.songFrames(song.pos + at - st.inputLatency, to - at, st.rateLive);
    }
    return result;
}

// This block's wet level and bypass, from where they were (StageLevels). An instrument has no wet
// level: it adds what it plays to what came in. False where nobody hears the plug-in, nor is to.
bool moveLevels(const Plan& p, Stage& st, SongClock song, std::uint32_t n) SUPPLE_RT {
    StageLevels& v = st.levels;
    // (A curve of one point is a level that was set: a hand that moves it moves the point.)
    const bool wetCurve = v.wet.active() && !v.holdWet && !st.instrument;
    const bool wetDrawn = wetCurve && v.wet.points().size() > 1;
    // (One that is about to restart fades out as a bypassed one does.)
    const bool leaves = st.instance->leaving();
    const bool gateDrawn = v.bypass.active() && !v.holdBypass && !leaves;
    const double wet = st.instrument ? 1.0
                       : wetCurve    ? std::clamp(v.wet.at(song, 0) / 100.0, 0.0, 1.0)
                                     : st.wet;
    const double gate = st.bypass || leaves ? 0.0 : 1.0;
    const double frames = std::max(1.0, double(p.smoothFrames)), step = 1.0 / frames;
    const auto wetAt = [&](std::uint32_t i) SUPPLE_RT {
        return wetDrawn ? std::clamp(v.wet.at(song, i) / 100.0, 0.0, 1.0) : wet;
    };
    const auto gateAt = [&](std::uint32_t i) SUPPLE_RT {
        return gateDrawn ? (v.bypass.at(song, i) >= 0.5 ? 0.0 : 1.0) : gate;
    };
    if (v.level < 0.0) {  // new here
        v.level = wetAt(0);
        v.left = 0;
    }
    if (v.gate < 0.0) v.gate = gateAt(0);
    if (wetDrawn) {
        v.left = 0;
    } else if (v.left ? wet != v.to : wet != v.level) {
        v.from = v.level;
        v.to = wet;
        v.left = std::max(1u, p.smoothFrames);
    }
    v.moving = wetDrawn || gateDrawn || v.left > 0 || v.gate != gate;
    if (!v.moving) return v.gate > 0.0;
    bool heard = v.gate > 0.0;
    for (std::uint32_t i = 0; i < n; ++i) {
        if (wetDrawn) {
            v.level += std::clamp(wetAt(i) - v.level, -step, step);
        } else if (v.left > 0) {
            v.level = v.left == 1 ? v.to : v.from + (v.to - v.from) * (1.0 - v.left / frames);
            --v.left;
        }
        const double to = gateAt(i);
        heard = heard || to > 0.0;
        if (v.behind <= i || v.gate > 0.0) v.gate += std::clamp(to - v.gate, -step, step);
        v.levels[i] = static_cast<float>(v.level);
        v.gates[i] = static_cast<float>(v.gate);
    }
    v.behind -= std::min<std::int64_t>(v.behind, n);
    return heard;
}

// The plug-in's output over the stage's dry signal, by the levels of moveLevels. A pinned stage's
// bypass is its output pins' (fadeOutputs): what they had may be another signal than its input.
void mixWetDry(const Stage& st, Stereo& sum, std::uint32_t n) SUPPLE_RT {
    const StageLevels& v = st.levels;
    const auto wetAt = [&](std::uint32_t i)
                           SUPPLE_RT { return st.pinned ? v.levelAt(i) : v.wetAt(i); };
    if (!v.moving && !st.instrument && wetAt(0) == 1.0f) {
        sum.copyFrom(st.out, n);
        return;
    }
    for (std::uint32_t i = 0; i < n; ++i) {
        const float wet = wetAt(i), dryGain = st.instrument ? 1.0f : 1.0f - wet;
        sum.l[i] = st.out.l[i] * wet + sum.l[i] * dryGain;
        sum.r[i] = st.out.r[i] * wet + sum.r[i] * dryGain;
    }
}

}  // namespace

StageRun runStage(Plan& p, Stage& st, Stereo& sum, std::uint32_t n,
                  const host::Transport& transport, SongClock song, const void* self,
                  bool badInput) SUPPLE_RT {
    st.outEvents.clear();
    st.auxWritten = false;
    holdGestures(st, transport.playing);  // a stop ends holds even where the plug-in idles
    // What it hears is valid, however it runs, before its plug-in, resamplers
    // or delay lines keep any: so whatever it plays invalid is its own. What
    // its resamplers or wet/dry sums make invalid of valid samples is zeroed
    // too, and is no more its fault: one incident with its input's, noted
    // however the run ends.
    struct Incident {
        Plan& p;
        Stage& st;
        const void* self;
        bool bad;
        ~Incident() SUPPLE_RT { noteInput(p, st, self, bad); }
    } incident{p, st, self, scrubbed(sum, n) || badInput};
    if (st.keyed && scrubbed(st.key, n)) incident.bad = true;
    for (auto& channel : st.keyMore)
        if (scrubNonFinite(channel.data(), n) != 0) incident.bad = true;
    // A stage whose plugin is not processing (start_processing failed) or
    // quarantined passes audio through, delay-compensated, like a bypass.
    if (stageUnavailable(st, self)) {
        if (stageQuarantined(st) && !st.faultCleared) clearStageFault(st);
        st.dry.process(sum.l.data(), sum.r.data(), n);  // compensated bypass
        if (st.levels.gate == 0.0)
            st.levels.behind = st.latency;  // it had faded out, and fades in again
        else
            st.levels.restart();
        return StageRun::Dry;
    }
    if (const auto returns = st.instance->returns();
        std::exchange(st.levels.returns, returns) != returns && st.levels.gate == 0.0)
        st.levels.behind = latencyNow(st);
    const bool off = !moveLevels(p, st, song, n) && st.levels.staysBypassed();
    const bool requested = st.instance->takeProcessRequest();
    if (off && st.blockEvents.empty() && !requested &&
        !st.instance->needsAudioFlush()) {  // bypassed and faded out
        st.levels.behind = st.latency;
        st.dry.process(sum.l.data(), sum.r.data(), n);
        return StageRun::Ran;
    }
    st.activation = st.instance->activations();
    const auto os = static_cast<std::uint32_t>(st.os);
    const float* in[2] = {sum.l.data(), sum.r.data()};
    float* out[2] = {st.out.l.data(), st.out.r.data()};
    prepareNoteIds(st);
    host::ProcessBlock b;
    b.inputs = st.hears ? in : nullptr;
    b.inputChannels = st.hears ? 2 : 0;
    if (st.hears && !st.inPtr.empty()) {  // what is pinned past the pair is there already
        std::copy_n(in, 2, st.inPtr.begin());
        b.inputs = st.inPtr.data();
        b.inputChannels = static_cast<std::uint32_t>(st.inPtr.size());
    }
    b.outputs = st.dryThrough ? nullptr : out;
    b.outputChannels = st.dryThrough ? 0 : 2;
    if (st.keyed) {
        b.sidechain = st.keyPtr.data();
        b.sidechainChannels = st.keyChannels;
    }
    if (!st.auxOutPtr.empty()) {
        b.auxOutputs = st.auxOutPtr.data();
        b.auxOutputChannels = static_cast<std::uint32_t>(st.auxOutPtr.size());
    }
    if (os > 1) {  // the same channels, at the high rate
        if (!upsampleAll(st, b.inputs, st.osIn, st.osInPtr, n)) incident.bad = true;
        if (!upsampleAll(st, b.sidechain, st.osKey, st.osKeyPtr, n)) incident.bad = true;
        if (b.inputs) b.inputs = st.osInPtr.data();
        if (b.sidechain) b.sidechain = st.osKeyPtr.data();
        b.outputs = st.osOutPtr.data();
        if (b.auxOutputs) b.auxOutputs = st.osOutPtr.data() + 2;
        for (host::Event& e : st.blockEvents) e.time *= os;
    }
    b.frames = n * os;
    b.events = st.blockEvents;
    const host::Transport mappedTransport = stageTransport(p, st, transport, song.at(0));
    b.transport = &mappedTransport;
    b.steadyTime = song.pos * os;
    using Result = host::Instance::ProcessResult;
    Result result = Result::Ok;
    if (st.autoBypassOnSilence) {
        result = processOrRest(p, st, b, in, out, n, transport, song, requested);
    } else {
        st.sleeping = false;
        noteSentValues(st);
        result = st.instance->processBlock(b, &st.outEvents);
    }
    if (os > 1)
        for (host::Event& e : st.blockEvents) e.time /= os;
    // Its output not taken: its compensated input (no instrument sound, no
    // aux outputs), from which its gate leads back once a block's output is
    // taken again.
    const auto passDry = [&] {
        st.dry.process(sum.l.data(), sum.r.data(), n);
        st.levels.gate = 0.0;
        return StageRun::Dry;
    };
    // Not called (inactive, or a block it cannot take): nothing delivered,
    // and no fault of the plug-in's. Offline, the render's error.
    if (result == Result::Skipped) return self ? passDry() : StageRun::Failed;
    // What it played, checked as it played it, before the resamplers keep any
    // of it. What they make of a valid output too loud for their sums is not
    // the plug-in's: zeroed, and counted as its stage's incident. A late
    // block's output is silence: the resamplers take it like any, so its
    // silence, not a stale tail, leads the ramp back.
    const bool ok = result == Result::Ok;
    const bool valid =
        result == Result::Late || (ok && allFinite(b.outputs, b.outputChannels, b.frames) &&
                                   allFinite(b.auxOutputs, b.auxOutputChannels, b.frames));
    if (valid && os > 1 && !downsampleOutputs(st, n)) incident.bad = true;
    if (!valid) {
        // Its own failure (what it heard was valid): offline, the render's
        // error; live, quarantined and counted once, its stage passing its
        // compensated input from now on.
        if (!self) return StageRun::Failed;
        using Fault = host::Instance::ProcessFault;
        if (st.instance->quarantine(ok ? Fault::NonFinite : Fault::Error)) countError(p, self);
        clearStageFault(st);
        st.dry.process(sum.l.data(), sum.r.data(), n);
        return StageRun::Dry;
    }
    if (os > 1)
        for (std::size_t k = 0; k < st.outEvents.count; ++k) st.outEvents.storage[k].time /= os;
    dropEchoes(st);
    holdGestures(st, transport.playing);
    st.processed = true;  // a late block's events reach the plug-in with its next
    if (result == Result::Late) return passDry();  // its output never came
    st.auxWritten = true;
    // Its dry signal, delayed by its latency in place (the plug-in is done
    // with its input): an instrument adds its output to what came in; an
    // effect mixes wet and dry, all wet its output alone (valid as it is).
    // Two loud signals can sum past float's range: those samples are zeroed.
    st.dry.process(sum.l.data(), sum.r.data(), n);
    if (st.dryThrough) {  // its audio is what came in, compensated: there is nothing to fade
        if (!st.levels.bypass.active()) st.levels.gate = st.bypass ? 0.0 : 1.0;
        return StageRun::Ran;
    }
    mixWetDry(st, sum, n);
    if (scrubbed(sum, n)) incident.bad = true;
    return StageRun::Ran;
}

namespace {

// Mixes what a stage plays into a channel over what the channel has, by a level for each frame.
template <class Level>
void mixInto(Plan& p, Stage& st, float* to, const float* from, std::uint32_t n, const void* self,
             Level&& level) SUPPLE_RT {
    for (std::uint32_t i = 0; i < n; ++i) {
        const float wet = level(i);
        to[i] = from[i] * wet + to[i] * (1.0f - wet);
    }
    // Two loud signals can sum past float's range, as in runStage.
    if (scrubNonFinite(to, n) != 0) noteInput(p, st, self, true);
}

// A plug-in's auxiliary outputs replace the channels they are pinned to, unless it is bypassed or
// did not run, with a fade between the two. An effect's main output past the pair mixes with them,
// at the pair's wet level: they hold what they had, delayed by its latency.
void writeAuxOutputs(Plan& p, const ChainAudio& audio, Stage& st, std::uint32_t n,
                     const void* self) SUPPLE_RT {
    if (!st.auxWritten) return;
    const StageLevels& v = st.levels;
    for (std::size_t k = 0; k < st.auxOutPin.size(); ++k) {
        if (st.auxOutPin[k] < 0) continue;
        const float* from = st.auxOut[k].data();
        float* const to = audio.channel(st.auxOutPin[k]);
        const bool own = k >= st.wetOuts;
        const auto level = [&](std::uint32_t i)
                               SUPPLE_RT { return own ? v.gateAt(i) : v.wetAt(i); };
        if (!v.moving && level(0) == 1.0f)
            std::copy_n(from, n, to);
        else
            mixInto(p, st, to, from, n, self, level);
    }
}

// The pair a stage mixed, in `pinBuf`, over what its output pins' channels had, by its gate. All
// channels have been delayed by its latency, and none has been written yet.
void fadeOutputs(Plan& p, const ChainAudio& audio, Stage& st, std::uint32_t n,
                 const void* self) SUPPLE_RT {
    const StageLevels& v = st.levels;
    if (!v.moving && v.gate == 1.0) return;
    for (int side = 0; side < 2; ++side) {
        if (st.outPin[side] < 0) continue;
        float* x = side ? st.pinBuf.r.data() : st.pinBuf.l.data();
        const float* had = audio.channel(st.outPin[side]);
        for (std::uint32_t i = 0; i < n; ++i) {
            const float gate = v.gateAt(i);
            x[i] = x[i] * gate + had[i] * (1.0f - gate);
        }
        if (scrubNonFinite(x, n) != 0) noteInput(p, st, self, true);
    }
}

// A pinned stage, or one of a chain with more channels than the pair: the plug-in reads its input
// pins and writes its output pins (its dry signal is its input's); the channels it does not write
// are delayed by its latency. One that is bypassed and has faded out, or idle, passes every channel
// through, delayed.
bool runPinned(Plan& p, const ChainAudio& audio, Stage& st, std::uint32_t n,
               const host::Transport& transport, SongClock song, const void* self) SUPPLE_RT {
    st.outEvents.clear();
    st.auxWritten = false;
    const int channels = audio.channels();
    // The channels it delays or reads are valid before its delay lines keep
    // any (unpinned, runStage sees to the main pair), counted as its input.
    bool bad = false;
    for (int c = st.pinned ? 0 : 2; c < channels; ++c)
        if (scrubNonFinite(audio.channel(c), n) != 0) bad = true;
    const auto delayChannels = [&](int from) {
        for (int c = from; c < channels; ++c)
            st.chanDelay[static_cast<std::size_t>(c)].process(audio.channel(c), n);
    };
    if (!st.pinned) {  // the main pair as usual; the others keep time
        delayChannels(2);
        const StageRun run = runStage(p, st, audio.pair, n, transport, song, self, bad);
        if (run == StageRun::Failed) return false;
        writeAuxOutputs(p, audio, st, n, self);
        return true;
    }
    std::copy_n(audio.channel(st.inPin[0]), n, st.pinBuf.l.begin());
    std::copy_n(audio.channel(st.inPin[1]), n, st.pinBuf.r.begin());
    for (std::size_t k = 0; k < st.inMore.size(); ++k)
        st.inPtr[2 + k] = st.inMore[k] >= 0 ? audio.channel(st.inMore[k]) : nullptr;
    const StageRun run = runStage(p, st, st.pinBuf, n, transport, song, self, bad);
    if (run == StageRun::Failed) return false;
    // Every channel's delay line keeps time (the output pins' too), so a
    // block whose output is not taken passes each channel through, delayed,
    // once.
    delayChannels(0);
    if (run == StageRun::Ran && !st.dryThrough) {
        fadeOutputs(p, audio, st, n, self);
        std::copy_n(st.pinBuf.l.begin(), n, audio.channel(st.outPin[0]));
        if (st.outPin[1] >= 0) std::copy_n(st.pinBuf.r.begin(), n, audio.channel(st.outPin[1]));
        writeAuxOutputs(p, audio, st, n, self);
    }
    return true;
}

}  // namespace

bool runChainStage(Plan& p, std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                   std::uint32_t n, const host::Transport& transport, SongClock song,
                   const void* self) SUPPLE_RT {
    const bool ran = st.chanDelay.empty()
                         ? runStage(p, st, audio.pair, n, transport, song, self) != StageRun::Failed
                         : runPinned(p, audio, st, n, transport, song, self);
    if (ran) leaveGroup(chain, st, audio, n);
    return ran;
}

ReportsOfPart::ReportsOfPart(Stage& st, std::uint32_t offset) SUPPLE_RT : out_(st.outEvents),
                                                                          before_(st.outEvents),
                                                                          offset_(offset) {
    out_.storage = before_.storage.subspan(before_.count);
}

ReportsOfPart::~ReportsOfPart() SUPPLE_RT {
    std::size_t kept = before_.count;
    for (host::OutputEvent e : out_.storage.first(out_.count)) {
        if (e.kind == host::OutputEvent::Kind::NoteEnd || e.midiOutput()) continue;
        e.time += offset_;
        before_.storage[kept++] = e;
    }
    out_.storage = before_.storage;
    out_.count = kept;
    out_.dropped += before_.dropped;
    out_.unsupported += before_.unsupported;
    out_.lost = out_.lost || before_.lost;
}

void smoothSteps(std::vector<ChainStep>& steps, const ChainAudio& audio,
                 std::uint32_t n) SUPPLE_RT {
    for (std::size_t c = 0; c < steps.size(); ++c)
        steps[c].run(audio.channel(static_cast<int>(c)), n);
}

void smoothBefore(const std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                  std::uint32_t n) SUPPLE_RT {
    if (st.group < 0 || &chain[static_cast<std::size_t>(st.group)] == &st)
        smoothSteps(st.steps, audio, n);
}

void clearKey(Stage& st, std::uint32_t n) SUPPLE_RT {
    st.key.clear(n);
    for (auto& channel : st.keyMore) std::fill_n(channel.begin(), n, 0.0f);
}

void addKeyPins(Stage& st, const ChainAudio& audio, std::uint32_t n) SUPPLE_RT {
    const auto add = [&](int pin, int to) {
        const float* from = audio.channel(pin);
        float* key = st.keyChannel(to);
        for (std::uint32_t i = 0; i < n; ++i) key[i] += from[i];
    };
    if (!st.keyPins.empty()) {
        add(st.keyPins.front(), 0);
        add(st.keyPins[st.keyPins.size() > 1 ? 1 : 0], 1);
    }
    for (std::size_t k = 2; k < st.keyPins.size(); ++k)
        if (st.keyPins[k] >= 0) add(st.keyPins[k], static_cast<int>(k));
    finishKey(st, n);
}

void finishKey(Stage& st, std::uint32_t n) SUPPLE_RT {
    if (st.keyChannels == 1)
        for (std::uint32_t i = 0; i < n; ++i) st.key.l[i] = 0.5f * (st.key.l[i] + st.key.r[i]);
}

bool runModuleStage(Plan& p, Stage& st, const ChainAudio& audio, std::uint32_t offset,
                    std::uint32_t n, const host::Transport& transport, SongClock block,
                    const void* self, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    const SongClock song = block.after(offset);
    // A compensated bypass delivers no events. Keep automation unsent, like
    // PluginModule's gate/modulation history, until the plug-in is available.
    if (!stageUnavailable(st, self)) {
        automateStage(st, song, n, time::samplesAt(p.startSeconds, p.rate), nullptr, nullptr,
                      sortScratch);
        // Notes from the patch, then automation at each frame.
        sortEventsByTime(st.blockEvents, sortScratch);
    }
    st.sourceIds.clear();
    st.releases = 0;
    st.processed = false;
    const ReportsOfPart reports(st, offset);
    return st.chanDelay.empty()
               ? runStage(p, st, audio.pair, n, transport, song, self) != StageRun::Failed
               : runPinned(p, audio, st, n, transport, song, self);
}

}  // namespace supple::engine::detail

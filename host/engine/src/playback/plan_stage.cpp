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

}  // namespace

// Plugin parameter automation: an initial value, the absolute timeline
// kAutomationStep grid and each point, in time order (the lane's
// cursor only moves forward), merged into the block's sorted events.
void automateStage(Stage& st, std::int64_t pos, std::uint32_t n, std::int64_t origin, const Plan* p,
                   const ClipLaneSource* clip, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    if (st.lanes.empty() || stageQuarantined(st)) return;
    const std::size_t before = st.blockEvents.size();
    // The value a lane sends at `sample`, frame `frame` of the block: its
    // curve's, plus the sum of the routes it carries, clamped to the
    // parameter's range. While a source rack's modules are owned elsewhere,
    // the last sum holds (as modulateStage's Mod Outs do).
    const auto valueAt = [&](ParamLane& ln, std::int64_t sample, std::uint32_t frame) {
        const double base = ln.clapAt(sample);
        // A rack's stage: the sum of the cables into the parameter (PluginModule::moveLanes).
        if (!p) return ln.modRange > 0 ? std::clamp(base + ln.modSum, ln.lo, ln.hi) : base;
        if (!ln.modCount) return base;
        double sum = 0.0;
        bool held = false;
        for (std::uint32_t k = 0; k < ln.modCount; ++k) {
            const ModEdge& me = p->modEdges[st.laneModRoutes[ln.modFirst + k]];
            held = held || p->nodes[me.from].rack->modStale;
            if (me.enabled) sum += me.values[frame] * me.depth * ln.modRange;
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
    for (ParamLane& ln : st.lanes) {
        // Held by a write pass: the plug-in keeps the hand's value. Released, the
        // lane sends its value at once.
        if (ln.holding()) {
            ln.lastSent = std::numeric_limits<double>::quiet_NaN();
            continue;
        }
        if (ln.clipTime) {
            // Clip time: the clip position its input will be heard at, at
            // each point it crosses, on the absolute grid, and afresh at each
            // new pass or anchor; nothing while its input reads nothing.
            for (std::uint32_t i = 0; clip && i < n; ++i) {
                std::int64_t at = 0;
                if (!clipLanePosition(*clip, i, at)) continue;
                const std::size_t cursor = ln.curve.cursor;
                const double value = valueAt(ln, at, i);
                const bool moved = at < ln.clipLast || ln.curve.cursor != cursor;
                ln.clipLast = at;
                if (std::isnan(ln.lastSent) || moved || (pos + i + origin) % kAutomationStep == 0) {
                    if (value != ln.lastSent && st.blockEvents.size() < st.blockEvents.capacity()) {
                        host::Event event;
                        event.kind = host::Event::Kind::Param;
                        event.time = i;
                        event.paramId = ln.clapId;
                        event.value = value;
                        st.blockEvents.push_back(event);
                        ln.lastSent = value;
                    }
                }
            }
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
                if (std::isnan(ln.lastSent) || crossed ||
                    (pos + i + origin) % kAutomationStep == 0) {
                    const double value = valueAt(ln, pos + i, i);
                    if (value != ln.lastSent && st.blockEvents.size() < st.blockEvents.capacity()) {
                        host::Event event;
                        event.kind = host::Event::Kind::Param;
                        event.time = i;
                        event.paramId = ln.clapId;
                        event.value = value;
                        st.blockEvents.push_back(event);
                        ln.lastSent = value;
                    }
                }
                previous = at;
            }
            continue;
        }
        const auto pts = ln.curve.points();
        const std::int64_t from = pos - ln.curve.deviceShift;  // the block, as the curve is drawn
        auto pi = static_cast<std::size_t>(
            std::lower_bound(pts.begin(), pts.end(), from,
                             [](const Curve::Pt& pt, std::int64_t x) { return pt.sample < x; }) -
            pts.begin());
        const auto phase = ((pos % kAutomationStep + origin % kAutomationStep) % kAutomationStep +
                            kAutomationStep) %
                           kAutomationStep;
        auto grid = static_cast<std::uint32_t>((kAutomationStep - phase) % kAutomationStep);
        bool initial = std::isnan(ln.lastSent);
        for (;;) {
            const std::uint32_t atPoint = pi < pts.size() && pts[pi].sample < from + n
                                              ? static_cast<std::uint32_t>(pts[pi].sample - from)
                                              : n;
            const std::uint32_t at = std::min({initial ? 0u : n, grid, atPoint});
            if (at >= n) break;
            const double v = valueAt(ln, pos + at, at);
            if (v != ln.lastSent && st.blockEvents.size() < st.blockEvents.capacity()) {
                host::Event e;
                e.kind = host::Event::Kind::Param;
                e.time = at;
                e.paramId = ln.clapId;
                e.value = v;
                st.blockEvents.push_back(e);
                ln.lastSent = v;
            }
            if (at == grid) grid += kAutomationStep;
            if (at == atPoint) ++pi;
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
void modulateStage(Plan& p, Stage& st, std::int64_t pos, std::uint32_t n, std::int64_t origin,
                   const void* self, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    // A run's start is this block's whatever is sent: a stage with no route
    // yet, or not processing, leaves it, so a route an edit adds later (an
    // adoption) or a stage that processes later keeps to the grid. A chain
    // that does not run leaves it too (skipModulation).
    const bool runStart = st.modRunStart;
    st.modRunStart = false;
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
    const std::size_t before = st.blockEvents.size();
    // A bridged block carries at most kBridgeBlockEvents: past that the
    // event waits here instead of being cut there.
    const std::size_t room =
        in->isolated()
            ? std::min<std::size_t>(st.blockEvents.capacity(), host::Instance::kBridgeBlockEvents)
            : st.blockEvents.capacity();
    const auto phase =
        ((pos % kAutomationStep + origin % kAutomationStep) % kAutomationStep + kAutomationStep) %
        kAutomationStep;
    const auto grid = static_cast<std::uint32_t>((kAutomationStep - phase) % kAutomationStep);
    // A run's first frame, then the grid: the plug-in does not keep what it
    // was sent before the locate up to the first grid point (n > 0).
    const std::uint32_t first = runStart ? 0 : grid;
    for (std::uint32_t g = first; g < n; g = g < grid ? grid : g + kAutomationStep)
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
                if (me.enabled) sum += me.values[g] * me.depth * m.range;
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
    if (st.blockEvents.size() > before) sortEventsByTime(st.blockEvents, sortScratch);
}

// A chain that does not run this block (an input chain while its track is
// not armed with an input, a take's chain while its clip is not playing)
// consumes a run's start as modulateStage does, so when it first runs, in
// a plan an adoption brings (an arm while playing), it keeps to the grid.
void skipModulation(std::vector<Stage>& chain) SUPPLE_RT {
    for (Stage& st : chain) st.modRunStart = false;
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

// Whether a stage that sleeps in silence (autoBypassOnSilence) hears any: its
// input, with what is pinned past its pair, or its key.
bool silentInput(const Stage& st, const Stereo& sum, std::uint32_t n) SUPPLE_RT {
    for (std::size_t c = 2; c < st.inPtr.size(); ++c)
        for (std::uint32_t i = 0; st.inPtr[c] && i < n; ++i)
            if (st.inPtr[c][i] != 0) return false;
    for (std::uint32_t i = 0; i < n; ++i)
        if (sum.l[i] != 0 || sum.r[i] != 0 || (st.keyed && (st.key.l[i] != 0 || st.key.r[i] != 0)))
            return false;
    for (const auto& channel : st.keyMore)
        for (std::uint32_t i = 0; i < n; ++i)
            if (channel[i] != 0) return false;
    return true;
}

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
        if (downsample(*from.filter, from.high.data(), to, n, os) != 0) valid = false;
    }
    return valid;
}

// The transport at the stage's input.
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

// The level to reach: 0 bypassed.
float wetTarget(const Stage& st) SUPPLE_RT {
    return static_cast<float>(st.bypass ? 0.0 : st.instrument ? 1.0 : st.wet);
}

// The wet level at frame `i` of the block: on its ramp, which had `blockRampLeft` frames to go as
// the block began, or at its target.
float wetAt(const Plan& p, const Stage& st, float target, std::uint32_t i) SUPPLE_RT {
    if (st.blockRampLeft <= i + 1) return target;
    const float t =
        1.0f - static_cast<float>(st.blockRampLeft - i) / static_cast<float>(p.smoothFrames);
    return st.rampFromWet + (st.rampToWet - st.rampFromWet) * t;
}

// How far what the output pins' channels had comes through at frame `i` of the block
// (Stage::through).
float throughAt(const Plan& p, const Stage& st, std::uint32_t i) SUPPLE_RT {
    if (st.host.active()) return 1.0f - st.host.gates[i];  // an envelope has the bypass
    const auto done =
        st.bypass ? std::min(st.through + i, p.smoothFrames) : st.through - std::min(st.through, i);
    return static_cast<float>(done) / static_cast<float>(p.smoothFrames);
}

// The plug-in's output over the stage's dry signal, crossfading to the wet
// level `target` while it changes (an instrument's "dry" is what came in: it
// stays).
void mixWetDry(const Plan& p, Stage& st, Stereo& sum, std::uint32_t n, float target) SUPPLE_RT {
    for (std::uint32_t i = 0; i < n; ++i) {
        const float wet = wetAt(p, st, target, i), dryGain = st.instrument ? 1.0f : 1.0f - wet;
        sum.l[i] = st.out.l[i] * wet + sum.l[i] * dryGain;
        sum.r[i] = st.out.r[i] * wet + sum.r[i] * dryGain;
    }
    if (n > 0) st.appliedWet = wetAt(p, st, target, n - 1);
    st.wetRampLeft -= std::min(st.wetRampLeft, n);
}

// This block's wet level and bypass where envelopes move them, from where they were.
void moveLevels(const Plan& p, Stage& st, std::int64_t pos, std::uint32_t n) SUPPLE_RT {
    HostLevels& h = st.host;
    const bool wetMoves = h.wet.active() && !h.holdWet && !st.instrument;
    const bool gateMoves = h.bypass.active() && !h.holdBypass;
    const double wet = st.instrument ? 1.0 : st.wet, gate = st.bypass ? 0.0 : 1.0;
    const double step = 1.0 / std::max(1.0, double(p.smoothFrames));
    for (std::uint32_t i = 0; i < n; ++i) {
        const double toLevel = wetMoves ? std::clamp(h.wet.at(pos + i) / 100.0, 0.0, 1.0) : wet;
        const double toGate = gateMoves ? (h.bypass.at(pos + i) >= 0.5 ? 0.0 : 1.0) : gate;
        if (h.gate < 0.0) {
            h.level = toLevel;
            h.gate = toGate;
            if (const auto was = static_cast<double>(st.appliedWet); was >= 0.0) {
                // The stage's own ramp ends here.
                h.level = std::max(toLevel, was);
                h.gate = h.level > 0.0 ? was / h.level : toGate;
            }
        }
        h.level += std::clamp(toLevel - h.level, -step, step);
        h.gate += std::clamp(toGate - h.gate, -step, step);
        h.levels[i] = static_cast<float>(h.level);
        h.gates[i] = static_cast<float>(h.gate);
    }
    st.appliedWet = static_cast<float>(h.level * h.gate);
    st.wetRampLeft = 0;
}

// The plug-in's output over the stage's dry signal, by the levels of moveLevels. A pinned stage's
// bypass is its output pins' (runPinned), since its input may be other channels.
void mixMovedLevels(const Stage& st, Stereo& sum, std::uint32_t n) SUPPLE_RT {
    const HostLevels& h = st.host;
    for (std::uint32_t i = 0; i < n; ++i) {
        const float wet = st.pinned ? h.levels[i] : h.levels[i] * h.gates[i];
        const float dryGain = st.instrument ? 1.0f : 1.0f - wet;
        sum.l[i] = st.out.l[i] * wet + sum.l[i] * dryGain;
        sum.r[i] = st.out.r[i] * wet + sum.r[i] * dryGain;
    }
}

}  // namespace

StageRun runStage(Plan& p, Stage& st, Stereo& sum, std::uint32_t n,
                  const host::Transport& transport, std::int64_t pos, const void* self,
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
        st.appliedWet = -1.0f;
        st.wetRampLeft = 0;  // no ramp to carry: `appliedWet` holds nothing
        st.host.level = st.host.gate = -1.0;
        return StageRun::Dry;
    }
    const bool moved = st.host.active();
    if (moved) moveLevels(p, st, pos, n);
    // The wet level to reach (0 bypassed); a change ramps from the level
    // last applied, the plugin running until the ramp is done.
    const float target = wetTarget(st);
    if (st.appliedWet < 0.0f) st.appliedWet = target;  // new here: no ramp
    if (!moved && (st.wetRampLeft ? target != st.rampToWet : target != st.appliedWet)) {
        st.rampFromWet = st.appliedWet;
        st.rampToWet = target;
        st.wetRampLeft = p.smoothFrames;
    }
    st.blockRampLeft = st.wetRampLeft;
    const bool requested = st.instance->takeProcessRequest();
    const bool off =
        moved ? st.host.staysBypassed() && st.host.gates[0] == 0.0f && st.host.gate == 0.0
              : st.bypass && st.wetRampLeft == 0 && (!st.replaces || st.through >= p.smoothFrames);
    if (off && st.blockEvents.empty() && !requested &&
        !st.instance->needsAudioFlush()) {  // bypassed and faded out
        st.dry.process(sum.l.data(), sum.r.data(), n);
        st.appliedWet = 0.0f;
        return StageRun::Ran;
    }
    if (st.autoBypassOnSilence && st.sleeping && st.blockEvents.empty() && !requested &&
        !st.instance->needsAudioFlush() && silentInput(st, sum, n)) {
        st.dry.process(sum.l.data(), sum.r.data(), n);
        return StageRun::Ran;
    }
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
    const host::Transport mappedTransport = stageTransport(p, st, transport, pos);
    b.transport = &mappedTransport;
    b.steadyTime = pos * os;
    noteSentValues(st);
    using Result = host::Instance::ProcessResult;
    const Result result = st.instance->processBlock(b, &st.outEvents);
    if (os > 1)
        for (host::Event& e : st.blockEvents) e.time /= os;
    // Its output not taken: its compensated input (no instrument sound, no
    // aux outputs), from which the ramp leads back to its wet level once a
    // block's output is taken again.
    const auto passDry = [&] {
        st.dry.process(sum.l.data(), sum.r.data(), n);
        st.appliedWet = 0.0f;
        st.wetRampLeft = 0;
        if (moved) st.host.gate = 0.0;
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
    st.sleeping = st.autoBypassOnSilence && st.instance->sleeping();
    if (result == Result::Late) return passDry();  // its output never came
    st.auxWritten = true;
    // Its dry signal, delayed by its latency in place (the plug-in is done
    // with its input): an instrument adds its output to what came in; an
    // effect mixes wet and dry, all wet its output alone (valid as it is).
    // Two loud signals can sum past float's range: those samples are zeroed.
    st.dry.process(sum.l.data(), sum.r.data(), n);
    if (st.dryThrough) {  // its audio is what came in, compensated: there is nothing to fade
        st.appliedWet = target;
        st.wetRampLeft = 0;
        return StageRun::Ran;
    }
    if (moved) {
        mixMovedLevels(st, sum, n);
        if (scrubbed(sum, n)) incident.bad = true;
        return StageRun::Ran;
    }
    if (st.wetRampLeft == 0 && !st.instrument && target == 1.0f) {
        sum.copyFrom(st.out, n);
        st.appliedWet = target;
        return StageRun::Ran;
    }
    mixWetDry(p, st, sum, n, target);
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
    const bool moved = st.host.active();
    const float target = wetTarget(st);
    const bool mixed = moved || st.blockRampLeft > 0 || target != 1.0f;
    for (std::size_t k = 0; k < st.auxOutPin.size(); ++k) {
        if (st.auxOutPin[k] < 0) continue;
        const float* from = st.auxOut[k].data();
        float* const to = audio.channel(st.auxOutPin[k]);
        const bool own = k >= st.wetOuts;
        if (own ? !moved && !st.bypass && st.through == 0 : !mixed)
            std::copy_n(from, n, to);
        else if (own)
            mixInto(p, st, to, from, n, self,
                    [&](std::uint32_t i) SUPPLE_RT { return 1.0f - throughAt(p, st, i); });
        else
            mixInto(p, st, to, from, n, self, [&](std::uint32_t i) SUPPLE_RT {
                return moved ? st.host.levels[i] * st.host.gates[i] : wetAt(p, st, target, i);
            });
    }
}

// The pair a stage mixed, in `pinBuf`, on its way to its output pins, whose channels may have had
// something else than its input: that takes its dry signal's place as the plug-in fades. All
// channels have been delayed by its latency, and none has been written yet.
void fadeThrough(Plan& p, const ChainAudio& audio, Stage& st, std::uint32_t n,
                 const void* self) SUPPLE_RT {
    const bool moved = st.host.active();
    if (!moved && !st.bypass && st.through == 0) return;
    for (int side = 0; side < 2; ++side) {
        if (st.outPin[side] < 0) continue;
        float* x = side ? st.pinBuf.r.data() : st.pinBuf.l.data();
        const float* had = audio.channel(st.outPin[side]);
        if (moved) {  // the pair has its wet level alone (mixMovedLevels)
            for (std::uint32_t i = 0; i < n; ++i) {
                const float gate = st.host.gates[i];
                x[i] = x[i] * gate + had[i] * (1.0f - gate);
            }
        } else {
            if (st.outPin[side] == st.inPin[side]) continue;
            const float* dry = audio.channel(st.inPin[side]);
            for (std::uint32_t i = 0; i < n; ++i) {
                const float t = throughAt(p, st, i);
                x[i] = t >= 1.0f ? had[i] : x[i] + (had[i] - dry[i]) * t;
            }
        }
        if (scrubNonFinite(x, n) != 0) noteInput(p, st, self, true);
    }
}

// What follows the block: a block whose output was not taken let every channel through. An
// envelope's bypass leaves its place here for when the envelope goes.
void passThrough(const Plan& p, Stage& st, std::uint32_t n, StageRun run) SUPPLE_RT {
    if (run != StageRun::Ran)
        st.through = p.smoothFrames;
    else if (st.host.active())
        st.through = static_cast<std::uint32_t>(
            std::lround((1.0 - st.host.gate) * static_cast<double>(p.smoothFrames)));
    else if (st.bypass)
        st.through = std::min(st.through + n, p.smoothFrames);
    else
        st.through -= std::min(st.through, n);
}

// A pinned stage, or one of a chain with more channels than the pair: the plug-in reads its input
// pins and writes its output pins (its dry signal is its input's); the channels it does not write
// are delayed by its latency. One that is bypassed and has faded out, or idle, passes every channel
// through, delayed.
bool runPinned(Plan& p, const ChainAudio& audio, Stage& st, std::uint32_t n,
               const host::Transport& transport, std::int64_t pos, const void* self) SUPPLE_RT {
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
    if (st.appliedWet < 0.0f) st.through = st.bypass ? p.smoothFrames : 0;  // new here: no fade
    if (!st.pinned) {  // the main pair as usual; the others keep time
        delayChannels(2);
        const StageRun run = runStage(p, st, audio.pair, n, transport, pos, self, bad);
        if (run == StageRun::Failed) return false;
        writeAuxOutputs(p, audio, st, n, self);
        passThrough(p, st, n, run);
        return true;
    }
    std::copy_n(audio.channel(st.inPin[0]), n, st.pinBuf.l.begin());
    std::copy_n(audio.channel(st.inPin[1]), n, st.pinBuf.r.begin());
    for (std::size_t k = 0; k < st.inMore.size(); ++k)
        st.inPtr[2 + k] = st.inMore[k] >= 0 ? audio.channel(st.inMore[k]) : nullptr;
    const StageRun run = runStage(p, st, st.pinBuf, n, transport, pos, self, bad);
    if (run == StageRun::Failed) return false;
    // Every channel's delay line keeps time (the output pins' too), so a
    // block whose output is not taken passes each channel through, delayed,
    // once.
    delayChannels(0);
    if (run == StageRun::Ran && !st.dryThrough) {
        fadeThrough(p, audio, st, n, self);
        std::copy_n(st.pinBuf.l.begin(), n, audio.channel(st.outPin[0]));
        if (st.outPin[1] >= 0) std::copy_n(st.pinBuf.r.begin(), n, audio.channel(st.outPin[1]));
        writeAuxOutputs(p, audio, st, n, self);
    }
    passThrough(p, st, n, run);
    return true;
}

}  // namespace

bool runChainStage(Plan& p, std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                   std::uint32_t n, const host::Transport& transport, std::int64_t pos,
                   const void* self) SUPPLE_RT {
    const bool ran = st.chanDelay.empty()
                         ? runStage(p, st, audio.pair, n, transport, pos, self) != StageRun::Failed
                         : runPinned(p, audio, st, n, transport, pos, self);
    if (ran) leaveGroup(chain, st, audio, n);
    return ran;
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
                    std::uint32_t n, const host::Transport& transport, std::int64_t block,
                    const void* self, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    const std::int64_t pos = block + offset;
    // A compensated bypass delivers no events. Keep automation unsent, like
    // PluginModule's gate/modulation history, until the plug-in is available.
    if (!stageUnavailable(st, self)) {
        automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), nullptr, nullptr,
                      sortScratch);
        // Notes from the patch, then automation at each frame.
        sortEventsByTime(st.blockEvents, sortScratch);
    }
    st.sourceIds.clear();
    st.releases = 0;
    st.processed = false;
    // What the main thread takes of its reports is read once the block is over, so this part's go
    // behind those of the parts before it. The run sees its own alone.
    const host::OutputEvents before = st.outEvents;
    st.outEvents.storage = before.storage.subspan(before.count);
    const bool ran = st.chanDelay.empty()
                         ? runStage(p, st, audio.pair, n, transport, pos, self) != StageRun::Failed
                         : runPinned(p, audio, st, n, transport, pos, self);
    host::OutputEvents& out = st.outEvents;
    std::size_t kept = before.count;
    for (host::OutputEvent e : out.storage.first(out.count)) {
        if (e.kind == host::OutputEvent::Kind::NoteEnd || e.midiOutput()) continue;
        e.time += offset;
        before.storage[kept++] = e;
    }
    out.storage = before.storage;
    out.count = kept;
    out.dropped += before.dropped;
    out.unsupported += before.unsupported;
    out.lost = out.lost || before.lost;
    return ran;
}

}  // namespace supple::engine::detail

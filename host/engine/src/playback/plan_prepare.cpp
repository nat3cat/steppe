// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plan preparation (plan.h): instances activated, parameters and modulation
// bound, latencies solved and compensated, buffers, events and clips sized.
#include "launcher/clip_launch.h"
#include "playback/plan_compile.h"
#include "playback/plan_internal.h"
#include "playback/plan_takes.h"
#include "playrate/rate_sources.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>

#include "commands/param_ref.h"
#include "midi/track_midi.h"
#include "project/media_files.h"
#include "project/spliced_takes.h"
#include "rack/rack_latency.h"
#include "supple/clap/semantic_params.h"
#include "supple/engine/plugin_layout.h"
#include "supple/model/clip_window.h"
#include "supple/model/freeze.h"

namespace supple::engine::detail {

namespace {
std::int64_t tapOffset(const Node& n, model::Tap tap) {
    return tap == model::Tap::PreFx ? 0 : n.latChain;
}
std::int64_t edgeTapOffset(const Node& source, const Edge& edge) {
    return edge.rackOut >= 0 || edge.rackNotes >= 0 ? edge.rackLatency
                                                    : tapOffset(source, edge.tap);
}
}  // namespace

// Resolves an envelope's plugin parameter: a semantic key (physical values)
// or, for any plugin, a CLAP id ("12") or parameter name (CLAP values).
struct ResolvedLane {
    ParamLane lane;
    double lo = 0.0, hi = 1.0;
    double toLaneDomain(double v) const {
        if (lane.spec)
            return params::toNormalized(lane.spec->spec, params::clampPhysical(lane.spec->spec, v));
        return std::clamp(v, lo, hi);
    }
};

// A plain lane whose instance takes normalized parameter values (VST3): the
// envelope points move into the plugin's normalized domain, so the events the
// audio thread sends need no conversion there. An edit controller is called
// here, on the compile (main) thread, never on the audio thread.
bool toNormalizedDomain(host::Instance& in, std::uint32_t param, Curve& curve) {
    const auto normalize = [&](Curve::Pt& pt) {
        const auto n = in.normalizedParam(param, pt.value);
        if (!n) return false;
        pt.value = *n;
        return true;
    };
    return std::ranges::all_of(curve.points, normalize) &&
           std::ranges::all_of(curve.originals, [&](Curve::Anchors& whole) {
               return normalize(whole.from) && normalize(whole.to);
           });
}

Result<ResolvedLane> paramLane(host::Instance& in, const std::string& param,
                               std::map<host::Instance*, json::Value>& schemas) {
    ResolvedLane r;
    const auto list = in.params();
    // The one resolver; a
    // stored ambiguous name binds its first match, as it always did.
    json::Value* described = nullptr;
    if (in.info().semantic) {
        auto it = schemas.find(&in);
        if (it == schemas.end()) {
            auto schema = in.semanticSchema();
            it = schemas.emplace(&in, schema ? std::move(*schema) : json::Value()).first;
        }
        described = &it->second;
    }
    auto ref = resolveParam(list, described, param, in.info().name, Ambiguity::First);
    if (!ref)
        return Error("engine.automation", ref.error().message, {},
                     "choose a writable parameter from fx.describe or remove the obsolete "
                     "envelope with env.remove");
    if (ref->semantic) {
        auto d = params::fromDescription(ref->canonical, *ref->semantic);
        if (!d) return std::move(d).error();
        if ((*d)->spec.flags & params::kReadonly)
            return Error("engine.automation", param + " is read-only", {},
                         "choose a writable parameter from fx.describe or remove the obsolete "
                         "envelope with env.remove");
        if (std::none_of(list.begin(), list.end(),
                         [&](const auto& info) { return info.id == (*d)->spec.id; }))
            return Error("engine.automation", param + " is absent from the current parameter list",
                         {},
                         "choose a writable parameter from fx.describe or remove the obsolete "
                         "envelope with env.remove");
        r.lane.clapId = (*d)->spec.id;
        r.lane.spec = std::shared_ptr<const params::DescribedParam>(std::move(*d));
        return r;
    }
    const host::ParamInfo& pi = *ref->info;
    if (pi.flags & CLAP_PARAM_IS_READONLY)
        return Error("engine.automation", param + " is read-only", {},
                     "choose a writable parameter from fx.describe or remove the obsolete "
                     "envelope with env.remove");
    r.lane.clapId = pi.id;
    r.lo = pi.min;
    r.hi = pi.max;
    return r;
}

namespace {
// The stages of a parallel group, `latency` its slowest one's. On each channel
// that a stage writes it adds what it would have left there by itself. One that
// no stage writes passes once: the last stage delays it, when every other has
// heard it, and in between each leaves what it does not write as it is.
void layoutGroup(std::span<Stage> stages, std::int64_t latency, std::size_t block) {
    const auto writes = [](const Stage& st) {
        std::set<int> channels{st.outPin[0], st.outPin[1]};
        channels.insert(st.auxOutPin.begin(), st.auxOutPin.end());
        channels.erase(-1);
        return channels;
    };
    std::set<int> all;
    for (const Stage& st : stages) all.merge(writes(st));
    Stage& first = stages.front();
    first.groupChannels.assign(all.begin(), all.end());
    for (auto* buffers : {&first.groupIn, &first.groupOut}) {
        buffers->resize(all.size());
        for (auto& buffer : *buffers) zeroed(buffer, block);
    }
    for (Stage& st : stages) {
        const std::set<int> own = writes(st);
        for (std::size_t k = 0; k < first.groupChannels.size(); ++k) {
            if (!own.contains(first.groupChannels[k])) continue;
            st.branch.push_back({first.groupChannels[k], k, {}});
            st.branch.back().align.init(latency - compLatency(st));
        }
        const bool last = &st == &stages.back();
        for (int c = 0; c < static_cast<int>(st.chanDelay.size()); ++c)
            if (!own.contains(c))
                st.chanDelay[static_cast<std::size_t>(c)].init(last && !all.contains(c) ? latency
                                                                                        : 0);
    }
}

// Parallel groups and compensated latency of one chain (stages prepared): a
// group's latency is its slowest branch's, the others delayed to match.
std::int64_t layoutChain(std::vector<Stage>& chain, std::size_t block) {
    std::int64_t total = 0;
    for (std::size_t k = 0; k < chain.size();) {
        std::size_t end = k + 1;
        while (end < chain.size() && chain[end].parallel) ++end;
        std::int64_t latency = 0;
        for (std::size_t j = k; j < end; ++j) latency = std::max(latency, compLatency(chain[j]));
        const bool grouped = end - k > 1;
        for (std::size_t j = k; j < end; ++j) {
            Stage& st = chain[j];
            st.before = total;
            st.group = grouped ? static_cast<int>(k) : -1;
            st.groupEnd = grouped && j + 1 == end;
        }
        if (grouped) layoutGroup(std::span(chain).subspan(k, end - k), latency, block);
        total += latency;
        k = end;
    }
    return total;
}

// Says which channels of a plug-in's main ports, and of its key while it has one, nothing is
// connected to (ADR-0020).
void warnOfUnnamedChannels(Plan& p, const Stage& st) {
    const auto missing = mainChannels(st.instance->ports(), st.inPins, st.outPins,
                                      st.keyed ? 2 + st.keyMore.size() : 0)
                             .shortfall();
    if (missing.empty()) return;
    p.warnings.push_back(st.fx.str() + ": engine.layout: " + st.instance->info().name + " uses " +
                         missing + "; " + st.unpinnedHint);
}

// The resamplers' round trip (an instrument's output only its downward half)
// plus the plug-in's own latency, at the high rate, padded to a whole number
// of plan samples.
void oversampledLatency(Stage& st) {
    const std::int64_t os = st.os;
    dsp::HalfbandOversampler filter;
    filter.prepare(st.os);
    const std::int64_t trip = filter.latency() * os;
    const std::int64_t high = st.reported + (st.instrument ? trip / 2 : trip);
    st.osPad = (os - high % os) % os;
    st.latency = (high + st.osPad) / os;
}

// A resampler and room at the high rate for each channel the plug-in is given.
void prepareOversampling(Stage& st, std::size_t block) {
    const bool on = st.instance && st.os > 1;
    const auto channels = [&](std::vector<OversampledChannel>& of, std::size_t count,
                              std::int64_t pad) {
        of.resize(on ? count : 0);
        for (OversampledChannel& c : of) {
            c.filter = std::make_unique<dsp::HalfbandOversampler>();
            c.filter->prepare(st.os);
            zeroed(c.high, block * static_cast<std::size_t>(st.os));
            c.pad.init(pad);
        }
    };
    channels(st.osIn, st.hears ? std::max<std::size_t>(2, st.inPtr.size()) : 0, 0);
    channels(st.osKey, st.keyPtr.size(), 0);
    channels(st.osOut, st.dryThrough ? 0 : 2 + st.auxOut.size(), st.osPad);
    st.osInPtr.assign(st.osIn.size(), nullptr);
    st.osKeyPtr.assign(st.osKey.size(), nullptr);
    st.osOutPtr.clear();
    for (OversampledChannel& c : st.osOut) st.osOutPtr.push_back(c.high.data());
}

// A stage's plug-in: activated at the plan's rate and block.
Status prepareInstance(Plan& p, Stage& st) {
    host::Instance& in = *st.instance;
    p.pool->service(st.fx);
    // Without an output there is nothing for oversampling to resample.
    if (in.audioOutputChannels() == 0) st.os = 1;
    const auto os = static_cast<std::uint32_t>(st.os);
    const bool keyChanged = in.sidechainActive() != (st.keyed && in.sidechainChannels());
    // Failed as the pool recorded it, or quarantined by an executor
    // since service() above (any time during this prepare: the fault
    // is sticky, so each step reads it again): never reactivated,
    // its latency the one remembered for its compensated dry.
    const auto failed = [&] {
        return p.pool->failure(st.fx) || in.processFault() != host::Instance::ProcessFault::None;
    };
    const bool wrongSize = in.sampleRate() != p.rate * os || in.maxFrames() < p.block * os;
    std::optional<host::Instance::Hold> hold;  // until it is active again
    if (in.active() && !failed() && (wrongSize || keyChanged)) hold.emplace(in);
    if (hold && (*hold || (wrongSize && !in.busy()))) in.deactivate();
    if (!in.active() && !failed()) {
        SUPPLE_TRY(in.setSidechainActive(st.keyed));
        // A quarantine landing during activation refuses it: the
        // stage passes through, as for a recorded failure.
        if (auto activated = in.activate(p.rate * os, 1, p.block * os); !activated && !failed())
            return activated;
    }
    // The ports as the plug-in settled on them.
    st.hears = in.audioInputChannels() > 0;
    st.dryThrough = in.audioOutputChannels() == 0;
    st.instrument = !st.hears && !st.dryThrough;
    warnOfUnnamedChannels(p, st);
    // One reading for the latency used and the latency remembered.
    const bool faulted = failed();
    st.reported = in.latency();
    if (faulted) {
        st.latency = p.pool->rememberedLatency(st.fx);
    } else if (os > 1) {
        oversampledLatency(st);
    } else {
        st.latency = st.reported;
    }
    if (in.active() && !faulted)
        p.pool->rememberLatency(st.fx, static_cast<std::uint32_t>(st.latency));
    return {};
}

// One stage: its plug-in prepared, buffers sized.
Status prepareStage(Plan& p, Stage& st) {
    if (st.instance) SUPPLE_TRY(prepareInstance(p, st));
    if (const auto* failure = p.pool->failure(st.fx))
        p.warnings.push_back(st.fx.str() + ": " + failure->code + ": " + failure->message +
                             "; audio passes through unprocessed; fx.restart starts it again");
    st.dry.init(st.latency);
    st.out.init(p.block);
    st.key.init(st.keyed ? p.block : 0);
    if (st.instance && st.instance->acceptsNotes()) {
        reservedVoices(st.voices, 4096);
        reservedVoices(st.pendingVoices, 4096);
    }
    // A note-output plug-in's events feed the MIDI bus.
    sizedOutputs(st.outStorage,
                 st.instance && st.instance->outputsNotes() ? kBusOutputEvents : 256);
    st.outEvents.storage = st.outStorage;
    return {};
}

// A stage's channels past the pair, of its main input, its key and its auxiliary outputs, as far
// as the plug-in has them.
void trimPins(Stage& st) {
    const std::size_t ins = st.instance ? st.instance->audioInputChannels() : 0;
    if (st.inMore.size() + 2 > ins) st.inMore.resize(ins > 2 ? ins - 2 : 0);
    st.inPtr.assign(st.inMore.empty() ? 0 : 2 + st.inMore.size(), nullptr);
    const std::size_t keys = st.instance && st.keyed ? st.instance->sidechainChannels() : 0;
    if (st.keyMore.size() + 2 > keys) st.keyMore.resize(keys > 2 ? keys - 2 : 0);
    if (st.keyPins.size() > 2 + st.keyMore.size()) st.keyPins.resize(2 + st.keyMore.size());
    st.keyChannels = static_cast<std::uint32_t>(std::min(keys, 2 + st.keyMore.size()));
    const std::size_t auxOuts = st.instance ? st.instance->auxOutputChannels() : 0;
    if (st.auxOutPin.size() > auxOuts) st.auxOutPin.resize(auxOuts);
    while (!st.auxOutPin.empty() && st.auxOutPin.back() < 0) st.auxOutPin.pop_back();
}

// What those need, at the oversampled rate too, and, where a stage has pins or its chain more
// channels than the pair, a delay for each of the chain's `channels`.
void preparePins(Stage& st, int channels, std::size_t block) {
    trimPins(st);
    st.wetOuts = st.instance && !st.instrument
                     ? std::min<std::size_t>(st.instance->ports().outPastPair, st.auxOutPin.size())
                     : 0;
    st.auxOut.resize(st.auxOutPin.size());
    for (auto& buffer : st.auxOut) zeroed(buffer, block);
    st.auxOutPtr.clear();
    for (auto& buffer : st.auxOut) st.auxOutPtr.push_back(buffer.data());
    for (auto& buffer : st.keyMore) zeroed(buffer, block);
    st.keyPtr.assign(st.keyed ? 2 + st.keyMore.size() : 0, nullptr);
    for (std::size_t c = 0; c < st.keyPtr.size(); ++c)
        st.keyPtr[c] = st.keyChannel(static_cast<int>(c));
    st.chanDelay.clear();
    if (st.pinned || channels > 2) {
        st.chanDelay.resize(static_cast<std::size_t>(channels));
        for (MonoDelay& d : st.chanDelay) d.init(st.latency);
        st.pinBuf.init(block);
    }
    prepareOversampling(st, block);
}

// A rack's plug-ins, and buffers for the channels they have past the pair where cables bring or
// take them.
Status prepareRackStages(Plan& p, Node& n) {
    if (!n.rack) return {};
    for (PluginBinding& b : n.rack->plugins) {
        b.io.init(p.block);
        if (b.stage < 0) continue;
        Stage& st = n.rackStages[static_cast<std::size_t>(b.stage)];
        SUPPLE_TRY(prepareStage(p, st));
        const bool in = !st.inMore.empty(), out = !st.auxOutPin.empty();
        trimPins(st);
        const auto unheard = [&](const char* what, const char* port) {
            p.warnings.push_back(st.fx.str() + ": " + st.instance->info().name + " has no " + what +
                                 " past the first two; the cable at " + port + " carries nothing");
        };
        if (in && st.instance && st.inMore.empty()) unheard("inputs", "in_more");
        if (out && st.instance && st.auxOutPin.empty()) unheard("outputs", "out_more");
        b.more.resize(std::max(st.inMore.size(), st.auxOutPin.size()));
        for (auto& buffer : b.more) zeroed(buffer, p.block);
        b.steps.assign(2 + b.more.size(), {});
        preparePins(st, 2 + static_cast<int>(b.more.size()), p.block);
    }
    return {};
}

// A chain beside the strip's own, a take's or an input's: its stages, and `more`, the buffers of
// the channels its pins reach past the pair. Its latency.
Result<std::int64_t> prepareSideChain(Plan& p, std::vector<Stage>& chain,
                                      std::vector<std::vector<float>>& more) {
    for (Stage& st : chain) {
        SUPPLE_TRY(prepareStage(p, st));
        preparePins(st, 2 + static_cast<int>(more.size()), p.block);
    }
    for (auto& buffer : more) zeroed(buffer, p.block);
    return layoutChain(chain, p.block);
}

// A node's input FX, and the channels that only run beside them.
Status prepareInputChain(Plan& p, Node& n) {
    const bool beside = !n.inputMoreDelay.empty();
    std::vector<std::vector<float>> none;
    auto latency = prepareSideChain(p, n.inputChain, beside ? none : n.inputMore);
    if (!latency) return std::move(latency).error();
    n.inputLatency = *latency;
    if (beside)
        for (auto& buffer : n.inputMore) zeroed(buffer, p.block);
    for (MonoDelay& d : n.inputMoreDelay) d.init(n.inputLatency);
    n.inputBuf.init(n.inputChain.empty() ? 0 : p.block);
    return {};
}

// A node's take chains, and how far ahead its launched clips' run.
Status prepareTakeChains(Plan& p, Node& n) {
    for (TakeChain& tc : n.takeChains) {
        auto latency = prepareSideChain(p, tc.chain, tc.more);
        if (!latency) return std::move(latency).error();
        tc.latency = *latency;
        if (!tc.clipChain)
            for (Stage& st : tc.chain) st.steps.assign(2 + tc.more.size(), {});
        tc.noteTarget = -1;
        for (std::size_t k = 0; k < tc.chain.size() && tc.noteTarget < 0; ++k)
            if (tc.chain[k].instance && tc.chain[k].instance->acceptsNotes())
                tc.noteTarget = static_cast<int>(k);
        tc.buf.init(p.block);
    }
    // Clip chains run the node's launch lead ahead, each delayed back by
    // the rest (ADR-0097).
    n.launchLead = 0;
    for (const TakeChain& tc : n.takeChains)
        if (tc.clipChain) n.launchLead = std::max(n.launchLead, tc.latency);
    for (TakeChain& tc : n.takeChains)
        if (tc.clipChain) {
            tc.delay.init(static_cast<std::size_t>(n.launchLead - tc.latency));
            tc.delayAt = 0;
        }
    return {};
}

// A node's chain: which plug-in plays its notes, which feed its MIDI bus, and
// the auxiliary and per-channel buffers.
Status prepareChain(Plan& p, Node& n) {
    int stageIndex = 0;
    for (Stage& st : n.chain) {
        SUPPLE_TRY(prepareStage(p, st));
        if (n.noteTarget < 0 && st.instance && st.instance->acceptsNotes())
            n.noteTarget = stageIndex;
        if (n.midiBusOn && st.instance && st.instance->outputsNotes()) {
            st.busPart = static_cast<int>(n.midiBusStages.size());
            n.midiBusStages.push_back(stageIndex);
        }
        preparePins(st, 2 + n.auxCount, p.block);
        ++stageIndex;
    }
    return {};
}

void sizeNodeBuffers(Node& n, std::size_t block) {
    n.aux.resize(static_cast<std::size_t>(n.auxCount));
    for (auto& buffer : n.aux) zeroed(buffer, block);
    n.sum.init(block);
    n.preFx.init(block);
    for (auto& buffer : n.preFxMore) zeroed(buffer, block);
    n.rackInput.init(n.recordRack ? block : 0);
    n.preFader.init(block);
    n.post.init(block);
    n.items.init(n.postItems ? block : 0);
    n.mix.init(n.postItems ? block : 0);
    if (n.postLinked) n.postLink.init(block);
    if (n.postKeyed) n.postKey.init(block);
}

// A step at each place where a new plan can make one (carryMix).
void sizeSteps(Node& n) {
    const auto chain = [](std::vector<Stage>& stages, std::vector<ChainStep>& end,
                          std::size_t channels) {
        for (Stage& st : stages) {
            st.steps.assign(channels, {});
            st.keyGone.assign(st.keyed ? 2 + st.keyMore.size() : 0, {});
        }
        end.assign(channels, {});
    };
    if (n.rack) {
        n.goneIn.assign(n.rackIns.size(), {});
        return;
    }
    const std::size_t channels = 2 + n.aux.size();
    n.gone.assign(channels, {});
    n.printSteps.assign(2 * channels, {});
    chain(n.chain, n.chainEnd, channels);
    chain(n.inputChain, n.inputEnd,
          n.inputChain.empty() ? 0 : 2 + (n.inputMoreDelay.empty() ? n.inputMore.size() : 0));
}

// Each node's stages, their plug-ins activated and latencies measured, its
// chains laid out and its buffers sized; then the record taps' buffers.
Status prepareStages(Plan& p, const Session& s) {
    const std::size_t block = p.block;
    p.processedInputs.clear();
    for (Node& n : p.nodes) {
        SUPPLE_TRY(prepareRackStages(p, n));
        SUPPLE_TRY(prepareInputChain(p, n));
        SUPPLE_TRY(prepareTakeChains(p, n));
        SUPPLE_TRY(prepareChain(p, n));
        n.latChain = n.freeze ? time::samplesAt(
                                    double(n.freeze->latencyFrames) / s.project->sampleRate, p.rate)
                              : layoutChain(n.chain, block);
        if (n.rack) SUPPLE_TRY(prepareRackLatencies(n, s, p.rate));
        sizeNodeBuffers(n, block);
        sizeSteps(n);
        if (!n.recordedAs) continue;
        if (!n.inputChain.empty() && !n.recordInputs.empty()) {
            ProcessedInput in{
                *n.recordedAs, {n.inputBuf.l.data(), n.inputBuf.r.data()}, n.inputLatency};
            for (const auto& buffer : n.inputMore) in.channels.push_back(buffer.data());
            p.processedInputs.push_back(std::move(in));
        }
        if (n.recordRack)
            p.processedInputs.push_back(
                {*n.recordedAs, {n.rackInput.l.data(), n.rackInput.r.data()}, n.inputLatency});
    }
    for (RecordTap& tap : p.recordTaps) tap.pulled.init(block);
    return okStatus();
}

// A stage's wet level or bypass by its envelope.
void prepareHostLevel(Plan& p, const Session& s, Stage& st, Id id, const model::Envelope& env,
                      std::int64_t origin, bool onClip) {
    const bool wet = env.target.param == model::kWetParam;
    const char* const why = onClip ? "a clip's take FX take none"
                            : wet  ? st.instrument ? "an instrument has no dry sound" : nullptr
                            : st.instance->outputsNotes() ? "the plug-in sends notes"
                                                          : nullptr;
    if (why) {
        p.warnings.push_back(st.fx.str() + ": the envelope of " + env.target.param +
                             " moves nothing: " + why);
        return;
    }
    Automation curve = compileEnvelope(s, id, env, p.rate, origin);
    if (!curve.active()) return;
    (wet ? st.levels.wet : st.levels.bypass) = std::move(curve);
}

// Parameter topology may have changed during main-thread servicing or
// activation. Resolve from model points now, without touching a live plan.
void prepareLanes(Plan& p, const Session& s) {
    std::map<host::Instance*, json::Value> schemas;
    const auto laneOrigin = time::samplesAt(p.startSeconds, p.rate);
    for (Node& node : p.nodes)
        forEachStage(node, [&](Stage& st) {
            st.lanes.clear();
            st.levels = {};
            zeroed(st.levels.levels, p.block);
            zeroed(st.levels.gates, p.block);
            if (!st.instance || st.instance->processFault() != host::Instance::ProcessFault::None)
                return;
            // On a clip's take FX its lanes are in clip time: beats on a MIDI clip,
            // seconds on an audio one, from the clip's start.
            const model::Clip* clipOf = nullptr;
            for (const TakeChain& tc : node.takeChains)
                if (tc.clipChain && &st >= tc.chain.data() &&
                    &st < tc.chain.data() + tc.chain.size())
                    clipOf = s.clips.find(tc.item);
            for (const auto& entry : s.envelopes) {
                const auto& env = *entry.value;
                if (env.target.object != st.fx || !env.active) continue;
                if (model::hostControl(env.target)) {
                    prepareHostLevel(p, s, st, entry.id, env, laneOrigin, clipOf != nullptr);
                    continue;
                }
                // (Clip time takes no automation items: they sit on the timeline.)
                std::vector<model::EnvelopeCut> cuts;
                auto points = clipOf ? env.points : model::effectivePoints(s, entry.id, &cuts);
                if (points.empty()) continue;
                auto resolved = paramLane(*st.instance, env.target.param, schemas);
                if (!resolved) {
                    p.warnings.push_back(st.fx.str() + ": the envelope of " + env.target.param +
                                         " moves nothing: " + resolved.error().message);
                    continue;
                }
                if (p.pool->automationCleared(st.fx, resolved->lane.clapId)) {
                    p.warnings.push_back(st.fx.str() + ": the plug-in stopped the automation of " +
                                         env.target.param +
                                         "; the envelope is kept, and plays again when the "
                                         "plug-in lists its parameters anew");
                    continue;
                }
                const auto anchor = [&](const model::EnvPoint& pt) {
                    const double sec = env.timebase == model::Timebase::Time
                                           ? pt.pos
                                           : s.timeMap->secondsAt(pt.pos);
                    std::int64_t at = time::samplesAt(sec, p.rate) - laneOrigin;
                    if (clipOf && clipOf->kind == model::ClipKind::Midi)
                        at = std::llround((env.timebase == model::Timebase::Time
                                               ? s.timeMap->beatAt(pt.pos)
                                               : pt.pos) *
                                          kClipBeatTicks);
                    else if (clipOf)
                        at = time::samplesAt(sec, p.rate);
                    return Curve::Pt{at, resolved->toLaneDomain(pt.value), pt.shape, pt.tension};
                };
                Curve curve;
                curve.points.reserve(points.size());
                for (const auto& pt : points) curve.points.push_back(anchor(pt));
                curve.cut(cuts, anchor);
                resolved->lane.clipTime = clipOf != nullptr;
                if (!resolved->lane.spec && st.instance->paramsNormalized() &&
                    !toNormalizedDomain(*st.instance, resolved->lane.clapId, curve)) {
                    p.warnings.push_back(st.fx.str() + ": " + env.target.param +
                                         " cannot be automated by this plugin");
                    continue;
                }
                resolved->lane.curve.draw(std::move(curve));
                p.pool->noteAutomation(st.fx, resolved->lane.clapId, env.target.param);
                resolved->lane.envelope = entry.id;
                resolved->lane.writes = !clipOf && p.gestureHolds && model::writes(env.mode);
                resolved->lane.latches = env.mode != model::EnvMode::Touch;
                st.lanes.push_back(std::move(resolved->lane));
            }
            if (const auto* fx = s.fx.find(st.fx))
                for (const auto& own : p.pool->returning(st.fx, *fx))
                    if (std::ranges::none_of(st.lanes, [&](const ParamLane& lane) {
                            return lane.clapId == own.first;
                        }))
                        st.returns.push_back(own);
        });
    bindModulation(p, schemas);
}

// Whether `in` waits for a restart it asked for (`restartingNow`: the
// pool's restarting instances, sorted) until no plan has it. One that leaves
// its executor by itself (Engine::Impl::leaveLive) stays in the plan.
bool awaitsRestart(const std::vector<const host::Instance*>& restartingNow,
                   const host::Instance* in) {
    return std::binary_search(restartingNow.begin(), restartingNow.end(), in) && !in->leaving();
}

// Whether an executor may run `in`: active, not quarantined, and not waiting
// for a restart it asked for.
bool instanceRunnable(const host::Instance* in,
                      const std::vector<const host::Instance*>& restartingNow) {
    return in && in->active() && in->processFault() == host::Instance::ProcessFault::None &&
           !awaitsRestart(restartingNow, in);
}

// Each input constraint joins a source tap to a destination stage. Aux
// channels leave after the chain even when the main pair uses a pre-FX tap.
void solveLatencies(Plan& p) {
    const std::size_t block = p.block;
    for (auto& edge : p.edges) {
        const auto& source = p.nodes[edge.from];
        if (edge.rackOut >= 0)
            edge.rackLatency = source.rack->outLatencies[static_cast<std::size_t>(edge.rackOut)];
        else if (edge.rackNotes >= 0)
            edge.rackLatency =
                source.rack->notesOut[static_cast<std::size_t>(edge.rackNotes)].latency;
    }
    for (ModEdge& me : p.modEdges)
        if (me.modOut >= 0 && me.input >= 0 && me.input < rack::host::kModOutInputs)
            me.tap =
                p.nodes[me.from].rack->modOutInputLatencies[static_cast<std::size_t>(me.modOut)]
                                                           [static_cast<std::size_t>(me.input)];
    auto inputs = [&](std::size_t target, auto&& visit) {
        Node& n = p.nodes[target];
        for (std::size_t ei : n.in) {
            Edge& e = p.edges[ei];
            const Node& source = p.nodes[e.from];
            const auto before = e.stage < 0 ? 0 : n.chain[static_cast<std::size_t>(e.stage)].before;
            if (!e.auxOnly) visit(e.from, edgeTapOffset(source, e), before, e.delay);
            for (auto& link : e.auxLinks)
                visit(e.from, tapOffset(source, e.tap), before, link.delay);
        }
        // A modulation edge, as a sidechain into its target stage (ADR-0096):
        // a chain stage's latency ahead of it; the input chain is outside
        // compensation; a mixer target follows the whole chain and reads one
        // grid interval ahead for its interpolation, so its value arrives
        // that much earlier. A frozen track's FX (no stage: the print plays)
        // is outside compensation too. A take-chain stage runs ahead of the track
        // by its chain's lead (an item's latency, a clip's launch lead), less its
        // place in the chain, from where the items play: negative for a channel's
        // items and clips, possibly positive for a master's items. A take the plan
        // does not play is outside compensation.
        for (std::size_t mi : n.modIn) {
            ModEdge& me = p.modEdges[mi];
            std::int64_t before = 0;
            if (me.stage >= 0) {
                before = n.chain[static_cast<std::size_t>(me.stage)].before;
            } else if (me.takeChain >= 0) {
                const TakeChain& tc = n.takeChains[static_cast<std::size_t>(me.takeChain)];
                const std::int64_t lead = tc.clipChain ? n.launchLead : tc.latency;
                before = (n.postItems ? n.latChain : 0) +
                         tc.chain[static_cast<std::size_t>(me.takeStage)].before - lead;
            } else if (me.inputStage < 0 && me.target.object.kind != Kind::Fx) {
                std::int64_t targetLatency = n.latChain;
                if (n.rack && me.target.object.kind == Kind::Route) {
                    for (std::size_t ei : n.out)
                        if (p.edges[ei].route == me.target.object && p.edges[ei].rackSend) {
                            targetLatency = p.edges[ei].rackLatency;
                            break;
                        }
                }
                before = targetLatency - std::int64_t{kAutomationStep};
            }
            visit(me.from, me.tap, before, me.delay);
        }
    };
    // Retain the forward arrivals as diagnostics and the main output's startup
    // anchor. Actual source timing and edge padding come from the reverse solve.
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        Node& n = p.nodes[i];
        n.latIn = 0;
        inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto&) {
            n.latIn = std::max(n.latIn, p.nodes[from].latIn + tap - before);
        });
        n.timelineShift = INT64_MAX;
    }
    // The anchors: the main master and every master the device plays
    // (ADR-0056). They share one output latency, the largest of theirs, so
    // their outputs reach the device in step; with only the main master this
    // is its own latency, as before.
    std::vector<std::size_t> anchors{p.mainMaster};
    for (const OutputTap& o : p.outputs)
        if (std::find(anchors.begin(), anchors.end(), o.node) == anchors.end())
            anchors.push_back(o.node);
    p.outputLatency = 0;
    for (std::size_t a : anchors)
        p.outputLatency = std::max(p.outputLatency, p.nodes[a].latIn + p.nodes[a].latChain);
    for (std::size_t a : anchors) p.nodes[a].timelineShift = p.outputLatency - p.nodes[a].latChain;
    // ADR-0051: S = outputLatency - the latency downstream. Schedule every source
    // as late as its downstream paths permit, leaving padding only at splits.
    // Classification/monitoring never enters this solve. The main master is
    // the same anchor in offline and realtime plans (also for selected taps).
    for (std::size_t i = p.nodes.size(); i-- > 0;) {
        const Node& n = p.nodes[i];
        if (n.timelineShift == INT64_MAX) continue;
        inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto&) {
            auto& shift = p.nodes[from].timelineShift;
            shift = std::min(shift, n.timelineShift + before - tap);
        });
    }
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        Node& n = p.nodes[i];
        // Nodes not upstream of main follow their already scheduled sources;
        // an unused master must not constrain the audible monitoring path.
        if (n.timelineShift == INT64_MAX) {
            n.timelineShift = n.latIn;
            inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto&) {
                n.timelineShift =
                    std::max(n.timelineShift, p.nodes[from].timelineShift + tap - before);
            });
        }
        assert(n.timelineShift >= n.latIn);
        inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto& line) {
            const auto delay = n.timelineShift + before - p.nodes[from].timelineShift - tap;
            assert(delay >= 0);
            line.init(delay);
        });
        for (std::size_t ei : n.in) {
            Edge& e = p.edges[ei];
            if (e.encode || e.rackSend) e.encoded.init(block);
            zeroed(e.auxTmp, e.auxLinks.empty() ? 0 : block);
            zeroed(e.linkGain, e.auxLinks.empty() ? 0 : block);
        }
    }
    // A route into a take the plan does not play holds no delay: it sends
    // nothing, and its edge only orders the nodes.
    for (ModEdge& me : p.modEdges)
        if (me.unplayed) me.delay.init(0);
    // A key route from one output master into another's path can pull the
    // first one earlier than the others.
    for (const OutputTap& o : p.outputs) {
        const Node& m = p.nodes[o.node];
        if (const auto early = p.outputLatency - m.timelineShift - m.latChain; early > 0)
            p.warnings.push_back(m.id.str() + " reaches the device " + std::to_string(early) +
                                 " samples early: a key route from it feeds another master's "
                                 "path");
    }
}

// A stage's envelopes where they act: a parameter's at its input, the wet level and bypass at its
// output.
void alignStage(Stage& st) {
    for (ParamLane& ln : st.lanes)
        if (!ln.clipTime) ln.curve.shift(st.inputLatency);
    st.levels.eachCurve([&](Automation& a) { a.shift(st.inputLatency + st.latency); });
}

// Automation lines up with the signal where it is applied: the fader sees
// the track's input and chain latency, a route's gain its target's input.
void alignAutomation(Plan& p) {
    p.latest = p.outputLatency;
    for (Node& n : p.nodes) {
        const std::int64_t at = n.timelineShift + n.latChain;
        // Items play at the input on channels, after the chain on masters.
        n.itemShift = n.postItems ? at : n.timelineShift;
        n.eachCurve([&](Automation& a) { a.shift(at); });
        n.vcas.shift(at);
        p.latest = std::max(p.latest, at);
        for (std::size_t ei : n.in) {
            Edge& e = p.edges[ei];
            e.late = n.timelineShift +
                     (e.stage >= 0 ? n.chain[static_cast<std::size_t>(e.stage)].before : 0);
            // A rack send's controls act at the rack, on its Out (ADR-0062).
            auto shift = e.rackSend ? p.nodes[e.from].timelineShift + e.rackLatency
                         : e.encode
                             ? (p.nodes[e.from].timelineShift + tapOffset(p.nodes[e.from], e.tap))
                             : n.timelineShift;
            if (e.stage >= 0) shift += n.chain[static_cast<std::size_t>(e.stage)].before;
            e.eachCurve([&](Automation& a) { a.shift(shift); });
            e.vcas.shift(shift);
        }
        // A plugin's parameters: its input is the track's, delayed by the
        // stages before it.
        for (Stage& st : n.chain) {
            st.inputLatency = n.timelineShift + st.before;
            alignStage(st);
        }
        // A take chain's output lines up with the track's input; its stages
        // run its latency ahead of it.
        for (TakeChain& tc : n.takeChains) {
            // (A clip chain's are from the clip's start, as heard.)
            if (!tc.clipChain)
                for (Automation* a : {&tc.volume, &tc.pan, &tc.mute}) a->shift(n.itemShift);
            const std::int64_t ahead = n.inputShift(tc);
            const std::int64_t reads = tc.clipChain ? n.launchLead : -ahead;
            p.loopReach = std::max(p.loopReach, reads);
            for (Stage& st : tc.chain) {
                st.inputLatency = ahead + st.before;
                alignStage(st);
            }
        }
    }
}

// The part of an item, which starts at `start`, that a recording replaces.
void silence(const Plan& p, Id item, std::int64_t start, ItemLevel& level) {
    if (p.silenced.cuts(item))
        level.silent = SilentSpan::between(double(p.silenced.from - start),
                                           double(p.silenced.to - start), p.rate);
}

// Take chains: the item's span, gain, pan and fades (applied after the chain).
void prepareTakeSpans(Plan& p, const Session& s) {
    for (Node& n : p.nodes)
        for (TakeChain& tc : n.takeChains) {
            if (tc.clipChain) continue;  // compileClipPlayers: the clip's gain and pan
            const model::Item& it = *s.items.find(tc.item);
            const model::Take& take = *s.takes.find(tc.take);
            const model::ItemSpan span = model::itemSpan(s, it);
            const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
            tc.start = time::samplesAt(span.startSec, p.rate) - origin + n.itemShift;
            tc.end = time::samplesAt(span.endSec, p.rate) - origin + n.itemShift;
            tc.level = levelOf(it.gainDb, take, it.fadeIn, it.fadeOut, p.rate);
            silence(p, tc.item, tc.start - n.itemShift, tc.level);
            // The chain is entered before what it plays comes to the item, by its latency. What its
            // curves do there is not to be heard in where the item starts.
            for (Stage& st : tc.chain)
                st.levels.eachCurve([&](Automation& a) { a.begins = tc.start - n.itemShift; });
        }
}

// The print that `node` plays: from the prepared set, or opened here for a plan without one.
Result<std::shared_ptr<const SourceAudio>> printOf(const Plan& p, const Session& s,
                                                   const Node& node) {
    const Id id = node.freeze->source;
    const auto* source = s.media.find(id);
    const auto name = node.id.str() + ": its frozen audio ";
    const auto fail = [&](const char* why) {
        return Error("freeze.media_missing", name + why, "/track",
                     "restore the frozen media or use track.unfreeze");
    };
    const auto unread = [&](Error why) {
        why.message = name + "can't be read: " + why.message;
        return why;
    };
    if (!source) return fail("is not in the project");
    std::shared_ptr<const SourceAudio> audio;
    if (const auto& prepared = p.preparedSources; prepared && prepared->prints.contains(id)) {
        const PreparedSource& print = prepared->prints.at(id);
        if (print.error) return unread(*print.error);
        audio = print.data;
    } else if (prepared && prepared->pending) {
        return audio;
    } else {
        auto opened = p.media->open(mediaFile(s, *source, p.projectDir), p.rate, {}, source->hash);
        if (!opened) return unread(std::move(opened).error());
        audio = std::move(*opened);
    }
    const std::size_t channels = 2 + static_cast<std::size_t>(node.auxCount);
    if (audio->truncated() || (audio->channels() != channels && audio->channels() != 2 * channels))
        return fail("is cut short or has other channels");
    return audio;
}

// Audio items and events share the track input's solved timeline shift.
Status prepareItemAudio(Plan& p, const Session& s, const SessionIndex& index) {
    for (Node& n : p.nodes) {
        if (n.freeze) {
            auto print = printOf(p, s, n);
            // A render lacks nothing without saying so. Playback goes on without it, as it does
            // without an item's file.
            if (!print && p.diskMiss == Miss::Wait) return print.error();
            if (print)
                n.frozenAudio = std::move(*print);
            else
                p.warnings.push_back(print.error().message);
            if (const auto lack = model::frozenWithoutTap(s, n.id)) p.warnings.push_back(*lack);
            continue;
        }
        if (n.dropItems) continue;
        for (const Id id : index.items(n.id)) {
            const model::Item& it = *s.items.find(id);
            if (it.mute || !it.activeTake) continue;
            const model::Take* take = s.takes.find(*it.activeTake);
            if (!take || !take->source || take->source->kind != Kind::Media) continue;
            const model::MediaSource* src = s.media.find(*take->source);
            if (!src) continue;
            // The take's playback variant: resample
            // (varispeed, the pitch follows the rate) or a pitch-preserving
            // stretch. Built and kept once per combination (playrate.md).
            const MediaVariant variant = variantOf(*take);
            const auto& prepared = p.preparedSources;
            const auto found = prepared ? prepared->takes.find(*it.activeTake)
                                        : std::map<Id, PreparedSource>::const_iterator{};
            if (!prepared || found == prepared->takes.end() || !found->second.data) {
                if (prepared && prepared->pending) continue;
                p.warnings.push_back(
                    id.str() + ": " +
                    (prepared && found != prepared->takes.end() && found->second.error
                         ? found->second.error->message
                         : "source audio is not prepared"));
                continue;
            }
            const auto& data = found->second;
            // A resample cannot shift the pitch on its own; the stretch mode
            // can (the pitch follows the rate instead without one).
            if (!variant.stretch() && take->preservePitch && take->pitch != 0.0)
                p.warnings.push_back(id.str() + ": pitch " + std::to_string(take->pitch) +
                                     " st needs pitch_mode \"signalsmith\"; it is ignored and "
                                     "the take is resampled");
            if (!take->stretchMarkers.empty() && !data.itemLocal)
                p.warnings.push_back(id.str() +
                                     ": unsupported or invalid warp; scalar playback is active");
            const model::ItemSpan span = model::itemSpan(s, it);
            const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
            Clip c;
            c.item = id;
            c.take = *it.activeTake;
            c.deviceShift = n.itemShift;
            c.data = data.data;
            c.start = time::samplesAt(span.startSec, p.rate) - origin + n.itemShift;
            c.length =
                time::samplesAt(span.endSec, p.rate) - time::samplesAt(span.startSec, p.rate);
            // The item's source offset is in source seconds; the variant is
            // read one frame per timeline sample, so `speed()` source seconds
            // pass per timeline second.
            c.offset =
                data.itemLocal ? data.first : detail::firstFrame(*take, span.startSec, p.rate);
            c.loop = it.loop && !data.itemLocal;  // else the passes are in it
            c.seams = data.seams;
            c.end = data.end;
            if (const auto speed = recordedSpeed(s, *take)) {
                p.recordedSpeeds.push_back(*speed);
                if (p.rateEnabled && !p.rateGlides && !p.syncRate && !p.rateEnvelope.active() &&
                    undone(*speed, p.masterPlayrate.rate)) {
                    p.readsRecorded = true;
                    const double once = 1 / p.masterPlayrate.rate;
                    const double late =
                        static_cast<double>(time::samplesAt(span.startSec, p.rate)) -
                        span.startSec * p.rate;  // as detail::firstFrame
                    const double ends =
                        (take->startOffset + (span.endSec - span.startSec) * once) * p.rate;
                    c.recorded = {
                        data.recorded,
                        take->startOffset * p.rate + late * once,
                        once,
                        !it.loop && data.recorded &&
                            ends < static_cast<double>(data.recorded->frames()) + 1 - 1e-6,
                        data.recordedSeams,
                        data.recordedFrom,
                        data.recordedTo,
                        data.recordedBegins,
                        data.recordedEnds};
                    // As long as in the audio that is read at any other rate.
                    if (c.loop) {
                        c.recorded.pass = static_cast<double>(c.data->frames());
                        c.recorded.into = static_cast<double>(c.offset);
                    } else if (it.loop) {
                        c.recorded.pass = model::sourceSeconds(s, *take) / *speed * p.rate;
                        c.recorded.into = c.recorded.offset / *speed;
                    }
                }
            }
            c.mode = take->channelMode;
            c.level = levelOf(it.gainDb, *take, it.fadeIn, it.fadeOut, p.rate);
            if (p.rateEnabled) {
                std::tie(c.fromStart, c.toEnd) = detail::SplicedTakes::playsEnds(
                    s, *take, it.loop, detail::firstFrame(*take, span.startSec, p.rate), c.length,
                    p.rate);
                c.fadesIn = c.level.fadeIn > 0;
                c.fadesOut = c.level.fadeOut > 0;
                c.gainDb = it.gainDb + take->gainDb;
            }
            silence(p, id, c.start - n.itemShift, c.level);
            for (std::size_t k = 0; k < n.takeChains.size(); ++k) {
                if (n.takeChains[k].item != id) continue;
                // Through its take chain: the raw source; gain, pan and fades after it.
                c.takeChain = static_cast<int>(k);
                c.level = {};
                n.takeChains[k].clip = static_cast<int>(n.clips.size());
            }
            for (const PreparedSource::Printed& part : data.printed) {
                if (!p.rateEnabled) break;
                Clip& was = n.beside.emplace_back();
                was.printed = true;
                was.item = id;
                was.take = part.source;
                was.deviceShift = c.deviceShift;
                was.data = part.data;
                was.start = c.start + part.begin;
                was.length = part.length;
                was.offset = part.first;
                was.end = part.end;
                was.loop = part.loop;
                was.seams = part.seams;
                was.fromStart = part.fromStart;
                was.toEnd = part.toEnd;
                was.fadesIn = part.fadesIn;
                was.fadesOut = part.fadesOut;
                was.gainDb = it.gainDb + take->gainDb + part.gainDb;
            }
            n.clips.push_back(std::move(c));
        }
    }
    auto& speeds = p.recordedSpeeds;
    std::sort(speeds.begin(), speeds.end());
    speeds.erase(std::unique(speeds.begin(), speeds.end()), speeds.end());
    if (p.preparedSources)
        for (const auto& [file, error] : p.preparedSources->unheard)
            p.warnings.push_back(file.str() + ": " + error.message +
                                 "; what was recorded with it is stretched without it");
    return okStatus();
}

// The node graph for the worker pool: a node waits for its edges' sources.
// The executors' shares follow, and the frontier's edges.
void buildGraphs(Plan& p, const std::vector<const host::Instance*>& restartingNow) {
    const std::size_t block = p.block;
    std::vector<std::vector<std::uint32_t>> deps(p.nodes.size());
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        for (std::size_t e : p.nodes[i].in)
            deps[i].push_back(static_cast<std::uint32_t>(p.edges[e].from));
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        for (std::size_t me : p.nodes[i].modIn) {
            assert(p.nodes[p.modEdges[me].from].live == p.nodes[i].live);
            deps[i].push_back(static_cast<std::uint32_t>(p.modEdges[me].from));
        }
    p.graph = std::make_unique<TaskGraph>();
    p.graph->build(deps);
    // The executors' shares (ADR-0014). Live propagates downstream, so a
    // renderer node never depends on a live one.
    std::vector<std::uint32_t> task(p.nodes.size(), 0);
    // As p.instances: an inactive, quarantined or restarting instance runs on neither.
    auto runs = [&](const host::Instance* in) { return instanceRunnable(in, restartingNow); };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        (p.nodes[i].live ? p.liveNodes : p.rendererNodes).push_back(i);
        task[i] = static_cast<std::uint32_t>(
            (p.nodes[i].live ? p.liveNodes : p.rendererNodes).size() - 1);
        forEachStage(p.nodes[i], [&](const Stage& st) {
            if (runs(st.instance))
                (p.nodes[i].live ? p.liveInstances : p.rendererInstances).push_back(st.instance);
        });
        if (p.nodes[i].heard)
            for (const auto* chain :
                 {&p.nodes[i].inputChain, &p.nodes[i].chain, &p.nodes[i].rackStages})
                for (const Stage& st : *chain)
                    if (st.instance && runs(st.instance)) p.heardInstances.push_back(st.instance);
        if (const auto& rack = p.nodes[i].rack)
            for (auto* in : rack->instances)
                (p.nodes[i].live ? p.liveModules : p.rendererModules).push_back(in);
    }
    std::vector<std::vector<std::uint32_t>> rdeps;
    for (std::size_t i : p.rendererNodes) {
        rdeps.emplace_back();
        for (std::uint32_t d : deps[i]) rdeps.back().push_back(task[d]);
    }
    p.rendererGraph = std::make_unique<TaskGraph>();
    p.rendererGraph->build(rdeps);
    std::vector<std::vector<std::uint32_t>> ldeps;
    for (std::size_t i : p.liveNodes) {
        ldeps.emplace_back();
        for (std::uint32_t d : deps[i])
            if (p.nodes[d].live) ldeps.back().push_back(task[d]);
    }
    p.liveGraph = std::make_unique<TaskGraph>();
    p.liveGraph->build(ldeps);
    // The live pool's Auto weights (LiveDemand) for the tasks its helpers
    // share, [0, serialFrom): one for each stage and rack module, and
    // kInstrument more for each runnable instrument, whose voices cost far
    // more than an effect (an instrument strip with two inserts weighs 32
    // with its task, so about five seed a helper before any measurement);
    // and how many of those tasks have a runnable isolated (bridged)
    // plug-in. `nodes` maps a task to its node (nullptr: the task is the
    // node). The callback runs p.graph without the renderer, p.liveGraph
    // with it; the renderer's pool ignores them.
    auto weigh = [&](TaskGraph& g, const std::vector<std::size_t>* nodes) {
        constexpr std::uint64_t kInstrument = 28;
        const std::uint32_t end = std::min(g.serialFrom, g.size());
        std::uint64_t weight = 0;
        g.prefixBridged = 0;
        for (std::uint32_t t = 0; t < end; ++t) {
            const Node& n = p.nodes[nodes ? (*nodes)[t] : t];
            bool bridged = false;
            forEachStage(n, [&](const Stage& st) {
                const bool runnable = st.instance && runs(st.instance);
                weight += 1 + (runnable && st.instrument ? kInstrument : 0);
                bridged = bridged || (runnable && st.instance->isolated());
            });
            if (n.rack) weight += n.rack->instances.size();
            if (bridged) ++g.prefixBridged;
        }
        g.prefixWeight = static_cast<std::uint32_t>(std::min<std::uint64_t>(weight, UINT32_MAX));
    };
    weigh(*p.graph, nullptr);
    weigh(*p.liveGraph, &p.liveNodes);
    for (auto* list : {&p.rendererInstances, &p.liveInstances, &p.heardInstances}) {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }
    for (auto* list : {&p.rendererModules, &p.liveModules}) std::sort(list->begin(), list->end());
    for (std::size_t i : p.liveNodes)
        for (std::size_t e : p.nodes[i].in)
            if (!p.nodes[p.edges[e].from].live) {
                p.edges[e].frontier = true;
                p.edges[e].ring = p.frontier.size();
                p.edges[e].frontierBuf.init(block);
                p.frontier.push_back(e);
            }
}

// The master playrate's clocks (rate-enabled plans): the margins its
// timelines keep, and every lane and clip reading them.
Status prepareRate(Plan& p) {
    std::vector<RatePoint> points;
    for (const auto& pt : p.rateEnvelope.points())
        points.push_back({double(pt.sample), pt.value, pt.shape, pt.tension});
    // Timeline items read through stretch converters (the pitch preserved),
    // as launched audio does: Plan::rateStretch, which a plan compiled at 1.0
    // keeps from a glide still under way (Engine::Impl::loadNow).
    const bool preserve = p.rateStretch;
    p.rateDeviceMargin = p.outputLatency + p.rateBackendLatency;
    for (const auto& node : p.nodes) {
        p.rateDeviceMargin = std::max(p.rateDeviceMargin, node.timelineShift + node.latChain);
        p.rateSourceBehind =
            std::max(p.rateSourceBehind, node.hasItems() ? node.itemShift : node.timelineShift);
        for (const auto& take : node.takeChains) {
            p.rateDeviceMargin = std::max(p.rateDeviceMargin, take.latency + node.itemShift);
            p.rateSourceAhead = std::max(p.rateSourceAhead, take.latency - node.itemShift);
            p.rateSourceBehind = std::max(p.rateSourceBehind, node.itemShift - take.latency);
        }
        forEachStage(node, [&](const Stage& stage) {
            p.rateDeviceMargin = std::max(p.rateDeviceMargin, std::abs(stage.inputLatency));
        });
    }
    // Keep four seconds of additional past/future headroom even in a
    // zero-latency graph, so inserting ordinary latent FX can inherit the
    // existing trajectory. Larger jumps use a prepared seek instead.
    const auto capacity = static_cast<std::size_t>(
        2 * (2 * p.rateDeviceMargin + p.block + static_cast<std::int64_t>(p.rate * 4.5) + 256));
    if (capacity > (1u << 24))
        return Error("playrate.budget", "the plug-ins' latency is too long for a changed playrate",
                     {}, "reduce plugin latency or render high-latency chains to audio");
    for (auto& timeline : p.timelines)
        timeline =
            std::make_unique<PlayrateTimeline>(capacity, p.masterPlayrate.rate, points,
                                               double(time::samplesAt(p.startSeconds, p.rate)));
    for (auto& node : p.nodes) {
        joinItems(node, preserve);
        // Use the actual readers. A tape or MIDI-only plan needs no extra
        // lead, and a launch may prime its switch from launchWarm ahead.
        for (auto& clip : node.clips) {
            if (clip.reader != &clip) continue;
            clip.rateState = std::make_unique<RateClipState>(clip.data->channels(), p.rate,
                                                             preserve && !clip.recorded.audio);
            clip.rateState->recorded = clip.recorded;
            if (auto& reader = clip.rateState->stretch)
                p.rateHorizon = std::max<std::int64_t>(p.rateHorizon, reader->lookahead());
        }
        if (node.launchWarm > 0) {
            const auto& reader = node.launchReaders[0].state->stretch;
            p.rateHorizon = std::max(p.rateHorizon, node.launchWarm + reader->lookahead());
        }
    }
    p.rateCrossHorizon = p.rateHorizon;
    return okStatus();
}

// The clock every curve is read by: its executor's timeline, or without a playrate its loop passes.
void giveCurvesTheirClock(Plan& p) {
    const auto clock = [&](bool live) {
        return [timeline = p.rateEnabled ? p.timelines[live ? 1 : 0].get() : nullptr,
                fold = p.rateEnabled ? nullptr : &p.fold(live)](Automation& a) {
            a.timeline = timeline;
            a.fold = fold;
        };
    };
    for (auto& node : p.nodes) {
        const auto give = clock(node.live);
        node.eachCurve(give);
        node.vcas.eachCurve(give);
        if (node.rack)
            for (auto& knob : node.rack->curves) give(knob->curve);
        // A clip-time lane and a clip chain's take envelopes read the clip
        // position, their only clock.
        forEachStage(node, [&](Stage& st) {
            st.rateLive = node.live;
            for (auto& lane : st.lanes)
                if (!lane.clipTime) give(lane.curve);
            st.levels.eachCurve(give);
        });
        for (auto& take : node.takeChains)
            if (!take.clipChain)
                for (Automation* lane : {&take.volume, &take.pan, &take.mute}) give(*lane);
    }
    for (auto& edge : p.edges) {
        // Source-owned send envelopes use the source's executor clock;
        // unencoded key edges use their target's (same trajectory).
        const bool own = edge.encode || edge.rackSend;
        const auto give = clock(p.nodes[own || p.rateEnabled ? edge.from : edge.to].live);
        edge.eachCurve(give);
        edge.vcas.eachCurve(give);
    }
}

// Plan::passShifts, once the latencies are laid out.
void collectPassShifts(Plan& p) {
    std::vector<std::int64_t> shifts{0};  // the transport itself
    for (const Node& n : p.nodes) {
        shifts.insert(shifts.end(), {n.timelineShift, n.itemShift});
        if (n.frozenAudio) shifts.push_back(n.timelineShift + n.latChain);
        for (const TakeChain& tc : n.takeChains) shifts.push_back(n.inputShift(tc));
        forEachStage(n, [&](const Stage& st) { shifts.push_back(st.inputLatency); });
    }
    std::sort(shifts.begin(), shifts.end());
    shifts.erase(std::unique(shifts.begin(), shifts.end()), shifts.end());
    p.passShifts = std::move(shifts);
}

// Wet and bypass slots (ADR-0060), once every stage list is final.
void fillStageSlots(Plan& p) {
    MixSlots& mix = *p.mix;
    mix.stageFx.clear();
    for (Node& n : p.nodes) {
        n.stageSlot = static_cast<std::uint32_t>(mix.stageFx.size());
        forEachStage(n, [&](const Stage& st) { mix.stageFx.push_back(st.fx); });
    }
    // Lane holds (ADR-0061): none until a write pass publishes them.
    mix.laneEnvelopes.clear();
    for (Node& n : p.nodes)
        forEachStage(n, [&](Stage& st) {
            st.laneSlot = static_cast<std::uint32_t>(mix.laneEnvelopes.size());
            for (const ParamLane& ln : st.lanes) mix.laneEnvelopes.push_back(ln.envelope);
        });
    mix.knobEnvelopes.clear();
    for (Node& n : p.nodes)
        if (n.rack)
            for (const auto& curve : n.rack->curves) {
                curve->slot = static_cast<std::uint32_t>(mix.knobEnvelopes.size());
                mix.knobEnvelopes.push_back(curve->envelope);
            }
    for (auto& bank : mix.banks) {
        bank.stages.assign(mix.stageFx.size(), {});
        bank.lanes.assign(mix.laneEnvelopes.size(), {});
        bank.knobs.assign(mix.knobEnvelopes.size(), {});
    }
    MixSlots::Bank& bank = mix.current();
    for (const Node& n : p.nodes) {
        std::size_t k = n.stageSlot;
        forEachStage(n, [&](const Stage& st) {
            bank.stages[k].wet = st.wet;
            bank.stages[k].bypass = st.bypass;
            ++k;
            for (std::size_t j = 0; j < st.lanes.size(); ++j) {
                bank.lanes[st.laneSlot + j].held = st.lanes[j].held;
                bank.lanes[st.laneSlot + j].releaseGen = 0;
            }
        });
    }
}
}  // namespace

// Activates instances, measures latencies, sizes buffers and delays.
Status prepare(Plan& p, const Session& s) {
    // Buffers come from retired plans where the engine keeps a pool, each cleared as a new one
    // would be.
    BufferPool::Scope buffers(p.buffers);
    if (!p.preparedSources && p.media) {
        auto prepared = p.media->prepareSources(s, p.projectDir, p.rate);
        if (!prepared) return prepared.error();
        p.preparedSources = *prepared;
    }
    SUPPLE_TRY(prepareStages(p, s));
    prepareLanes(p, s);
    // Inactive, quarantined, or waiting for a restart it asked for: no
    // executor runs it (the executors stop it on adopting this plan), so
    // deactivation or restart can happen on the main thread.
    const std::vector<const host::Instance*> restartingNow =
        p.pool ? p.pool->restartingInstances() : std::vector<const host::Instance*>{};
    std::erase_if(p.instances, [&](auto* in) { return !instanceRunnable(in, restartingNow); });
    for (Node& node : p.nodes)
        forEachStage(node, [&](Stage& st) {
            st.takenOut = st.instance && !instanceRunnable(st.instance, restartingNow);
        });
    solveLatencies(p);
    alignAutomation(p);
    prepareTakeSpans(p, s);
    const SessionIndex index(s, p.silenced);
    SUPPLE_TRY(prepareItemAudio(p, s, index));
    prepareEvents(p, s, index);
    prepareNoteSources(p, s);
    SUPPLE_TRY(prepareRackMidi(p));
    for (Node& node : p.nodes) {
        node.sounding.resize(node.clips.size() + node.takeChains.size());
        std::size_t maxStageEvents = 0;
        forEachStage(node, [&](Stage& st) {
            st.sourceIds.reserve(st.blockEvents.capacity());
            if (!st.turns.notes.empty() && node.midiBusOn)
                st.turns.bus.reserve(st.blockEvents.capacity());
            maxStageEvents = std::max(maxStageEvents, st.blockEvents.capacity());
        });
        if (maxStageEvents > kEventSortInlineLimit) {
            const std::size_t target = std::min(maxStageEvents, kMaxEventSortScratch);
            if (node.midiSortScratch.capacity() < target) node.midiSortScratch.reserve(target);
        }
    }
    buildGraphs(p, restartingNow);
    if (p.rateEnabled) SUPPLE_TRY(prepareRate(p));
    giveCurvesTheirClock(p);
    collectPassShifts(p);
    fillStageSlots(p);
    prepareStreams(p);
    return okStatus();
}

}  // namespace supple::engine::detail

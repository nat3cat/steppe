// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/sandbox/render.h"

#include <algorithm>
#include <cmath>
#include <thread>

#include "supple/base/rt.h"
#include "supple/base/thread.h"
#include "supple/dsp/dsp.h"

namespace supple::sandbox {

host::Transport transportAt(const RenderSettings& s, std::int64_t sample) {
    host::Transport t;
    t.playing = true;
    t.tempo = s.tempo;
    t.numerator = s.numerator;
    t.denominator = s.denominator;
    t.seconds = static_cast<double>(sample) / s.sampleRate;
    t.beat = t.seconds * s.tempo / 60.0;
    const double beatsPerBar = s.numerator * 4.0 / s.denominator;
    t.bar = static_cast<std::int32_t>(std::floor(t.beat / beatsPerBar + 1e-12));
    t.barStartBeat = t.bar * beatsPerBar;
    return t;
}

namespace {

// ~11.6 minutes at 48 kHz; 256 MiB of stereo float output.
constexpr std::int64_t kMaxRenderFrames = std::int64_t(1) << 25;

struct Stage {
    host::Instance* instance = nullptr;
    std::vector<float> left, right;  // output buffers (blockSize)
    float* out[2] = {nullptr, nullptr};
    std::vector<host::Event> blockEvents;  // capacity = all events for this target
    std::vector<host::OutputEvent> outStorage;
    host::OutputEvents outEvents;
    // Without an output it only listens: what it hears goes on, kept here for as long as its
    // latency.
    bool listens = false;
    std::vector<float> late[2];
    std::size_t lateAt = 0;
};

// A listening stage's output for the block: its input, delayed.
void passOn(Stage& st, const float* const* in, std::uint32_t n) SUPPLE_RT {
    for (std::uint32_t i = 0; i < n; ++i) {
        for (std::size_t c = 0; c < 2; ++c) {
            st.out[c][i] = in[c][i];
            if (!st.late[c].empty()) std::swap(st.out[c][i], st.late[c][st.lateAt]);
        }
        if (!st.late[0].empty() && ++st.lateAt == st.late[0].size()) st.lateAt = 0;
    }
}

struct Job {
    const RenderSettings* settings = nullptr;
    const RenderRequest* request = nullptr;
    std::vector<TimedEvent> events;  // sorted
    std::vector<Stage> stages;
    std::vector<float> zeroL, zeroR, inL, inR;
    const float* inPtr[2] = {nullptr, nullptr};
    std::vector<float> keyL, keyR;
    const float* keyPtr[2] = {nullptr, nullptr};
    std::vector<float> outL, outR;  // sized to the maximum render length
    std::int64_t length = 0, latency = 0, maxTotal = 0, rendered = 0;
    std::int64_t tailEnd = -1;          // musical end + the chain's reported tail, or -1 (unknown)
    bool tailsReported = false;         // every stage reports its tail (clap.tail)
    std::vector<ReportedValue> meters;  // sized before the render
    bool heardAfter = false;            // more than silence came after the musical end
    std::int64_t silenceHold = 0;
    double silenceLinear = 0;
    bool capped = false, error = false, startFailed = false;
};

// The block loop: runs on the render (audio) thread and must not allocate,
// lock or block. Verified under RealtimeSanitizer by the sandbox tests.
void renderLoop(Job& j) SUPPLE_RT {
    const RenderSettings& s = *j.settings;
    const audio::AudioData* input = j.request->input;
    const std::int64_t inputFrames = input ? static_cast<std::int64_t>(input->frames()) : 0;
    const audio::AudioData* key = j.request->sidechain;
    const std::int64_t keyFrames = key ? static_cast<std::int64_t>(key->frames()) : 0;
    const std::int64_t musicalEnd = j.length + j.latency;
    std::size_t next = 0;
    std::int64_t pos = 0, silentRun = 0;
    // A plug-in's tail can change as it processes (a delay learns the tempo
    // from the transport, parameter changes are adopted on the audio thread):
    // re-read it after every block, so the end follows what it reports now.
    const auto updateTail = [&] {
        if (!j.tailsReported) return;
        std::int64_t tail = 0;
        for (const auto& st : j.stages) {
            const std::uint32_t t = st.instance->tail();
            if (t == UINT32_MAX) {
                j.tailEnd = -1;
                return;
            }
            tail += t;
        }
        j.tailEnd = musicalEnd + tail;
    };
    const auto endNow = [&] {
        return j.tailEnd >= 0 ? std::min(j.maxTotal, j.tailEnd) : j.maxTotal;
    };
    while (pos < endNow()) {
        // Each block runs as an engine node does (ADR-0012), so a chain renders
        // here as it does in a session.
        dsp::DenormalGuard denormals;
        // A block ends where the music does: a meter tells of its whole block.
        const std::int64_t end = pos < musicalEnd ? std::min(endNow(), musicalEnd) : endNow();
        const auto n = static_cast<std::uint32_t>(std::min<std::int64_t>(s.blockSize, end - pos));
        // Chain input for this block.
        const bool haveInput = input && pos < inputFrames;
        if (haveInput) {
            const auto avail =
                static_cast<std::uint32_t>(std::min<std::int64_t>(n, inputFrames - pos));
            const std::size_t lc = 0, rc = input->channelCount() > 1 ? 1 : 0;
            for (std::uint32_t i = 0; i < n; ++i) {
                j.inL[i] =
                    i < avail ? input->channels[lc][static_cast<std::size_t>(pos) + i] : 0.0f;
                j.inR[i] =
                    i < avail ? input->channels[rc][static_cast<std::size_t>(pos) + i] : 0.0f;
            }
            j.inPtr[0] = j.inL.data();
            j.inPtr[1] = j.inR.data();
        } else {
            j.inPtr[0] = j.zeroL.data();
            j.inPtr[1] = j.zeroR.data();
        }
        // Copy the first stage's key, with silence beyond its own input length.
        if (key) {
            const std::size_t rc = key->channelCount() > 1 ? 1 : 0;
            for (std::uint32_t i = 0; i < n; ++i) {
                const auto at = static_cast<std::size_t>(pos + i);
                j.keyL[i] = pos + i < keyFrames ? key->channels[0][at] : 0.0f;
                j.keyR[i] = pos + i < keyFrames ? key->channels[rc][at] : 0.0f;
            }
        }
        // Route this block's events to their targets.
        for (auto& st : j.stages) st.blockEvents.clear();
        while (next < j.events.size() && j.events[next].sample < pos + n) {
            const TimedEvent& te = j.events[next++];
            if (te.target >= j.stages.size()) continue;
            host::Event e = te.event;
            e.time = static_cast<std::uint32_t>(std::max<std::int64_t>(0, te.sample - pos));
            j.stages[te.target].blockEvents.push_back(e);  // within reserved capacity
        }
        const host::Transport transport = transportAt(s, pos);
        const float* const* chainIn = j.inPtr;
        for (std::size_t index = 0; index < j.stages.size(); ++index) {
            Stage& st = j.stages[index];
            host::ProcessBlock b;
            b.inputs = st.instance->audioInputChannels() ? chainIn : nullptr;
            b.inputChannels = st.instance->audioInputChannels() ? 2 : 0;
            b.outputs = st.listens ? nullptr : st.out;
            b.outputChannels = st.listens ? 0 : 2;
            if (key && &st == &j.stages.front()) {
                b.sidechain = j.keyPtr;
                b.sidechainChannels = 2;
            }
            b.frames = n;
            b.events = st.blockEvents;
            b.transport = &transport;
            b.steadyTime = pos;
            st.outEvents.clear();
            if (!st.instance->process(b, &st.outEvents)) {
                j.error = true;
                j.rendered = pos;
                return;
            }
            if (st.listens) passOn(st, chainIn, n);
            // Meters as they stand at the musical end; the tail leaves them.
            if (pos < musicalEnd)
                for (std::size_t e = 0; e < st.outEvents.count; ++e) {
                    const host::OutputEvent& out = st.outEvents.storage[e];
                    if (out.kind != host::OutputEvent::Kind::ParamValue) continue;
                    for (ReportedValue& m : j.meters)
                        if (m.stage == index && m.paramId == out.paramId) m.value = out.value;
                }
            chainIn = st.out;
        }
        // Collect the chain output; watch for the silent tail.
        float blockPeak = 0.0f;
        for (std::uint32_t i = 0; i < n; ++i) {
            if (!std::isfinite(chainIn[0][i]) || !std::isfinite(chainIn[1][i])) {
                j.error = true;
                j.rendered = pos + i;
                return;
            }
            const auto at = static_cast<std::size_t>(pos) + i;
            j.outL[at] = chainIn[0][i];
            j.outR[at] = chainIn[1][i];
            if (pos + i >= musicalEnd)
                blockPeak =
                    std::max({blockPeak, std::fabs(chainIn[0][i]), std::fabs(chainIn[1][i])});
        }
        const std::int64_t blockStart = pos;
        pos += n;
        updateTail();
        if (pos > musicalEnd) {
            // Only the samples past the musical end count toward the silent hold.
            const std::int64_t beyond = pos - std::max(blockStart, musicalEnd);
            const bool silent = static_cast<double>(blockPeak) < j.silenceLinear;
            silentRun = silent ? silentRun + beyond : 0;
            j.heardAfter = j.heardAfter || !silent;
            if (silentRun >= j.silenceHold) break;
        }
    }
    j.capped = pos >= j.maxTotal && j.maxTotal > j.length + j.latency &&
               !(j.tailEnd >= 0 && j.tailEnd <= j.maxTotal);
    // An endless tail is also what a plug-in reports that cannot tell. If
    // nothing came of it, the wait for silence isn't part of the result.
    const bool unsure = j.tailsReported && j.tailEnd < 0;
    j.rendered = unsure && !j.heardAfter ? std::min(pos, musicalEnd) : pos;
}

}  // namespace

Result<RenderResult> render(std::span<host::Instance* const> chain, const RenderSettings& settings,
                            const RenderRequest& request) {
    if (chain.empty())
        return Error("render.empty_chain", "nothing to render through", {}, "load a plugin first");
    if (!(settings.sampleRate >= 8000 && settings.sampleRate <= 384000))
        return Error("render.sample_rate", "sample rate out of range", {}, "use 8000 .. 384000 Hz");
    if (settings.blockSize < 1 || settings.blockSize > 8192)
        return Error("render.block_size", "block size out of range", {}, "use 1 .. 8192 frames");
    if (!(settings.tempo >= 1 && settings.tempo <= 999) || settings.numerator < 1 ||
        settings.numerator > 64 || settings.denominator < 1 || settings.denominator > 64 ||
        (settings.denominator & (settings.denominator - 1)))
        return Error("render.transport", "tempo or time signature out of range", {},
                     "use tempo 1 .. 999 and a valid time signature");
    // The chain is stereo: a mono port meets it in the host, and a wider one gives and takes its
    // first two channels (ADR-0020).
    const auto validateLayout = [](const host::Instance& in, std::size_t i) -> Status {
        if (in.audioOutputChannels() == 0 && in.audioInputChannels() == 0)
            return Error("render.layout", in.info().name + " has no main audio ports", {},
                         "there is nothing of it to hear: render the plug-in it plays or controls");
        if (i > 0 && in.audioInputChannels() == 0)
            return Error("render.layout",
                         in.info().name + " cannot follow another plugin (no audio input)", {},
                         "instruments go first in the chain");
        return okStatus();
    };
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (!chain[i] || chain[i]->processing() ||
            std::find(chain.begin(), chain.begin() + static_cast<std::ptrdiff_t>(i), chain[i]) !=
                chain.begin() + static_cast<std::ptrdiff_t>(i))
            return Error("render.chain", "chain contains a null, processing or repeated instance");
        SUPPLE_TRY(validateLayout(*chain[i], i));
    }
    if (!(settings.tailLimitSeconds >= 0 && settings.tailLimitSeconds <= 600))
        return Error("render.tail", "tail limit out of range", {}, "0 .. 600 seconds");
    if (!(settings.silenceHoldSeconds > 0 && settings.silenceHoldSeconds <= 60) ||
        !(settings.silenceDb <= 0 && settings.silenceDb >= -400))
        return Error("render.silence", "silence detection settings out of range", {},
                     "hold (0, 60] s, threshold -400 .. 0 dB");
    if (request.lengthSamples < 0 || request.lengthSamples > kMaxRenderFrames)
        return Error("render.too_long", "render length out of range", {},
                     "at most " + std::to_string(kMaxRenderFrames) + " frames");
    for (std::size_t i = 0; i < request.events.size(); ++i) {
        const auto at = request.events[i].sample;
        if (at < 0 || at > kMaxRenderFrames)
            return Error("render.event_time",
                         "event " + std::to_string(i) + " is at sample " + std::to_string(at), {},
                         "events must lie in 0 .. " + std::to_string(kMaxRenderFrames));
    }
    if (request.input && request.input->frames() > static_cast<std::size_t>(kMaxRenderFrames))
        return Error("render.too_long", "input audio is too long", {},
                     "at most " + std::to_string(kMaxRenderFrames) + " frames");
    if (request.input && request.input->sampleRate != settings.sampleRate)
        return Error("render.input_rate",
                     "input audio is at " + std::to_string(request.input->sampleRate) + " Hz", {},
                     "resample it to the session rate first");
    if (request.input)
        for (const auto& channel : request.input->channels)
            if (channel.size() != request.input->frames())
                return Error("render.input_layout", "input channels have different lengths");
    if (const auto* key = request.sidechain) {
        if (!chain.front()->sidechainChannels())
            return Error("render.sidechain", "the first plugin has no sidechain input",
                         "/sidechain", "choose a plugin with a key input or omit sidechain");
        if (key->sampleRate != settings.sampleRate)
            return Error("render.input_rate", "sidechain rate differs from the render rate",
                         "/sidechain", "resample the key to the render rate first");
        if (key->channelCount() < 1 || key->channelCount() > 2)
            return Error("render.input_layout", "sidechain must be mono or stereo", "/sidechain",
                         "supply one or two channels");
        if (key->frames() > static_cast<std::size_t>(kMaxRenderFrames))
            return Error(
                "render.too_long", "sidechain audio is too long", "/sidechain",
                "shorten the key to at most " + std::to_string(kMaxRenderFrames) + " frames");
        for (const auto& channel : key->channels)
            if (channel.size() != key->frames())
                return Error("render.input_layout", "sidechain channels have different lengths",
                             "/sidechain", "supply channels of equal length");
    }

    // Main-thread preparation: (re)activate, service pending restarts.
    for (std::size_t i = 0; i < chain.size(); ++i) {
        host::Instance* in = chain[i];
        in->serviceMainThread();
        if (in == chain.front() && in->sidechainActive() != (request.sidechain != nullptr)) {
            if (in->active()) in->deactivate();
            SUPPLE_TRY(in->setSidechainActive(request.sidechain != nullptr));
        }
        if (in->active() &&
            (in->sampleRate() != settings.sampleRate || in->maxFrames() < settings.blockSize))
            in->deactivate();
        if (!in->active()) SUPPLE_TRY(in->activate(settings.sampleRate, 1, settings.blockSize));
        // VST3 may settle on a different layout during activation. Check the
        // negotiated buses before any audio starts, as the engine does.
        SUPPLE_TRY(validateLayout(*in, i));
    }

    Job j;
    j.settings = &settings;
    j.request = &request;
    j.events = request.events;
    std::stable_sort(j.events.begin(), j.events.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.sample < b.sample; });
    for (host::Instance* in : chain) j.latency += in->latency();
    j.length = request.lengthSamples > 0
                   ? request.lengthSamples
                   : (request.input ? static_cast<std::int64_t>(request.input->frames()) : 0);
    // An explicit length is authoritative (events past it land in the tail);
    // otherwise the render covers the input and every event.
    if (!j.events.empty() && request.lengthSamples <= 0)
        j.length = std::max(j.length, j.events.back().sample + 1);
    const auto tailMax =
        static_cast<std::int64_t>(std::llround(settings.tailLimitSeconds * settings.sampleRate));
    j.maxTotal = j.length + j.latency + std::max<std::int64_t>(0, tailMax);
    if (j.maxTotal > kMaxRenderFrames)
        return Error("render.too_long",
                     "the render would need " + std::to_string(j.maxTotal) + " frames", {},
                     "shorten the input or the tail limit (at most " +
                         std::to_string(kMaxRenderFrames) + " frames)");
    // When every stage reports its tail (clap.tail), the render may end when
    // the chain's total tail has elapsed; an infinite or unreported tail
    // leaves it to silence detection and the cap.
    j.tailsReported = std::all_of(chain.begin(), chain.end(),
                                  [](host::Instance* in) { return in->reportsTail(); });
    if (j.tailsReported) {
        std::int64_t tail = 0;
        for (host::Instance* in : chain) {
            if (in->tail() == UINT32_MAX) {
                tail = -1;
                break;
            }
            tail += in->tail();
        }
        if (tail >= 0) j.tailEnd = j.length + j.latency + tail;
    }
    j.silenceHold =
        std::max<std::int64_t>(1, std::llround(settings.silenceHoldSeconds * settings.sampleRate));
    j.silenceLinear = std::pow(10.0, settings.silenceDb / 20.0);
    const std::size_t block = settings.blockSize;
    j.zeroL.assign(block, 0.0f);
    j.zeroR.assign(block, 0.0f);
    j.inL.assign(block, 0.0f);
    j.inR.assign(block, 0.0f);
    if (request.sidechain) {
        j.keyL.assign(block, 0.0f);
        j.keyR.assign(block, 0.0f);
        j.keyPtr[0] = j.keyL.data();
        j.keyPtr[1] = j.keyR.data();
    }
    j.outL.assign(static_cast<std::size_t>(j.maxTotal), 0.0f);
    j.outR.assign(static_cast<std::size_t>(j.maxTotal), 0.0f);
    j.stages.resize(chain.size());
    std::vector<std::size_t> perTarget(chain.size(), 0);
    for (const auto& e : j.events)
        if (e.target < chain.size()) ++perTarget[e.target];
    for (std::size_t i = 0; i < chain.size(); ++i) {
        Stage& st = j.stages[i];
        st.instance = chain[i];
        st.left.assign(block, 0.0f);
        st.right.assign(block, 0.0f);
        st.out[0] = st.left.data();
        st.out[1] = st.right.data();
        st.listens = chain[i]->audioOutputChannels() == 0;
        if (st.listens)
            for (auto& channel : st.late) channel.assign(chain[i]->latency(), 0.0f);
        st.blockEvents.reserve(perTarget[i] + 1);
        st.outStorage.resize(512);
        st.outEvents.storage = st.outStorage;
        for (const host::ParamInfo& p : chain[i]->params())
            if (p.flags & CLAP_PARAM_IS_READONLY)
                j.meters.push_back({i, p.id, chain[i]->paramValue(p.id).valueOr(p.def)});
    }

    std::thread audio([&] {
        supple::nameThread("audio-offline");
        bool started = true;
        for (host::Instance* in : chain) {
            if (settings.resetBeforeRender) in->reset();
            in->flushParams();
            started = in->startProcessing() && started;
        }
        if (started)
            renderLoop(j);
        else
            j.startFailed = true;
        for (host::Instance* in : chain) in->stopProcessing();
    });
    audio.join();

    RenderResult r;
    for (host::Instance* in : chain) {
        in->serviceMainThread();
        for (auto& line : in->takeLog()) r.log.push_back(in->info().name + ": " + line);
    }
    if (j.startFailed)
        return host::withPluginLog(
            Error("render.start_failed", "a plugin refused to start processing", {},
                  "check the plugins' settings and what they logged, if anything (details)"),
            r.log);
    if (j.error)
        return host::withPluginLog(
            Error("render.process_error",
                  "a plugin reported a processing error at sample " + std::to_string(j.rendered),
                  {}, "check the plugins' settings and what they logged, if anything (details)"),
            r.log);
    r.meters = std::move(j.meters);
    r.latency = static_cast<std::uint32_t>(j.latency);
    r.tailCapped = j.capped;
    const std::int64_t keep = std::max<std::int64_t>(0, j.rendered - j.latency);
    r.tailSamples = std::max<std::int64_t>(0, keep - j.length);
    r.audio.sampleRate = settings.sampleRate;
    r.audio.channels.resize(2);
    const auto begin = static_cast<std::ptrdiff_t>(j.latency);
    r.audio.channels[0].assign(j.outL.begin() + begin, j.outL.begin() + begin + keep);
    r.audio.channels[1].assign(j.outR.begin() + begin, j.outR.begin() + begin + keep);
    float peak = 0.0f;
    for (const auto& c : r.audio.channels)
        for (float v : c) peak = std::max(peak, std::fabs(v));
    r.peakDbfs = peak > 0 ? 20.0 * std::log10(static_cast<double>(peak)) : -1000.0;
    return r;
}

}  // namespace supple::sandbox

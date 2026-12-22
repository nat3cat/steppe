// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/music.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include "budget.h"
#include "component.h"
#include "delay_pool.h"
#include "module_export.h"
#include "operation.h"

namespace supple::music::detail {

struct Node {
    Op op;
    int a = -1, b = -1;
    double x = 0, y = 0, z = 0, w = 0;
    int line = 0;
    int c = -1, d = -1;
    int partner = -1;  // other side of one stereo operation, before interning

    bool implicitQ = false;  // bandpass with only two written arguments
    bool operator==(const Node&) const = default;
    static constexpr int kInputs = 4;
    std::array<int, kInputs> inputs() const { return {a, b, c, d}; }
};

// Charge the bounded bank once per channel, after sharing identical nodes.
// A formant has at most 65 partials. The sine and cosine weights of a
// harmonic series require two recurrences. Node y carries the pair count, or
// a component's extra work from componentWork().
inline std::size_t nodeWork(const Node& n) {
    switch (opInfo(n.op).cost) {
        case optable::Cost::Node:
            break;
        case optable::Cost::Formant:
            return optable::kFormantCost;
        case optable::Cost::Harmonics:
            return 2 + (static_cast<std::size_t>(n.y) + 1) / 2;
        case optable::Cost::Component:
            return 1 + static_cast<std::size_t>(n.y);
    }
    return 1;
}
inline std::size_t workPerFrame(const std::vector<Node>& nodes) {
    std::size_t cost = 0;
    for (const auto& n : nodes) cost += nodeWork(n);
    return cost;
}

// A component costs one node plus a quarter node for each instruction and
// state field it steps per sample, and one node more for each delay call:
// a delay reads two neighbouring samples, interpolates and pushes, about
// the work of a one-pole filter. A component without delays costs what it
// always did. The largest costs 45 nodes.
inline int componentWork(const Component& c) {
    return static_cast<int>((c.instructionCount() + c.fields.size() + 3) / 4 + c.delays.size());
}
inline constexpr std::size_t kMaxComponents = 16;

struct Harmonics {
    // Sine first, then cosine. The short form {1, .5} has two pure sines.
    static constexpr int kMax = 64;
    std::array<double, 2 * kMax> weights{};
    int count = 0;
    bool operator==(const Harmonics&) const = default;
};

// Immutable numbers computed by a score (ADR-0150). Complex buffers
// interleave real and imaginary parts. Only real buffers can be played.
// The ledger outlives the compiler while any played buffer survives.
struct BufferLedger {
    std::size_t live = 0, peak = 0;
};
struct BufferData {
    std::vector<double> values;
    double rate = 0;
    bool complex = false;
    std::shared_ptr<BufferLedger> ledger;
    std::size_t bytes = 0;
    BufferData(std::size_t count, double sampleRate, bool isComplex,
               std::shared_ptr<BufferLedger> account);
    BufferData(const BufferData&) = delete;
    BufferData& operator=(const BufferData&) = delete;
    ~BufferData();
    std::size_t size() const { return complex ? values.size() / 2 : values.size(); }
    bool operator==(const BufferData& other) const {
        return rate == other.rate && complex == other.complex && values == other.values;
    }
};
// Moves each played buffer's bytes from the evaluation's share, if it took
// one, into a share owned with the buffer itself: the bytes stay reserved
// while any copy of Plan::buffers (another Plan, a key or event plan) can
// still read them, and return when the last one goes.
void holdPlayedBuffers(std::vector<std::shared_ptr<const BufferData>>& buffers,
                       Reservation& evaluation);
// Every native buffer in this process, for leak checks in tests.
std::int64_t liveBufferBytes();

// Test hook for the parallel offline render
// (docs/specs/music-code.md#rendering-on-several-threads). While one is alive, render() asks for
// `helpers` helper threads (0 keeps one thread; at most 8) for any score of more than one note
// whose work is at least `minWork`, in place of the machine's CPU limit and the work thresholds, so
// the worker path runs even on a 2-core machine. The process-wide reservation still counts these
// helpers. Tests only, one at a time, created and destroyed outside any render.
struct ParallelRenderTest {
    unsigned helpers = 0;
    std::uint64_t minWork = 0;
    // Notes finished by helper threads, and renders that took the helper path.
    std::atomic<std::size_t> rendered{0}, renders{0};
    explicit ParallelRenderTest(unsigned count, std::uint64_t threshold = 0);
    ~ParallelRenderTest();
    ParallelRenderTest(const ParallelRenderTest&) = delete;
    ParallelRenderTest& operator=(const ParallelRenderTest&) = delete;
};

struct KeyMap {
    std::array<double, 128> values{};
    std::bitset<128> keys;
    bool operator==(const KeyMap&) const = default;
};

struct Voice {
    int original = -1;  // root in Wiring
    std::vector<Node> nodes;
    std::size_t work = 0;
    double release = 0;
    double minimum = 0;            // a pad can keep ringing after a short key press
    std::vector<int> mappedShots;  // local nodes for key-dependent minimums
    double sustainFor(int key, const std::vector<KeyMap>& maps) const {
        double duration = minimum;
        for (int i : mappedShots)
            duration = std::max(duration, maps[static_cast<std::size_t>(nodes[i].x)].values[key]);
        return duration;
    }
    bool usesOffset = false;
    std::bitset<64> knobs;
    std::bitset<128> keys = std::bitset<128>().set();
    bool operator==(const Voice&) const = default;
};

// Keep construction sites once, including distinct uses folded by voice().
struct Wiring {
    std::vector<Node> nodes;
    std::string sourceHash;
};

struct Plan {
    std::shared_ptr<const Wiring> wiring;
    Score score;
    std::shared_ptr<const audio::AudioData> input;
    std::vector<Voice> voices;
    std::vector<KeyMap> maps;
    std::vector<Harmonics> spectra;
    std::vector<Component> components;  // distinct canonical texts, by first declaration
    // module() declarations, in call order. They never change what plays
    // (docs/specs/music-components.md#exported-modules).
    std::vector<ExportRecord> exports;
    std::vector<std::shared_ptr<const BufferData>> buffers;  // played by Op::Play
    std::map<std::string, int> instruments;
    std::vector<int> eventVoice;
    std::vector<std::uint32_t> unison;
    bool separateSend = false, masterSet = false;
    std::vector<std::int64_t> noteOff;
    std::uint32_t seed = 0;
    double echoTime = 0, echoFeedback = 0, echoWet = 0;
    double roomTime = 0, roomWet = 0;
    bool job = false;  // from Context::job: the budget of render()
};

// The most memory one whole-score render holds, and why it is refused.
std::size_t renderMemory(const Plan& plan);
std::optional<Error> renderRefusal(const Plan& plan, bool job);

// One note of `voice` from frame 0, before the end taper, gain, pan, master
// and effects. `right` is null for a mono voice.
Status captureNote(const Plan& plan, const Event& event, const Voice& voice, std::int64_t gate,
                   double* left, double* right, const std::function<bool()>& cancelled);
// What the player allocates for one note: a block and a state per node,
// component fields and delay memory.
std::size_t noteScratchBytes(const Plan& plan, const Voice& voice);

// The delay stages of a voice (delay_pool.h): every delay lane of every
// component node, in node order and, within a node, in the component's lane
// order. The lanes of node j start after those of the component nodes before
// it, so each use, and each side of a stereo voice that does not share the
// node, has lanes of its own. The offline player and the live pool both lay
// a voice out from this. Empty for a voice without delays.
inline std::vector<double> delayLayout(const Plan& plan, const std::vector<Node>& nodes) {
    std::vector<double> seconds;
    for (const auto& n : nodes)
        if (n.op == Op::Component) {
            const auto& c = plan.components[static_cast<std::size_t>(n.x)];
            seconds.insert(seconds.end(), c.delays.begin(), c.delays.end());
        }
    return seconds;
}
inline std::vector<double> delayLayout(const Plan& plan, const Voice& voice) {
    return delayLayout(plan, voice.nodes);
}
// Admits a voice's delays before any delay memory is allocated: a voice
// without delays always passes; otherwise checkDelayLayout() decides.
inline Result<void> checkVoiceDelays(const Plan& plan, const Voice& voice) {
    const auto seconds = delayLayout(plan, voice);
    if (seconds.empty()) return {};
    return checkDelayLayout(seconds);
}

// A proposed source edit must preserve the performance settings. Check
// events and wiring separately for the particular edit. The source hash
// and text a program sends to report() can legitimately change.
inline bool sameBuffers(const Plan& a, const Plan& b) {
    return std::equal(a.buffers.begin(), a.buffers.end(), b.buffers.begin(), b.buffers.end(),
                      [](const auto& x, const auto& y) { return *x == *y; });
}
inline bool samePerformance(const Plan& a, const Plan& b) {
    const auto& x = a.score;
    const auto& y = b.score;
    return sameBuffers(a, b) && a.components == b.components && x.frames == y.frames && !y.midi &&
           y.curve.empty() && x.master == y.master && x.controls == y.controls &&
           x.instruments == y.instruments && x.keyboards == y.keyboards &&
           x.instrumentMaterial == y.instrumentMaterial && x.instrumentKeys == y.instrumentKeys &&
           x.instrumentWords == y.instrumentWords && a.instruments == b.instruments &&
           a.maps == b.maps && a.eventVoice == b.eventVoice && a.unison == b.unison &&
           a.noteOff == b.noteOff && a.separateSend == b.separateSend &&
           a.masterSet == b.masterSet && a.echoTime == b.echoTime &&
           a.echoFeedback == b.echoFeedback && a.echoWet == b.echoWet && a.roomTime == b.roomTime &&
           a.roomWet == b.roomWet;
}

inline bool sameArrangement(const Plan& a, const Plan& b) {
    return samePerformance(a, b) && a.spectra == b.spectra;
}

// Use exactly the same word on a scored note and a single-key audition.
Status applyWord(const Score& score, Event& event, std::string_view path);

// The high bits of a SplitMix64 step. Score decisions and the noise of
// each note use independent streams. No platform-specific distributions.
inline double randomUnit(std::uint64_t& state) {
    auto n = (state += 0x9e3779b97f4a7c15ULL);
    n = (n ^ (n >> 30)) * 0xbf58476d1ce4e5b9ULL;
    n = (n ^ (n >> 27)) * 0x94d049bb133111ebULL;
    return double((n ^ (n >> 31)) >> 11) * 0x1.0p-53;
}

}  // namespace supple::music::detail

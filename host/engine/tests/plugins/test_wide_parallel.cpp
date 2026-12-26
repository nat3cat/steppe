// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Parallel groups on every channel their effects reach (engine.md#the-graph).
#include "plugins/wide_strip.h"

using namespace wide_strip;

namespace {

constexpr const char* kTremolo = "com.suppleaudio.test.tremolo";
constexpr const char* kSurround = "com.suppleaudio.test.surround";
constexpr const char* kKeyMix = "com.suppleaudio.test.keymix";

// The channels an effect of these tests writes: its output pins.
std::vector<int> writes(const model::FxInstance& fx) {
    std::vector<int> out = fx.pins.out.empty() ? std::vector<int>{1, 2} : fx.pins.out;
    std::erase(out, 0);
    return out;
}
// Marked as parallel to the one before it, all but the first.
Chain parallel(Chain chain) {
    for (std::size_t k = 1; k < chain.size(); ++k) chain[k].parallel = true;
    return chain;
}
// What a group must sound like: on each channel the sum of what its effects leave there by
// themselves, where they write; a channel that none writes, once.
Channels summed(const Strip& strip, const Chain& group) {
    Channels sum(6);
    for (const model::FxInstance& fx : group) {
        const Channels alone = heard(strip, {fx});
        for (int c : writes(fx)) {
            auto& into = sum[static_cast<std::size_t>(c - 1)];
            const auto& from = alone[static_cast<std::size_t>(c - 1)];
            into.resize(from.size());
            for (std::size_t i = 0; i < from.size(); ++i) into[i] += from[i];
        }
    }
    const Channels dry = heard(strip, {});
    for (std::size_t c = 0; c < 6; ++c)
        if (sum[c].empty()) sum[c] = dry[c];
    return sum;
}
model::FxInstance keyedBy(model::FxInstance fx, std::vector<int> key) {
    fx.pins.key = std::move(key);
    return fx;
}
model::FxInstance wet(model::FxInstance fx, double percent) {
    fx.wet = percent;
    return fx;
}
model::FxInstance bypassed(model::FxInstance fx) {
    fx.bypass = true;
    return fx;
}

}  // namespace

TEST_CASE("parallel FX share every channel they reach, and a channel none writes passes once" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    const Strip strip;
    struct Case {
        const char* what;
        Chain group;
    };
    const Case cases[] = {
        {"surround effects", {effect(kSurround, kAll, kAll), effect(kSurround, kAll, kAll)}},
        {"on two pairs of the strip", {effect(kTremolo, {}, {}), effect(kTremolo, {3, 4}, {3, 4})}},
        {"one 64 samples late, one on another pair's channels",
         {late({5, 6}), effect(kSurround, kAll, kAll), effect(kTremolo, {1, 2}, {3, 4})}},
        {"the pair alone, one late", {effect(kTremolo, {}, {}), late({1, 2})}},
        {"partly wet, bypassed, and with one output pin",
         {wet(effect(kSurround, kAll, kAll), 40), bypassed(late({3, 4})),
          effect(kTremolo, {5, 6}, {2})}},
        {"every channel's outputs crossed",
         {effect(kSurround, kAll, {3, 4, 5, 6, 1, 2}), wet(late({5, 6}), 25)}},
        {"keyed from channels that the one before writes",
         {effect(kTremolo, {3, 4}, {3, 4}), keyedBy(effect(kKeyMix, {1, 2}, {1, 2}), {3, 4})}},
        {"keyed from the pair that the one before writes",
         {effect(kTremolo, {}, {}), keyedBy(effect(kKeyMix, {1, 2}, {1, 2}), {1, 2})}},
    };
    for (const Case& x : cases) {
        INFO(x.what);
        const Chain chain = parallel(x.group);
        const Channels out = heard(strip, chain), wanted = summed(strip, x.group);
        for (std::size_t c = 0; c < 6; ++c) {
            CAPTURE(c);
            CHECK(off(out[c], wanted[c]) < 1e-6);
        }
        for (int pair : {0, 1}) {
            const auto at = static_cast<std::size_t>(2 * pair);
            playsAs(strip.with(chain, pair), {out[at], out[at + 1]});
        }
    }
    // Bridged, the same; and one after another they are not that.
    Chain chain = parallel(cases[2].group);
    const Channels inProcess = heard(strip, chain);
    for (model::FxInstance& fx : chain) fx.isolation = model::Isolation::SharedBridge;
    CHECK(heard(strip, chain) == inProcess);
    playsAs(strip.with(chain, 2), {inProcess[4], inProcess[5]});
    CHECK(off(heard(strip, cases[2].group)[4], inProcess[4]) > 0.01);
}

TEST_CASE("a parallel group on a stereo strip takes an effect with pins") {
    // A mono send into the left side: pins on the pair itself.
    const Strip strip;
    const Chain group{effect(kTremolo, {}, {}), effect(kTremolo, {2, 2}, {1})};
    const auto pairOf = [&](const Chain& chain) {
        const model::Session s = strip.with(chain);
        model::EditTxn t(s, s.version + 1);
        for (const auto& e : s.routes) {
            if (e.value->to.track == strip.buss && !e.value->channels.to.empty() &&
                e.value->channels.to.front() > 2)
                t.remove<model::Route>(e.id);
        }
        t.modify<model::Track>(strip.buss, [](model::Track& x) { x.channels = 2; });
        auto r = offline(requireValue(t.commit()));
        CHECK(r.warnings.empty());
        return std::move(r.audio.channels);
    };
    const Channels first = pairOf({group[0]}), second = pairOf({group[1]});
    const Channels out = pairOf(parallel(group));
    std::vector<float> left = first[0];
    for (std::size_t i = 0; i < left.size(); ++i) left[i] += second[0][i];
    CHECK(off(out[0], left) < 1e-6);
    CHECK(off(out[1], first[1]) < 1e-6);
}

TEST_CASE("parallel instruments sum the outputs they send to the same channels") {
    const model::FxInstance synth = effect("com.suppleaudio.test.multiout", {}, kAll);
    const Channels one = onSynth({synth}, 5);
    CHECK(off(one[0], one[0], 0) > 0.05);
    CHECK(off(onSynth(parallel({synth, synth}), 5)[0], one[0], 2) < 1e-6);
}

TEST_CASE("a parallel group keeps its sound when an effect's latency changes while it plays" *
          doctest::description("rt")) {
    const Strip strip;
    Chain chain = parallel({late({3, 4}), late({1, 2}), wet(effect(kKeyMix, {5, 6}, {5, 6}), 50)});
    const model::Session after = strip.with(chain, 1);
    // The same effects, the first of them without its delay.
    const Id first = after.tracks.find(strip.buss)->chain.front();
    model::EditTxn t(after, after.version + 1);
    t.modify<model::FxInstance>(first, [](model::FxInstance& f) {
        f.patch = json::parse(R"({"schema": "supple.test-gain-patch/1.0",
                                  "params": {"gain": -6, "latency": "none"}})")
                      .value();
    });
    const model::Session before = requireValue(t.commit());
    playsAs(after, offline(after).audio.channels, &before);
    playsAs(before, offline(before).audio.channels, &after);
}

TEST_CASE("a plug-in that fails in a parallel group passes its input, beside the others" *
          doctest::description("rt")) {
    // It passes audio until its mode envelope makes it write infinity, then the host passes it.
    constexpr const char* kFails = "com.suppleaudio.test.crash";
    const Strip strip;
    const Chain group = parallel({effect(kFails, {3, 4}, {3, 4}), late({3, 4}), late({1, 2})});
    const model::Session s = strip.with(group, 1);
    model::EditTxn t(s, s.version + 1);
    model::Envelope mode;
    mode.target = {s.tracks.find(strip.buss)->chain.front(), "Mode"};
    mode.points = {{0.0, 0.0, model::PointShape::Square, 0.0},
                   {0.1, 11.0, model::PointShape::Square, 0.0}};
    t.create(mode);
    playsAs(requireValue(t.commit()), offline(s).audio.channels, nullptr, 1);
}

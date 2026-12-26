// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Oversampling on every channel an effect is given (engine.md#the-graph).
#include "engine_fixture.h"
#include "plugins/wide_strip.h"

using namespace wide_strip;

namespace {

constexpr const char* kTremolo = "com.suppleaudio.test.tremolo";
constexpr const char* kSurround = "com.suppleaudio.test.surround";
constexpr const char* kSurroundKeyMix = "com.suppleaudio.test.surround-keymix";

model::FxInstance oversampled(model::FxInstance fx, int times) {
    fx.oversampling = times;
    return fx;
}

}  // namespace

TEST_CASE("oversampling runs every channel an effect reaches, with the latency of a pair" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    const Strip strip;
    for (const int os : {2, 4, 8}) {
        CAPTURE(os);
        const Chain chain{oversampled(effect(kSurround, kAll, kAll), os)};
        const Channels out = heard(strip, chain);
        // The same filters as for a stereo effect on that pair of the strip. The surround fixture
        // puts out half of what it makes of its channels past the pair.
        for (int pair = 0; pair < 3; ++pair) {
            CAPTURE(pair);
            const std::vector<int> pins{2 * pair + 1, 2 * pair + 2};
            const Chain stereo{oversampled(effect(kTremolo, pins, pins), os)};
            const Channels alone = heard(strip, stereo);
            CHECK(offline(strip.with(chain, pair)).outputLatency ==
                  offline(strip.with(stereo, pair)).outputLatency);
            for (auto c = static_cast<std::size_t>(2 * pair); c < 2u * pair + 2u; ++c)
                CHECK(off(out[c], alone[c], pair == 0 ? 1 : 0.5) < 1e-7);
            // A channel it leaves alone waits for the resamplers.
            const auto beside = static_cast<std::size_t>((2 * pair + 2) % 6);
            CHECK(off(alone[beside], heard(strip, {})[beside]) == 0);
        }
        playsAs(strip.with(chain, 1), {out[2], out[3]});
    }
    // Bridged, and at half its level.
    Chain chain{oversampled(effect(kSurround, kAll, kAll), 4)};
    const Channels full = heard(strip, chain), dry = heard(strip, {});
    chain[0].isolation = model::Isolation::SharedBridge;
    CHECK(heard(strip, chain) == full);
    playsAs(strip.with(chain, 2), {full[4], full[5]});
    chain[0].wet = 50;
    const Channels half = heard(strip, chain);
    for (std::size_t c = 0; c < 6; ++c)
        for (std::size_t i = 0; i < half[c].size(); i += 7)
            REQUIRE(double(half[c][i]) ==
                    doctest::Approx(0.5 * (double(full[c][i]) + double(dry[c][i]))).epsilon(1e-6));
}

TEST_CASE("oversampling takes an instrument's further outputs along") {
    // Its third pair, as the pair of the one alone: 0.5 and 0.125.
    const auto played = [](std::vector<int> out, int from) {
        return onSynth({oversampled(effect("com.suppleaudio.test.multiout", {}, out), 2)}, from)[0];
    };
    const auto pair = played({}, 1), third = played(kAll, 5);
    CHECK(off(third, third, 0) > 0.05);
    CHECK(off(third, pair, 4) < 1e-6);
}

TEST_CASE("an oversampled surround effect goes on through an edit elsewhere in the project" *
          doctest::description("rt")) {
    // The strip's channels past the pair keep their resamplers through an edit elsewhere in the
    // plan: nothing restarts, so what follows is the offline render's to the sample.
    const Strip strip;
    const model::Session s = strip.with({oversampled(effect(kSurroundKeyMix, kAll, kAll), 4)}, 2);
    const model::Session other = engine_fixture::recompiled(s);
    playsAs(s, offline(s).audio.channels, &other);
}

TEST_CASE("oversampling switched while effects play starts them at their new rates" *
          doctest::description("rt")) {
    const Strip strip;
    // Together as late before as after, so what plays into them goes on as it was.
    const auto played = [&](int first, int second) {
        Chain chain{effect(kSurroundKeyMix, kAll, kAll), effect(kSurroundKeyMix, kAll, kAll)};
        chain[0].oversampling = first;
        chain[1].oversampling = second;
        return strip.with(chain, 1);
    };
    const model::Session before = played(4, 1), after = played(1, 4);
    playsAs(after, offline(after).audio.channels, &before);
}

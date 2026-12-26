// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Every channel of a plug-in's key (ADR-0020): what key pins and a key route bring to each.
#include "plugins/wide_strip.h"

using namespace wide_strip;

namespace {

constexpr const char* kKeyMix = "com.suppleaudio.test.keymix";
constexpr const char* kSurroundKeyMix = "com.suppleaudio.test.surround-keymix";

model::FxInstance keyed(const char* plugin, std::vector<int> pins, std::vector<int> key) {
    model::FxInstance fx = effect(plugin, pins, pins);
    fx.pins.key = std::move(key);
    return fx;
}

// `strip` with `fx` on its buss, keyed by a route from `from` of its key strip to `to` of the
// plug-in's key, and its channels 2 * pair + 1 and + 2 at the master.
model::Session routed(const Strip& strip, const model::FxInstance& fx, std::vector<int> from,
                      std::vector<int> to, int pair, bool latency = false) {
    const model::Session s = strip.with({fx}, pair);
    model::EditTxn t(s, s.version + 1);
    model::Route r;
    r.from.track = strip.key;
    r.to.fx = s.tracks.find(strip.buss)->chain.front();
    r.tap = model::Tap::PreFader;
    r.channels = {std::move(from), std::move(to)};
    t.create(r);
    if (latency) engine_fixture::addFx(t, strip.key, late({1, 2}));
    return requireValue(t.commit());
}

}  // namespace

TEST_CASE("key pins connect each channel of a wide sidechain" * doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    const Strip strip;
    const Channels dry = heard(strip, {});
    CHECK(off(dry[4], dry[4], 0) > 0.05);
    for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge}) {
        CAPTURE(isolation);
        // out = in + key, channel by channel: 1 with 5, 2 with 6, 3 with nothing, 4 with 1...
        model::FxInstance fx = keyed(kSurroundKeyMix, kAll, {5, 6, 0, 1, 2, 3});
        fx.isolation = isolation;
        const Channels out = heard(strip, {fx});
        const std::array from{4, 5, -1, 0, 1, 2};
        for (std::size_t c = 0; c < 6; ++c) {
            CAPTURE(c);
            std::vector<float> sum = dry[c];
            for (std::size_t i = 0; from[c] >= 0 && i < sum.size(); ++i)
                sum[i] += dry[static_cast<std::size_t>(from[c])][i];
            CHECK(off(out[c], sum) < 1e-6);
        }
        playsAs(strip.with({fx}, 2), {out[4], out[5]});
    }
    // The pair alone, or one pin for both of its sides: the others hear a silent key, and it is
    // said.
    model::FxInstance fx = keyed(kSurroundKeyMix, kAll, {5});
    for (int pair = 0; pair < 3; ++pair) {
        CAPTURE(pair);
        const auto r = offline(strip.with({fx}, pair));
        REQUIRE(r.warnings.size() == 1);
        CHECK(r.warnings[0].find("uses 2 of 6 key channels") != std::string::npos);
        for (std::size_t c : {0u, 1u}) {
            std::vector<float> sum = dry[2 * static_cast<std::size_t>(pair) + c];
            for (std::size_t i = 0; pair == 0 && i < sum.size(); ++i) sum[i] += dry[4][i];
            CHECK(off(r.audio.channels[c], sum) < 1e-6);
        }
    }
    // A stereo key has nothing for a third pin.
    const auto r = offline(strip.with({keyed(kKeyMix, {1, 2}, {5, 6, 1})}));
    CHECK(r.warnings.empty());
}

TEST_CASE("a key route takes any channel of its source to any of the key's" *
          doctest::description("rt")) {
    const Strip strip;
    // The key strip has the same channels in the order 5, 6, 3, 4, 1, 2.
    const Channels dry = heard(strip, {});
    for (const bool latency : {false, true}) {
        CAPTURE(latency);
        const auto check = [&](const model::Session& s, std::array<std::size_t, 2> channels,
                               std::array<std::size_t, 2> keys, double gain = 1) {
            const auto r = offline(s);
            for (const auto& w : r.warnings) MESSAGE(w);
            CHECK(r.warnings.empty());
            for (std::size_t c : {0u, 1u}) {
                std::vector<float> wanted = dry[channels[c]];
                for (std::size_t i = 0; i < wanted.size(); ++i)
                    wanted[i] =
                        static_cast<float>(double(wanted[i]) + gain * double(dry[keys[c]][i]));
                CHECK(off(r.audio.channels[c], wanted) < 1e-6);
            }
            playsAs(s, r.audio.channels);
        };
        // A stereo key fed from the source's 5 and 6: the tone of the strip's 1 and 2.
        check(routed(strip, keyed(kKeyMix, {3, 4}, {}), {5, 6}, {1, 2}, 1, latency), {2, 3},
              {0, 1});
        // Every channel of the surround one's. What makes the key late takes 6 dB off its pair.
        for (int pair = 0; pair < 3; ++pair) {
            const auto at = static_cast<std::size_t>(2 * pair);
            const double gain = latency && pair == 0 ? std::pow(10.0, -6.0 / 20.0) : 1.0;
            check(routed(strip, keyed(kSurroundKeyMix, kAll, {}), kAll, kAll, pair, latency),
                  {at, at + 1}, {4 - at, 5 - at}, gain);
        }
    }
    // A map past what either end has is left out, and named.
    const auto r = offline(routed(strip, keyed(kKeyMix, {1, 2}, {}), {1, 3}, {1, 3}, 0));
    REQUIRE(r.warnings.size() == 1);
    CHECK(r.warnings[0].find("channel 3 is beyond") != std::string::npos);
}

TEST_CASE("oversampling takes every channel of the key along" * doctest::description("rt")) {
    const Strip strip;
    // Sines far inside the band the filters keep: once their start has rung out, the same.
    const auto played = [](int os) {
        Chain chain{keyed(kSurroundKeyMix, kAll, {5, 6, 1, 2, 3, 4})};
        chain[0].oversampling = os;
        return chain;
    };
    const Channels plain = heard(strip, played(1)), four = heard(strip, played(4));
    CHECK(off(plain[2], heard(strip, {})[2]) > 0.01);
    for (std::size_t c = 0; c < 6; ++c) CHECK(off(four[c], plain[c], 1, 2000) < 2e-3);
    playsAs(strip.with(played(4), 2), {four[4], four[5]});
}

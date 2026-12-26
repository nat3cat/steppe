// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a plug-in in a rack has past its pair: in_more and out_more carry it, a voice for each
// channel (rack.md#plug-ins).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <array>

#include "plugins/bridge_patience.h"
#include "rack/rack_app.h"
#include "supple/host/bridge.h"

using namespace app_test;

namespace {

using supple::engine::test::patient;

using Pair = std::array<std::vector<float>, 2>;

// rk_1 with the modules and cables of `patch`; mo_1 is its Out, fx_1 its plug-in.
struct Rig : RackApp {
    explicit Rig(const std::string& patch) {
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("rack.patch", R"({"rack":"rk_1",)" + patch + "}");
    }
    OfflineResult hear() { return render(app->head(), 0.3); }
    // Without a word about anything.
    Pair heard() {
        auto r = hear();
        for (const auto& w : r.warnings) MESSAGE(w);
        CHECK(r.warnings.empty());
        return {std::move(r.audio.channels[0]), std::move(r.audio.channels[1])};
    }
};

// Two LFOs into the plug-in's pair, or into the voices `first` and `first + 1` of in_more and out
// of the same two of out_more.
constexpr const char* kSources = R"("a":{"type":"lfo","params":{"rate":37}},
                                    "b":{"type":"lfo","params":{"rate":53}})";
std::string throughPair(const char* plugin) {
    return R"("modules":{)" + std::string(kSources) + R"(,"p":{"plugin":")" + plugin +
           R"("}},"cables":[["a.out","p.in_l"],["b.out","p.in_r"],["p.out_l","mo_1.l"],
             ["p.out_r","mo_1.r"]])";
}
std::string throughMore(int first) {
    const std::string one = std::to_string(first), two = std::to_string(first + 1);
    return R"("modules":{)" + std::string(kSources) +
           R"(,"join":{"type":"pack"},"split":{"type":"unpack"},
              "p":{"plugin":"com.suppleaudio.test.surround"}},
              "cables":[["a.out","join.in_)" +
           one + R"("],["b.out","join.in_)" + two + R"("],["join.out","p.in_more"],
              ["p.out_more","split.in"],["split.out_)" +
           one + R"(","mo_1.l"],["split.out_)" + two + R"(","mo_1.r"]])";
}

// How far `x` is from `wet` times what the surround plug-in makes of a channel past its pair (half
// of what a tremolo makes of it) with the rest of `dry`.
double off(const Pair& x, const Pair& tremolo, const Pair& dry, double wet) {
    double most = 0;
    for (std::size_t c : {0u, 1u})
        for (std::size_t i = 0; i < x[c].size(); ++i)
            most = std::max(most, std::fabs(double(x[c][i]) - 0.5 * wet * double(tremolo[c][i]) -
                                            (1 - wet) * double(dry[c][i])));
    return most;
}
float peak(const std::vector<float>& x) {
    float most = 0;
    for (const float v : x) most = std::max(most, std::fabs(v));
    return most;
}

}  // namespace

TEST_CASE("a surround plug-in in a rack hears and plays every channel" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    Rig tremolo(throughPair("com.suppleaudio.test.tremolo"));
    const Pair wet = tremolo.heard();
    tremolo.run("fx.set", R"({"fx":"fx_1","bypass":true})");
    const Pair dry = tremolo.heard();
    CHECK(peak(wet[0]) > 0.1f);
    CHECK(wet[0] != wet[1]);
    CHECK(wet[0] != dry[0]);
    for (const int first : {1, 3})  // the plug-in's channels 3 and 4, 5 and 6
        for (const char* isolation : {"in_process", "shared_bridge"}) {
            CAPTURE(first);
            CAPTURE(isolation);
            Rig wide(throughMore(first));
            wide.run("fx.set", R"({"fx":"fx_1","isolation":")" + std::string(isolation) + "\"}");
            const Pair heard = wide.heard();
            CHECK(off(heard, wet, dry, 1) < 1e-6);
            for (const std::uint32_t block : {96u, 256u})
                for (const EngineOptions& options :
                     {EngineOptions{.anticipative = false, .workers = 0},
                      EngineOptions{.workers = 2}})
                    CHECK(worst(wide.play(0.3, block, patient(options)), heard[0]) == 0);
            wide.run("fx.set", R"({"fx":"fx_1","wet":25})");
            CHECK(off(wide.heard(), wet, dry, 0.25) < 1e-6);
            wide.run("fx.set", R"({"fx":"fx_1","wet":100,"bypass":true})");
            CHECK(wide.heard() == dry);
        }
}

TEST_CASE("a surround plug-in in a rack is oversampled on every channel" *
          doctest::description("rt")) {
    // As a stereo one is on its pair, with the same filters.
    const auto oversampled = [](Rig& rig, int times) {
        const model::Session& s = rig.app->head();
        model::EditTxn t(s, s.version + 1);
        t.modify<model::FxInstance>({model::Kind::Fx, 1},
                                    [&](model::FxInstance& fx) { fx.oversampling = times; });
        auto r = rig.render(requireValue(t.commit()), 0.3);
        CHECK(r.warnings.empty());
        CHECK(r.outputLatency == (times == 1 ? 0 : 80));
        return Pair{std::move(r.audio.channels[0]), std::move(r.audio.channels[1])};
    };
    Rig tremolo(throughPair("com.suppleaudio.test.tremolo"));
    const Pair wet = oversampled(tremolo, 4);
    CHECK(wet != oversampled(tremolo, 1));
    for (const int first : {1, 3}) {
        CAPTURE(first);
        Rig wide(throughMore(first));
        CHECK(off(oversampled(wide, 4), wet, wet, 1) < 1e-6);
    }
}

TEST_CASE("a mono cable at in_more is the plug-in's third channel alone") {
    Rig rig(R"("modules":{"a":{"type":"lfo","params":{"rate":37}},"split":{"type":"unpack"},
               "p":{"plugin":"com.suppleaudio.test.surround"}},
               "cables":[["a.out","p.in_more"],["p.out_more","split.in"],
                         ["split.out_1","mo_1.l"],["split.out_2","mo_1.r"]])");
    const Pair heard = rig.heard();
    CHECK(peak(heard[0]) > 0.05f);
    CHECK(peak(heard[1]) == 0);
}

TEST_CASE("an instrument's further outputs leave a rack's plug-in at out_more") {
    // Constants on each port: 0.125 on the first, 0.25 on the second, 0.5 on the others.
    const auto levels = [](const char* plugin, const std::string& left, const std::string& right) {
        Rig rig(R"("modules":{"split":{"type":"unpack"},"p":{"plugin":")" + std::string(plugin) +
                R"("}},"cables":[["p.out_more","split.in"],[")" + left + R"(","mo_1.l"],[")" +
                right + R"(","mo_1.r"]])");
        const Pair heard = rig.heard();
        return std::pair{heard[0].back(), heard[1].back()};
    };
    constexpr const char* kThree = "com.suppleaudio.test.multiout";
    const auto [first, second] = levels(kThree, "p.out_l", "split.out_2");
    CHECK(first > 0.01f);
    CHECK(second == doctest::Approx(2 * first));
    const auto [third, none] = levels(kThree, "split.out_3", "split.out_5");
    CHECK(third == doctest::Approx(4 * first));
    CHECK(none == 0);
    // One of more channels than a cable has voices.
    const auto [main, last] = levels("com.suppleaudio.test.multiout-x48", "p.out_l", "split.out_8");
    CHECK(last == doctest::Approx(4 * main));
}

TEST_CASE("a rack says which channels of its plug-ins nothing is connected to") {
    Rig pair(throughPair("com.suppleaudio.test.surround"));
    CHECK(mentions(
        pair.hear().warnings,
        "Surround uses 2 of 6 channels; cables at its in_more, out_more and key_more ports"));
    pair.run("cable.add", R"({"from":"mo_2.out","to":"mo_4.in_more"})");
    CHECK(mentions(pair.hear().warnings, "Surround uses 2 of 6 output channels"));
    // A pair is all a stereo plug-in has.
    Rig stereo(throughPair("com.suppleaudio.test.tremolo"));
    const Pair before = stereo.heard();
    stereo.run("cable.add", R"({"from":"mo_2.out","to":"mo_4.in_more"})");
    const auto after = stereo.hear();
    CHECK(mentions(after.warnings,
                   "Tremolo has no inputs past the first two; the cable at in_more carries "
                   "nothing"));
    CHECK(after.audio.channels[0] == before[0]);
}

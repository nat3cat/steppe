// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The key of a plug-in in a rack: key_l, key_r and key_more bring it (rack.md#plug-ins). The key
// mix fixture plays its input plus its key, and its input twice while nothing keys it.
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

constexpr double kSeconds = 0.3;
constexpr const char* kKeyMix = "com.suppleaudio.test.keymix";
constexpr const char* kLegacyKeyMix = "com.suppleaudio.test.legacy-keymix";

// rk_1 with four LFOs, a and b for the input, c and d for the key, and `modules` and `cables`
// beside them; mo_1 is its Out and fx_1 its plug-in.
struct Rig : RackApp {
    Rig(const std::string& modules, const std::string& cables) {
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("rack.patch",
            R"({"rack":"rk_1","modules":{"a":{"type":"lfo","params":{"rate":37}},
                "b":{"type":"lfo","params":{"rate":53}},"c":{"type":"lfo","params":{"rate":71}},
                "d":{"type":"lfo","params":{"rate":89}})" +
                modules + R"(},"cables":[)" + cables + "]}");
    }
    OfflineResult hear(double seconds = kSeconds) { return render(app->head(), seconds); }
    // Without a word about anything.
    Pair heard(double seconds = kSeconds) {
        auto r = hear(seconds);
        for (const auto& w : r.warnings) MESSAGE(w);
        CHECK(r.warnings.empty());
        return {std::move(r.audio.channels[0]), std::move(r.audio.channels[1])};
    }
};

// The plug-in p on the pair, keyed by `keys`.
Rig keyed(const char* plugin, const std::string& keys, const std::string& more = {}) {
    return Rig(
        R"(,"p":{"plugin":")" + std::string(plugin) + "\"}" + more,
        R"(["a.out","p.in_l"],["b.out","p.in_r"],["p.out_l","mo_1.l"],["p.out_r","mo_1.r"])" +
            keys);
}
// What cables alone make of `left` and `right`, each a list of LFOs.
Pair sums(std::string_view left, std::string_view right, double seconds = kSeconds) {
    std::string cables;
    for (const auto& [names, side] : {std::pair{left, "l"}, {right, "r"}})
        for (const char name : names)
            cables += std::string(cables.empty() ? "" : ",") + "[\"" + name + ".out\",\"mo_1." +
                      side + "\"]";
    return Rig("", cables).heard(seconds);
}

double off(const Pair& a, const Pair& b, double gain = 1) {
    double most = 0;
    for (std::size_t c : {0u, 1u})
        for (std::size_t i = 0; i < b[c].size(); ++i)
            most = std::max(most, std::fabs(double(a[c][i]) - gain * double(b[c][i])));
    return most;
}

}  // namespace

TEST_CASE("cables key a plug-in in a rack" * doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    const Pair input = sums("a", "b");
    CHECK(off(input, input, 0) > 0.5);
    struct Case {
        const char* keys;
        Pair heard;
    };
    const Case cases[] = {
        {R"(,["c.out","p.key_l"],["d.out","p.key_r"])", sums("ac", "bd")},
        {R"(,["c.out","p.key_l"])", sums("ac", "bc")},  // as one key pin: both sides
        {R"(,["d.out","p.key_r"])", sums("a", "bd")},
        {R"(,["c.out","p.key_l"],["d.out","p.key_l"])", sums("acd", "bcd")},
    };
    for (const Case& x : cases)
        for (const char* isolation : {"in_process", "shared_bridge"}) {
            CAPTURE(x.keys);
            CAPTURE(isolation);
            Rig rig = keyed(kKeyMix, x.keys);
            rig.run("fx.set", R"({"fx":"fx_1","isolation":")" + std::string(isolation) + "\"}");
            const Pair heard = rig.heard();
            CHECK(off(heard, x.heard) < 1e-6);
            for (const std::uint32_t block : {96u, 256u})
                for (const EngineOptions& options :
                     {EngineOptions{.anticipative = false, .workers = 0},
                      EngineOptions{.workers = 2}})
                    CHECK(worst(rig.play(kSeconds, block, patient(options)), heard[0]) == 0);
        }
    // Nothing connected: as a plug-in on a track that nothing keys. One that can be told so keys
    // from its own input, and the other hears a silent key.
    CHECK(off(keyed(kKeyMix, "").heard(), input, 2) < 1e-6);
    CHECK(off(keyed(kLegacyKeyMix, "").heard(), input) < 1e-6);
    CHECK(off(keyed(kLegacyKeyMix, cases[0].keys).heard(), cases[0].heard) < 1e-6);
    // Bypassed, the module or the plug-in, its input passes and not its key.
    for (const auto& [command, args] :
         {std::pair{"module.set", R"({"module":"mo_6","bypass":true})"},
          {"fx.set", R"({"fx":"fx_1","bypass":true})"}}) {
        CAPTURE(command);
        Rig rig = keyed(kKeyMix, cases[0].keys);
        rig.run(command, args);
        CHECK(off(rig.heard(), input) < 1e-6);
    }
}

TEST_CASE("the plug-in module is found by what it can do, and names its key ports") {
    Rig rig("", "");
    // A key route needs a chain; for a plug-in in a rack the refusal names the way there is.
    rig.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.keymix"})");
    rig.run("track.add");
    const auto refused = requireError(rig.call("route.add", j(R"({"from":"tr_2","fx":"fx_1"})")));
    CHECK(refused.code == "route.fx");
    CHECK(refused.hint.find("key_l") != std::string::npos);
    const auto found = rig.run("module.list", R"({"query":"sidechain"})");
    CHECK(json::writeCompact(found).find("com.suppleaudio.rack.plugin") != std::string::npos);
    const auto described = rig.run("module.describe", R"({"type":"com.suppleaudio.rack.plugin"})");
    for (const char* name : {"\"key_l\"", "\"Key L\"", "\"key_r\"", "\"key_more\"", "\"Key 3+\""})
        CHECK(json::writeCompact(described).find(name) != std::string::npos);
}

TEST_CASE("a rack's key and the signal it meets are brought in step, whichever is late") {
    const Pair direct = keyed(kKeyMix, R"(,["c.out","p.key_l"],["d.out","p.key_r"])").heard();
    // fx_1 stays the key mix; the gain, 64 samples late, is on one of the two ways to it. No cable
    // says that the four oscillators belong together, so the cables are named.
    const auto late = [&](const std::string& cables) {
        Rig rig(R"(,"p":{"plugin":")" + std::string(kKeyMix) +
                    R"("},"g":{"plugin":"com.suppleaudio.test.gain"})",
                R"(["p.out_l","mo_1.l"],["p.out_r","mo_1.r"],)" + cables);
        rig.run("fx.patch.merge", R"({"fx":"fx_2","patch":{"params":{"latency":"short"}}})");
        auto latency = rig.run("rack.get", R"({"rack":"rk_1","detail":"full"})");
        CHECK(latency["latency_samples"].asInt() == 64);
        CHECK(latency["apart"].size() == 0);
        const Pair apart = rig.heard();
        auto meeting = json::Value::array();
        for (const bool lateOnes : {true, false})
            for (const auto& c : rig.app->head().cables)
                if (c.value->to.object.str() == "mo_6" &&
                    (c.value->from.object.str() == "mo_7") == lateOnes)
                    meeting.push_back(c.id.str());
        REQUIRE(meeting.size() == 4);
        CHECK(off(apart, direct) > 0.1);
        requireValue(rig.call("module.align",
                              json::Value::object({{"module", "mo_6"}, {"cables", meeting}})));
        return rig.heard();
    };
    CHECK(off(late(R"(["a.out","g.in_l"],["b.out","g.in_r"],["g.out_l","p.in_l"],
                      ["g.out_r","p.in_r"],["c.out","p.key_l"],["d.out","p.key_r"])"),
              direct) == 0);
    CHECK(off(late(R"(["c.out","g.in_l"],["d.out","g.in_r"],["g.out_l","p.key_l"],
                      ["g.out_r","p.key_r"],["a.out","p.in_l"],["b.out","p.in_r"])"),
              direct) == 0);
}

TEST_CASE("key_more keys a surround plug-in's further channels, a voice each" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    // In and key on the plug-in's channels 5 and 6, which leave it at voices 3 and 4 of out_more.
    constexpr const char* kPacks =
        R"(,"p":{"plugin":"com.suppleaudio.test.surround-keymix"},"in":{"type":"pack"},
            "key":{"type":"pack"},"split":{"type":"unpack"})";
    const std::string through = R"(["a.out","in.in_3"],["b.out","in.in_4"],["in.out","p.in_more"],
        ["p.out_more","split.in"],["split.out_3","mo_1.l"],["split.out_4","mo_1.r"])";
    const std::string keys = R"(,["c.out","key.in_3"],["d.out","key.in_4"],
        ["key.out","p.key_more"])";
    for (const char* isolation : {"in_process", "shared_bridge"}) {
        CAPTURE(isolation);
        Rig rig(kPacks, through + keys);
        rig.run("fx.set", R"({"fx":"fx_1","isolation":")" + std::string(isolation) + "\"}");
        const Pair heard = rig.heard();
        CHECK(off(heard, sums("ac", "bd")) < 1e-6);
        for (const EngineOptions& options :
             {EngineOptions{.anticipative = false, .workers = 0}, EngineOptions{.workers = 2}})
            CHECK(worst(rig.play(kSeconds, 96, patient(options)), heard[0]) == 0);
    }
    // The pair of the key alone leaves its other channels silent, and says so.
    Rig pair(kPacks, through + R"(,["c.out","p.key_l"])");
    const auto alone = pair.hear();
    CHECK(mentions(alone.warnings, "uses 2 of 6 key channels"));
    CHECK(mentions(alone.warnings, "key_more"));
    CHECK(off({alone.audio.channels[0], alone.audio.channels[1]}, sums("a", "b")) < 1e-6);
}

TEST_CASE("a cable at a key a plug-in does not have carries nothing, and says so") {
    constexpr const char* kTremolo = "com.suppleaudio.test.tremolo";
    const Pair plain = keyed(kTremolo, "").heard();
    for (const char* port : {"key_l", "key_r", "key_more"}) {
        CAPTURE(port);
        const auto r = keyed(kTremolo, R"(,["c.out","p.)" + std::string(port) + "\"]").hear();
        CHECK(mentions(r.warnings, "Tremolo has no key input; the cable at " + std::string(port) +
                                       " carries nothing"));
        CHECK(off({r.audio.channels[0], r.audio.channels[1]}, plain) == 0);
    }
    // One with a stereo key has nothing for the channels past it.
    const auto more = keyed(kKeyMix, R"(,["c.out","p.key_l"],["d.out","p.key_more"])").hear();
    CHECK(mentions(more.warnings,
                   "Test Key Mix has no key channels past the first two; the cable at key_more "
                   "carries nothing"));
    CHECK(off({more.audio.channels[0], more.audio.channels[1]}, sums("ac", "bc")) < 1e-6);
}

TEST_CASE("a key cable connected and taken away while the rack plays" *
          doctest::description("rt")) {
    constexpr std::uint32_t kBlock = 256;
    // More than the 200 ms rendered ahead: a change is heard behind those.
    constexpr std::size_t kBlocks = 64;
    constexpr double kLength = 3.5 * kBlocks * kBlock / 48000;
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        Rig rig = keyed(kKeyMix, "");
        const Pair twice = rig.heard(kLength), sum = sums("ac", "bc", kLength);
        DummyBackend backend(
            {.mode = DummyBackend::Mode::Manual, .captureFrames = 4 * kBlocks * kBlock});
        REQUIRE(rig.app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock},
                                     {.anticipative = anticipative, .workers = 0}));
        auto& engine = *rig.app->engine();
        const std::size_t latency = engine.outputLatency();
        std::size_t played = 0;
        const auto play = [&](std::size_t blocks) {
            for (std::size_t i = 0; i < blocks; ++i) {
                if (anticipative) REQUIRE(engine.awaitRendered(kBlock));
                backend.run(1);
            }
            played += blocks * kBlock;
        };
        // The last eight blocks played, against what the offline render has there.
        const auto apart = [&](const Pair& wanted) {
            double most = 0;
            const auto& heard = backend.capture().channels[0];
            for (std::size_t i = played - 8 * kBlock; i < played; ++i)
                most = std::max(most, std::fabs(double(heard[i]) - double(wanted[0][i - latency])));
            return most;
        };
        engine.play();
        play(kBlocks);
        CHECK(apart(twice) == 0);
        rig.run("cable.add", R"({"from":"mo_4.out","to":"mo_6.key_l"})");
        play(kBlocks);
        CHECK(apart(sum) < 1e-6);
        rig.run("cable.remove", R"({"from":"mo_4.out","to":"mo_6.key_l"})");
        play(kBlocks);
        CHECK(apart(twice) == 0);
        CHECK(engine.processErrors() == 0);
        rig.app->stopEngine();
    }
}

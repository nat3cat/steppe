// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include "playback/plan.h"
#include "playback/plan_boundaries.h"
#include "playback/plan_carry.h"
#include "playback/plan_compile.h"
#include "playback/plan_mix.h"
#include "playback/plan_process.h"
#include "playback/playback_fixture.h"

using namespace supple;
using namespace supple::engine;
using namespace supple::engine::detail;
using model::Id;
using model::kMaster;
namespace {
InstancePool emptyPool() {
    return InstancePool([](const model::PluginRef&) -> Result<host::PluginInfo> {
        return Error("test.plugin", "no plugins");
    });
}
using engine_fixture::makePool;
Id strip(model::EditTxn& t, model::StripType type, Id parent = kMaster) {
    model::Track tr;
    tr.type = type;
    tr.parent = type == model::StripType::Master ? std::optional<Id>() : parent;
    const Id id = t.create(tr);
    if (tr.parent)
        t.modify<model::Track>(parent, [&](auto& p) { p.children.push_back(id); });
    else {
        auto project = t.project();
        project.masters.push_back(id);
        t.setProject(project);
    }
    return id;
}
Id fx(model::EditTxn& t, Id track, std::string plugin, bool latency = false) {
    model::FxInstance f;
    f.plugin.id = std::move(plugin);
    if (latency)
        f.patch =
            json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}})")
                .value();
    const Id id = t.create(f);
    t.modify<model::Track>(track, [&](auto& tr) { tr.chain.push_back(id); });
    return id;
}
void envelope(model::EditTxn& t, Id id, std::string param, double a, double b) {
    model::Envelope env;
    env.target = {id, std::move(param)};
    env.timebase = model::Timebase::Time;
    env.points = {{0, a, model::PointShape::Square}, {.01, b}};
    t.create(env);
}
model::Session monitoredWith(model::Project project, int count = 1, bool buss = false) {
    model::EditTxn t(model::Session::create(std::move(project)), 1);
    const Id parent = buss ? strip(t, model::StripType::Buss) : kMaster;
    for (int i = 0; i < count; ++i) {
        const Id ch = strip(t, model::StripType::Channel, parent);
        model::Route input;
        input.from.hwChannels = std::vector<int>{1};
        input.to.track = ch;
        const Id inputId = t.create(input);
        t.modify<model::Track>(ch, [&](auto& tr) {
            tr.record.monitor = model::Monitor::On;
            tr.record.armed = true;  // monitoring needs the arm
            tr.record.input = inputId;
        });
    }
    return requireValue(t.commit());
}
model::Session monitored(bool on, int count = 1, bool buss = false) {
    return monitoredWith(model::Project::withConsole9(on, {.seed = 12345}), count, buss);
}
Plan plan(const model::Session& s, InstancePool& pool, std::uint32_t block = 512) {
    auto p = requireValue(compile(s, pool, 0, block));
    REQUIRE(prepare(p, s));
    REQUIRE(checkStrips(p));
    return p;
}
std::vector<float> run(Plan& p, float input, std::uint32_t block, std::uint32_t total = 2048) {
    std::vector<float> source(p.block, input), out;
    const float* inputs[] = {source.data()};
    p.deviceIn = inputs;
    p.deviceInChannels = 1;
    for (std::uint32_t pos = 0; pos < total;) {
        const auto n = std::min(block, total - pos);
        REQUIRE(processBlock(p, pos, n));
        const auto& v = p.nodes[p.mainMaster].post.l;
        out.insert(out.end(), v.begin(), v.begin() + n);
        pos += n;
    }
    p.deviceIn = nullptr;
    return out;
}
}  // namespace

TEST_CASE("Console 9: unity staging, level matched off, correlated summing and silence") {
    auto pool = emptyPool();
    auto on = plan(monitored(true), pool), off = plan(monitored(false), pool);
    const auto a = run(on, .001f, 128), b = run(off, .001f, 127);
    // Unity staging under the default 0 dB law: a centred hop is unity.
    CHECK(std::fabs(20 * std::log10(static_cast<double>(a[100]) / .001)) < 1e-4);
    CHECK(std::abs(a[100] - b[100]) < 1e-9f);
    seekPlan(on, 0);
    CHECK(run(on, .001f, 17) == a);
    seekPlan(off, 0);
    const auto twice = run(off, .002f, 256);
    CHECK(twice[100] == 2 * b[100]);
    auto sumOn = plan(monitored(true, 2, true), pool);
    auto sumOff = plan(monitored(false, 2, true), pool);
    const auto c = run(sumOn, .5f, 128), d = run(sumOff, .5f, 128);
    // The inverse Buss curve is convex: coincident encoded inputs expand before clipping.
    CHECK(c[100] > d[100] * 1.03f);
    auto quiet = plan(monitored(true), pool);
    const auto silence = run(quiet, 0, 32);
    float peak = 0;
    for (float v : silence) peak = std::max(peak, std::abs(v));
    CHECK(peak < 1e-7f);  // -140 dBFS
    std::printf(
        "Console 9 measurements: unity %.6f dB, on/off difference %.3g, correlated buss %.6f dB vs "
        "linear, silence peak %.3f dBFS\n",
        20 * std::log10(static_cast<double>(a[100]) / .001),
        static_cast<double>(std::abs(a[100] - b[100])),
        20 * std::log10(static_cast<double>(c[100]) / static_cast<double>(d[100])),
        20 * std::log10(static_cast<double>(peak)));
    seekPlan(quiet, 0);
    CHECK(run(quiet, 0, 127) == silence);
}

TEST_CASE("pan laws: centre cuts, balance edges, boost and the curve family") {
    const auto db = [](double g) { return 20 * std::log10(g); };
    for (const double law : model::kPanLawsDb) {
        const auto [l, r] = panSides(0, {law, false});
        CHECK(l == r);
        CHECK(db(l) == doctest::Approx(law == -3   ? 10 * std::log10(.5)
                                       : law == -6 ? 20 * std::log10(.5)
                                                   : law)
                           .epsilon(1e-9));
        // A hard pan: the near side at unity, the far side exactly silent.
        const auto [hl, hr] = panSides(-1, {law, false});
        CHECK(hl == doctest::Approx(1.0).epsilon(1e-12));
        CHECK(hr == 0.0);
        // Boost: the centre at 0 dB, the near side raised by the law.
        const auto [bl, br] = panSides(0, {law, true});
        CHECK(bl == doctest::Approx(1.0).epsilon(1e-12));
        CHECK(br == doctest::Approx(1.0).epsilon(1e-12));
        const auto [bh, bf] = panSides(1, {law, true});
        CHECK(bf == doctest::Approx(1.0 / l).epsilon(1e-12));
        CHECK(bh == 0.0);
        // Monotonic: moving right never lowers the right side.
        double last = -1;
        for (int i = -100; i <= 100; ++i) {
            const double right = panSides(i / 100.0, {law, false}).second;
            CHECK(right >= last);
            last = right;
        }
    }
    // 0 dB is the masters' balance; -3 dB sin/cos; -6 dB sums to unity amplitude.
    const auto [b0l, b0r] = panSides(.5, {});
    CHECK(b0l == doctest::Approx(std::cos(.5 * std::numbers::pi / 2)).epsilon(1e-12));
    CHECK(b0r == 1.0);
    const auto [cl, cr] = panSides(.3, {-3, false});
    CHECK(cl * cl + cr * cr == doctest::Approx(1.0).epsilon(1e-12));
    const auto [ll, lr] = panSides(.3, {-6, false});
    CHECK(ll + lr == doctest::Approx(1.0).epsilon(1e-12));
}

TEST_CASE("pan modes: pan, dual and width matrices") {
    using model::PanMode;
    const model::PanLaw zero{}, cut{-3, false};
    // Pan: a balance on the 0 dB law; centred it is the identity.
    CHECK(panMatrix({PanMode::Pan, 0, 100, -100, 100, zero}) == PanMatrix{});
    // Dual at its defaults (hard left / hard right) is the identity under a cut law.
    CHECK(panMatrix({PanMode::Dual, 0, 100, -100, 100, cut}) == PanMatrix{});
    // Dual: both inputs centred under -6 dB is the mono average on both sides.
    const auto mono = panMatrix({PanMode::Dual, 0, 100, 0, 0, {-6, false}});
    CHECK(mono.ll == doctest::Approx(.5));
    CHECK(mono.rl == doctest::Approx(.5));
    CHECK(mono.lr == doctest::Approx(.5));
    CHECK(mono.rr == doctest::Approx(.5));
    // Dual: swapped inputs.
    const auto swap = panMatrix({PanMode::Dual, 0, 100, 100, -100, cut});
    CHECK(swap.ll == 0.0);
    CHECK(swap.rl == doctest::Approx(1.0));
    CHECK(swap.lr == doctest::Approx(1.0));
    CHECK(swap.rr == 0.0);
    // Width: 100% centred is the identity, 0% the average, -100% swapped.
    CHECK(panMatrix({PanMode::Width, 0, 100, -100, 100, zero}) == PanMatrix{});
    const auto narrow = panMatrix({PanMode::Width, 0, 0, -100, 100, zero});
    CHECK(narrow.ll == .5);
    CHECK(narrow.rl == .5);
    CHECK(narrow.lr == .5);
    CHECK(narrow.rr == .5);
    const auto inverted = panMatrix({PanMode::Width, 0, -100, -100, 100, zero});
    CHECK(inverted.ll == 0.0);
    CHECK(inverted.rl == 1.0);
    CHECK(inverted.lr == 1.0);
    CHECK(inverted.rr == 0.0);
    // Width: a hard pan narrows the image to mono at that speaker; nothing is lost.
    const auto hard = panMatrix({PanMode::Width, 100, 100, -100, 100, zero});
    CHECK(hard.ll == 0.0);
    CHECK(hard.rl == 0.0);
    CHECK(hard.lr == .5);
    CHECK(hard.rr == .5);
}

TEST_CASE("Console 9: hops are unity; only each strip's own pan law cuts the centre") {
    // Channel -> buss -> buss -> master. Under the 0 dB law the centred source
    // arrives at its own level, through any number of busses; under -3 dB each
    // of the three strips' pans cuts the centre 3 dB.
    auto pool = emptyPool();
    for (const bool console9 : {false, true})
        for (const double law : {0.0, -3.0}) {
            model::EditTxn t(
                model::Session::create(model::Project::withConsole9(console9, {.seed = 9})), 1);
            auto project = t.project();
            project.panLaw = {law, false};
            t.setProject(project);
            const Id outer = strip(t, model::StripType::Buss);
            const Id inner = strip(t, model::StripType::Buss, outer);
            const Id ch = strip(t, model::StripType::Channel, inner);
            model::Route input;
            input.from.hwChannels = std::vector<int>{1};
            input.to.track = ch;
            const Id inputId = t.create(input);
            t.modify<model::Track>(ch, [&](auto& tr) {
                tr.record.monitor = model::Monitor::On;
                tr.record.armed = true;
                tr.record.input = inputId;
            });
            auto s = requireValue(t.commit());
            auto p = plan(s, pool);
            const auto out = run(p, .001f, 128);
            const double expected = law == 0 ? 0.0 : 3 * 10 * std::log10(.5);
            CHECK(20 * std::log10(static_cast<double>(out[100]) / .001) ==
                  doctest::Approx(expected).epsilon(1e-4));
            if (!console9 && law == 0) CHECK(out[100] == .001f);  // bit-transparent
        }
}

TEST_CASE("pan modes reach the master, follow into sends and move without a compile") {
    // A monitored mono input (L = R) through a linear channel under the 0 dB law.
    auto pool = emptyPool();
    const auto base = monitored(false);
    const Id ch{model::Kind::Track, 1};
    const auto render = [&](const model::Session& s) {
        auto p = plan(s, pool);
        return std::pair{run(p, .25f, 128), p.nodes[p.mainMaster].post.r[100]};
    };
    const auto edit = [&](auto change) {
        model::EditTxn t(base, 2);
        t.modify<model::Track>(ch, change);
        return requireValue(t.commit());
    };
    // Dual with both inputs centred: the two copies sum, as the 0 dB law says.
    auto [dualLeft, dualRight] = render(edit([](auto& x) {
        x.panMode = model::PanMode::Dual;
        x.panLeft = x.panRight = 0;
    }));
    CHECK(dualLeft[100] == .5f);
    CHECK(dualRight == .5f);
    // Width hard right: the mono image at the right speaker, nothing at the left.
    auto [wideLeft, wideRight] = render(edit([](auto& x) {
        x.panMode = model::PanMode::Width;
        x.pan = 100;
    }));
    CHECK(wideLeft[100] == 0.0f);
    CHECK(wideRight == .25f);
    // A following send to a buss takes the strip's mode: dual swapped to one side.
    {
        model::EditTxn t(base, 2);
        t.modify<model::Track>(ch, [](auto& x) {
            x.panMode = model::PanMode::Dual;
            x.panLeft = x.panRight = 100;
            x.parentSend.enabled = false;
        });
        const Id bus = strip(t, model::StripType::Buss);
        model::Route send;
        send.from.track = ch;
        send.to.track = bus;
        send.tap = model::Tap::PreFader;
        t.create(send);
        auto s = requireValue(t.commit());
        auto [left, right] = render(s);
        CHECK(left[100] == 0.0f);
        CHECK(right == .5f);
    }
    // Width and dual positions are mix values: the running plan takes them.
    model::EditTxn wide(base, 2);
    wide.modify<model::Track>(ch, [](auto& x) { x.panMode = model::PanMode::Width; });
    auto narrow = requireValue(wide.commit());
    auto p = plan(narrow, pool);
    run(p, .25f, 128, 256);
    model::EditTxn move(narrow, 3);
    move.modify<model::Track>(ch, [](auto& x) {
        x.width = 0;
        x.pan = -100;
    });
    auto moved = requireValue(move.commit());
    publishMix(p, moved, {});
    const auto after = run(p, .25f, 128, 2048);
    CHECK(after.back() == .25f);  // hard left, ramped there
    CHECK(p.nodes[p.mainMaster].post.r[127] == 0.0f);
}

TEST_CASE("Console 9: send sharing, tap encoders, control ramps and mode swaps") {
    auto pool = emptyPool();
    auto base = monitored(false);
    model::EditTxn t(base, 2);
    const Id source{model::Kind::Track, 1};
    const Id bus = strip(t, model::StripType::Buss);
    t.modify<model::Track>(source, [](auto& tr) { tr.parentSend.enabled = false; });
    model::Route route;
    route.from.track = source;
    route.to.track = bus;
    const Id send = t.create(route);
    auto s = requireValue(t.commit());
    auto shared = plan(s, pool);
    CHECK(std::count_if(shared.edges.begin(), shared.edges.end(),
                        [](const auto& e) { return e.encode; }) == 0);
    const auto direct = run(shared, .25f, 128);
    for (auto tap : {model::Tap::PreFx, model::Tap::PreFader, model::Tap::PostFader}) {
        model::EditTxn edit(s, 3);
        edit.modify<model::Route>(send, [&](auto& r) {
            r.tap = tap;
            r.pan = 0;
        });
        envelope(edit, source, "mute", 0, 1);
        auto session = requireValue(edit.commit());
        auto a = plan(session, pool), b = plan(session, pool);
        CHECK(std::count_if(a.edges.begin(), a.edges.end(),
                            [](const auto& e) { return e.encode; }) == 1);
        const auto x = run(a, .25f, 128), y = run(b, .25f, 17);
        CHECK(x == y);
        CHECK(static_cast<double>(x[100]) ==
              doctest::Approx(static_cast<double>(direct[100])).epsilon(1e-6));
        if (tap == model::Tap::PostFader) {
            CHECK(x[480] > 0);
            CHECK(x[959] == 0);
            for (std::size_t i = 481; i < 960; ++i) CHECK(x[i] <= x[i - 1]);
        } else
            CHECK(x[1000] == x[100]);
    }
    model::EditTxn mode(base, 4);
    auto project = mode.project();
    project.setConsole9(true);
    mode.setProject(project);
    auto session = requireValue(mode.commit());
    auto old = plan(base, pool), next = plan(session, pool);
    run(old, .5f, 128);
    carryPlan(old, next, NodeClass::All, NodeClass::All);
    CHECK(next.nodes[next.mainMaster].decoder.left == 480);
    const auto result = run(next, .5f, 127);
    for (float x : result) CHECK(std::isfinite(x));
    CHECK(next.nodes[next.mainMaster].decoder.left == 0);
    // The checker rejects a misplaced implicit stage and an unencoded summing input.
    next.nodes[next.mainMaster].decodeInput = false;
    CHECK_FALSE(checkStrips(next));
    next.nodes[next.mainMaster].decodeInput = true;
    next.nodes[next.mainMaster].postItems = false;  // a master's items at its input sum
    CHECK_FALSE(checkStrips(next));
    next.nodes[next.mainMaster].postItems = true;
    next.edges.front().tap = model::Tap::PreFader;
    CHECK_FALSE(checkStrips(next));
}

TEST_CASE("Console 9: envelope activation and reversed mode fades preserve control semantics") {
    auto pool = emptyPool();
    const auto base = monitored(false);
    auto source = [](Plan& p) -> Node& {
        return *std::find_if(p.nodes.begin(), p.nodes.end(),
                             [](const Node& n) { return n.type == model::StripType::Channel; });
    };
    auto before = plan(base, pool);
    run(before, .25f, 64, 64);
    model::EditTxn volume(base, 2);
    volume.modify<model::Track>(source(before).id, [](auto& tr) { tr.volumeDb = -12; });
    const auto changed = requireValue(volume.commit());
    auto ramp = plan(changed, pool);
    carryPlan(before, ramp, NodeClass::All, NodeClass::All);
    run(ramp, .25f, 64, 64);
    CHECK(source(ramp).fader.gain.left > 0);
    model::EditTxn automation(changed, 3);
    envelope(automation, source(ramp).id, "volume", -12, -12);
    const auto automated = requireValue(automation.commit());
    auto controlled = plan(automated, pool);
    const float faded = source(ramp).post.l[63];
    carryPlan(ramp, controlled, NodeClass::All, NodeClass::All);
    // It begins to be followed where the fader was, and is caught up with in 10 ms.
    const auto samples = run(controlled, .25f, 64, 640);
    CHECK(std::abs(samples[0] - faded) < 1e-3f);
    CHECK(static_cast<double>(samples[480]) ==
          doctest::Approx(.25 * std::pow(10.0, -12.0 / 20)).epsilon(1e-6));
    CHECK(source(controlled).fader.gain.left == 0);

    model::EditTxn mode(base, 4);
    auto project = mode.project();
    project.setConsole9(true);
    mode.setProject(project);
    const auto enabled = requireValue(mode.commit());
    auto off = plan(base, pool), on = plan(enabled, pool), back = plan(base, pool);
    run(off, .5f, 64, 64);
    carryPlan(off, on, NodeClass::All, NodeClass::All);
    run(on, .5f, 64, 64);
    const float last = source(on).post.l[63];
    carryPlan(on, back, NodeClass::All, NodeClass::All);
    run(back, .5f, 1, 1);
    CHECK(std::abs(source(back).post.l[0] - last) < 1e-4f);
    CHECK(source(back).post.l[0] >= last);
    CHECK(source(back).encoder.left == 479);
}

namespace {
using TrackEdit = std::function<void(model::Track&)>;
// A channel hearing device inputs 1 and 2 (a stereo source), its track and
// the master's edited.
model::Session stereoSource(bool console9, const TrackEdit& channel = {},
                            const TrackEdit& master = {}) {
    model::EditTxn t(model::Session::create(model::Project::withConsole9(console9, {.seed = 777})),
                     1);
    const Id ch = strip(t, model::StripType::Channel);
    model::Route input;
    input.from.hwChannels = std::vector<int>{1, 2};
    input.to.track = ch;
    const Id inputId = t.create(input);
    t.modify<model::Track>(ch, [&](auto& tr) {
        tr.record.monitor = model::Monitor::On;
        tr.record.armed = true;
        tr.record.input = inputId;
        if (channel) channel(tr);
    });
    if (master) t.modify<model::Track>(kMaster, [&](auto& tr) { master(tr); });
    return requireValue(t.commit());
}
// The master's output (left, right) for a constant stereo input.
std::pair<std::vector<double>, std::vector<double>> runStereo(Plan& p, float l, float r,
                                                              std::uint32_t total = 2048) {
    std::vector<float> left(p.block, l), right(p.block, r);
    std::vector<double> outL, outR;
    const float* inputs[] = {left.data(), right.data()};
    p.deviceIn = inputs;
    p.deviceInChannels = 2;
    for (std::uint32_t pos = 0; pos < total; pos += p.block) {
        REQUIRE(processBlock(p, pos, p.block));
        const auto& post = p.nodes[p.mainMaster].post;
        for (std::uint32_t i = 0; i < p.block; ++i) {
            outL.push_back(static_cast<double>(post.l[i]));
            outR.push_back(static_cast<double>(post.r[i]));
        }
    }
    p.deviceIn = nullptr;
    return {outL, outR};
}
}  // namespace

TEST_CASE("strip polarity and mono act before the fader and the encode, ramped") {
    auto pool = emptyPool();
    for (bool console9 : {false, true}) {
        CAPTURE(console9);
        auto base = plan(stereoSource(console9), pool, 128);
        const auto [l0, r0] = runStereo(base, .25f, .05f);
        REQUIRE(l0[1000] > r0[1000]);
        // Polarity: the same signal, negated (Console 9's curves are odd; its
        // dither is far below this tolerance).
        auto inverted = plan(
            stereoSource(console9, [](model::Track& ch) { ch.phaseInvert = true; }), pool, 128);
        const auto [li, ri] = runStereo(inverted, .25f, .05f);
        CHECK(li[1000] == doctest::Approx(-l0[1000]).epsilon(1e-5));
        CHECK(ri[1000] == doctest::Approx(-r0[1000]).epsilon(1e-5));
        // Mono on the channel: as if both inputs carried their mean, before the pan.
        auto mono = plan(stereoSource(console9,
                                      [](model::Track& ch) {
                                          ch.mono = true;
                                          ch.pan = 30;
                                      }),
                         pool, 128);
        auto mean = plan(stereoSource(console9, [](model::Track& ch) { ch.pan = 30; }), pool, 128);
        const auto [lm, rm] = runStereo(mono, .25f, .05f);
        const auto [le, re] = runStereo(mean, .15f, .15f);
        CHECK(lm[1000] == doctest::Approx(le[1000]).epsilon(1e-5));
        CHECK(rm[1000] == doctest::Approx(re[1000]).epsilon(1e-5));
        CHECK(rm[1000] > lm[1000]);  // the pan (right) still places it
        // Mono on the master: both outputs equal.
        auto master =
            plan(stereoSource(console9, {}, [](model::Track& m) { m.mono = true; }), pool, 128);
        const auto [lM, rM] = runStereo(master, .25f, .05f);
        CHECK(lM[1000] == doctest::Approx(rM[1000]).epsilon(1e-6));
        CHECK(lM[1000] == doctest::Approx(.5 * (l0[1000] + r0[1000])).epsilon(1e-4));
    }
    // A switch ramps over the smoothing time when the plan changes: no step.
    auto before = plan(stereoSource(false), pool, 128);
    const auto [l0, r0] = runStereo(before, .25f, .05f);
    auto after =
        plan(stereoSource(false, [](model::Track& ch) { ch.phaseInvert = true; }), pool, 128);
    carryPlan(before, after, NodeClass::All, NodeClass::All);
    const auto [l, r] = runStereo(after, .25f, .05f);
    const double settled = l0.back();
    CHECK(l[0] > .9 * settled);
    CHECK(l[after.smoothFrames + 10] == doctest::Approx(-settled).epsilon(1e-5));
    for (std::uint32_t i = 1; i < after.smoothFrames; ++i)
        CHECK(std::abs(l[i] - l[i - 1]) < 4.0 * settled / after.smoothFrames);
}

TEST_CASE("engine.strips-fuzz: typed graphs, all taps, keys, PDC and deterministic renders") {
    std::mt19937 random(193819);
    for (int iteration = 0; iteration < 40; ++iteration) {
        model::EditTxn t(model::Session::create(
                             model::Project::withConsole9(iteration % 2 == 0, {.seed = random()})),
                         1);
        const Id second = strip(t, model::StripType::Master);
        const Id third = strip(t, model::StripType::Master);
        std::vector<Id> buses{strip(t, model::StripType::Buss),
                              strip(t, model::StripType::Buss, second),
                              strip(t, model::StripType::Buss, third)};
        std::vector<Id> channels;
        for (int i = 0; i < 4; ++i) {
            const Id ch = strip(t, model::StripType::Channel, buses[random() % buses.size()]);
            channels.push_back(ch);
            model::Route input;
            input.from.hwChannels = std::vector<int>{1};
            input.to.track = ch;
            const Id inputId = t.create(input);
            t.modify<model::Track>(ch, [&](auto& tr) {
                tr.record.monitor = model::Monitor::On;
                tr.record.armed = true;  // monitoring needs the arm
                tr.record.input = inputId;
                tr.volumeDb = -static_cast<double>(random() % 20);
                tr.pan = static_cast<double>(random() % 201) - 100;
            });
            if (random() % 2) fx(t, ch, "com.suppleaudio.test.gain", true);
            model::Route r;
            r.from.track = ch;
            r.to.track = buses[random() % buses.size()];
            r.tap = static_cast<model::Tap>(random() % 3);
            r.volumeDb = -static_cast<double>(random() % 12);
            r.mono = random() % 2;
            r.phaseInvert = random() % 2;
            if (random() % 2) r.pan = static_cast<double>(random() % 201) - 100;
            const Id send = t.create(r);
            if (random() % 2) envelope(t, send, "volume", -6, -12);
            if (random() % 2) envelope(t, ch, "pan", -30, 30);
        }
        if (iteration % 2) fx(t, buses[2], "com.suppleaudio.test.gain", true);
        if (random() % 2) {  // a master's own item with take FX
            model::FxInstance f;
            f.plugin.id = "com.suppleaudio.test.gain";
            model::Take take;
            take.chain = {t.create(f)};
            const Id tk = t.create(take);
            model::Item it;
            it.track = random() % 2 ? kMaster : second;
            it.length = 4;
            it.takes = {tk};
            it.activeTake = tk;
            t.create(it);
        }
        const Id key = fx(t, buses[2], "com.suppleaudio.test.keymix");
        model::Route route;
        route.from.track = iteration % 2 ? kMaster : channels[0];
        route.to.fx = key;
        route.tap = static_cast<model::Tap>(iteration % 3);
        t.create(route);
        auto session = requireValue(t.commit());
        auto pool = makePool();
        auto p = plan(session, pool);
        // The fixture's delay line is active only between start/stopProcessing.
        for (auto* instance : p.instances) REQUIRE(instance->startProcessing());
        const auto a = run(p, .01f, 128);
        for (float v : a) REQUIRE(std::isfinite(v));
        for (auto* instance : p.instances) instance->stopProcessing();
        auto pool2 = makePool();
        auto q = plan(session, pool2);
        for (auto* instance : q.instances) REQUIRE(instance->startProcessing());
        CHECK(run(q, .01f, 31) == a);
        for (auto* instance : q.instances) instance->stopProcessing();
    }
}

TEST_CASE("pan controls: sample accurate matrices, following sends and write holds" *
          doctest::description("rt")) {
    const Id ch{model::Kind::Track, 1};
    for (const std::string param : {"width", "pan_left", "pan_right", "pan_boost"})
        for (int path = 0; path < 5; ++path)
            for (bool held : {false, true}) {
                CAPTURE(param);
                CAPTURE(path);
                CAPTURE(held);
                auto base = monitored(false);
                model::EditTxn edit(base, 2);
                edit.modify<model::Route>({model::Kind::Route, 1}, [](auto& r) {
                    r.from.hwChannels = std::vector<int>{1, 2};
                });
                const Id target = path == 3 ? strip(edit, model::StripType::Buss) : ch;
                if (path) {
                    const Id bus = path == 3 ? target : strip(edit, model::StripType::Buss);
                    edit.modify<model::Track>(ch, [](auto& tr) { tr.parentSend.enabled = false; });
                    model::Route route;
                    route.from.track = ch;
                    if (path == 4)
                        route.to.fx = fx(edit, bus, "com.suppleaudio.test.keymix");
                    else
                        route.to.track = bus;
                    route.tap = path == 2 ? model::Tap::PostFader : model::Tap::PreFader;
                    route.volumeDb = path == 2 ? -6 : 0;
                    edit.create(route);
                }
                if (param == "pan_boost") {
                    auto project = edit.project();
                    project.panLaw = {-3, true};
                    edit.setProject(project);
                }
                const auto mode = param == "width" ? model::PanMode::Width : model::PanMode::Dual;
                edit.modify<model::Track>(target, [&](auto& tr) {
                    tr.panMode = mode;
                    if (param == "pan_boost")
                        tr.panLaw.reset();
                    else
                        tr.panLaw = model::PanLaw{-3, false};
                    tr.panLeft = -70;
                    tr.panRight = 60;
                    tr.width = 30;
                });
                model::Envelope env;
                env.target = {target, param};
                env.timebase = model::Timebase::Time;
                env.points = {{0, param == "pan_boost" ? 0. : -100.},
                              {.01, param == "pan_boost" ? 1. : 100.}};
                edit.create(env);
                auto session = requireValue(edit.commit());
                auto pool = path == 4 ? makePool() : emptyPool();
                auto p = plan(session, pool, 127);
                for (auto* instance : p.instances) REQUIRE(instance->startProcessing());
                const std::vector<model::EnvTarget> holds{{target, param}};
                if (held) publishMix(p, session, holds);
                std::vector<float> left(127, .125f), right(127, -.0625f);
                const float* inputs[] = {left.data(), right.data()};
                p.deviceIn = inputs;
                p.deviceInChannels = 2;
                const auto* tr = session.tracks.find(target);
                for (std::int64_t pos = 0; pos < 1016; pos += 127) {
                    REQUIRE(processBlock(p, pos, 127));
                    for (int i = 0; i < 127; ++i) {
                        PanSettings setting{mode,         0,
                                            tr->width,    tr->panLeft,
                                            tr->panRight, model::panLawOf(*session.project, *tr)};
                        if (!held) {
                            const double progress = std::min(double(pos + i) / 480., 1.);
                            const double v =
                                param == "pan_boost" ? progress : -100 + 200 * progress;
                            if (param == "width") setting.width = v;
                            if (param == "pan_left") setting.left = v;
                            if (param == "pan_right") setting.right = v;
                            if (param == "pan_boost") setting.law.boost = v >= .5;
                        }
                        double l, r;
                        applyPan(panMatrix(setting), left[i], right[i], l, r);
                        const double gain = path == 2 ? console9::faderGain(-6) : 1;
                        CHECK(p.nodes[p.mainMaster].post.l[i] ==
                              doctest::Approx(l * gain).epsilon(1e-6));
                        CHECK(p.nodes[p.mainMaster].post.r[i] ==
                              doctest::Approx(r * gain).epsilon(1e-6));
                    }
                }
                for (auto* instance : p.instances) instance->stopProcessing();
            }
}

TEST_CASE("an envelope on a pan control its strip's mode does without is named, not played") {
    const Id ch{model::Kind::Track, 1};
    using model::PanMode;
    for (const auto mode : {PanMode::Pan, PanMode::Dual, PanMode::Width})
        for (const std::string param : {"pan", "width", "pan_left", "pan_right", "pan_boost"}) {
            CAPTURE(int(mode));
            CAPTURE(param);
            const bool heard = param == "pan"     ? mode != PanMode::Dual
                               : param == "width" ? mode == PanMode::Width
                                                  : param == "pan_boost" || mode == PanMode::Dual;
            auto sound = [&](bool automated) {
                model::EditTxn edit(monitored(false), 2);
                edit.modify<model::Route>({model::Kind::Route, 1}, [](auto& r) {
                    r.from.hwChannels = std::vector<int>{1, 2};
                });
                edit.modify<model::Track>(ch, [&](auto& tr) {
                    tr.panMode = mode;
                    tr.panLaw = model::PanLaw{-3, false};
                });
                if (automated) envelope(edit, ch, param, param == "pan_boost" ? 1 : 55, 1);
                auto pool = emptyPool();
                auto p = plan(requireValue(edit.commit()), pool);
                const auto named =
                    std::count_if(p.warnings.begin(), p.warnings.end(), [](const auto& w) {
                        return w.find("does not play in") != std::string::npos &&
                               w.starts_with("en_1: ");
                    });
                CHECK(named == (automated && !heard ? 1 : 0));
                std::vector<float> left(512, .1f), right(512, -.03f);
                const float* inputs[] = {left.data(), right.data()};
                p.deviceIn = inputs;
                p.deviceInChannels = 2;
                REQUIRE(processBlock(p, 0, 512));
                p.deviceIn = nullptr;
                return p.nodes[p.mainMaster].post.l;
            };
            CHECK((sound(true) == sound(false)) == !heard);
        }
}

TEST_CASE("a VCA's long curve moves all of its strips, and is found again after a jump") {
    auto base = monitored(false, 3);
    model::EditTxn edit(base, 2);
    model::TrackGroup group;
    for (const auto& t : base.tracks)
        if (t.id != kMaster) group.members.push_back(t.id);
    group.vca = model::Vca{};
    model::Envelope ride;
    ride.target = {edit.create(group), "volume"};
    ride.timebase = model::Timebase::Time;
    constexpr int kPoints = 600'000;  // one in each frame of 12.5 s
    const auto level = [](std::int64_t i) { return -0.01 * double(i * 37 % 1201); };
    for (int i = 0; i < kPoints; ++i) ride.points.push_back({i / 48000., level(i)});
    edit.create(ride);
    auto pool = emptyPool();
    auto p = plan(requireValue(edit.commit()), pool, 64);
    std::vector<float> source(64, .1f);
    const float* inputs[] = {source.data()};
    p.deviceIn = inputs;
    p.deviceInChannels = 1;
    for (const std::int64_t pos : {0, 64, 590'000, 128, 300'000, 300'064, 599'990, 700'000, 32}) {
        CAPTURE(pos);
        REQUIRE(processBlock(p, pos, 64));
        for (int i = 0; i < 64; ++i) {
            const double db = level(std::min<std::int64_t>(pos + i, kPoints - 1));
            CHECK(p.nodes[p.mainMaster].post.l[i] ==
                  doctest::Approx(3 * .1 * std::pow(10., db / 20)).epsilon(1e-5));
        }
    }
    p.deviceIn = nullptr;
}

namespace {
using Console = model::ConsoleAlgorithm;
constexpr std::array kConsoles{Console::None,    Console::Console9,   Console::Original,
                               Console::SinAsin, Console::Console6,   Console::Console7,
                               Console::BShifty, Console::ConsoleZero};
model::Project consoles(Console encode, Console decode) {
    return {.consoleEncode = encode, .consoleDecode = decode, .seed = 12345};
}
// One stage's Unity curve at `x` (gain 1), from the libraries themselves:
// none is x, Console 9 its Unity stage (its float dither is far below the
// tolerances used), the rest everyconsole's bare curves.
double curve(bool encode, Console a, double x) {
    if (a == Console::None) return x;
    if (a == Console::Console9) {
        float in = static_cast<float>(x), out = 0;
        const float* i[] = {&in, &in};
        float* o[] = {&out, &out};
        if (encode) {
            console9::Channel c;
            c.setStaging(console::Staging::Unity);
            c.set(1);
            c.process(i, o, 1);
        } else {
            console9::Buss c;
            c.setStaging(console::Staging::Unity);
            c.set(1);
            c.process(i, o, 1);
        }
        return static_cast<double>(out);
    }
    const auto every = ConsoleEncode::Slot::everyOf(a);
    return encode ? everyconsole::encodeCurve(every, console::Staging::Unity, x)
                  : everyconsole::decodeCurve(every, console::Staging::Unity, x);
}
std::size_t nodeOf(const Plan& p, Id id) {
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        if (p.nodes[i].id == id) return i;
    FAIL("no node " << id.str());
    return 0;
}
}  // namespace

TEST_CASE("console summing: all 64 encode × decode pairs run their curves, level-matched" *
          doctest::description("rt")) {
    auto pool = emptyPool();
    double worst = 0, worstBuss = 0;
    for (Console encode : kConsoles)
        for (Console decode : kConsoles) {
            CAPTURE(static_cast<int>(encode));
            CAPTURE(static_cast<int>(decode));
            // A channel straight into the master: encode, then the master's decode.
            auto direct = plan(monitoredWith(consoles(encode, decode)), pool);
            REQUIRE(direct.consoleEncode == encode);
            REQUIRE(direct.consoleDecode == decode);
            const auto hot = run(direct, .5f, 128, 256);
            CHECK(static_cast<double>(hot[200]) ==
                  doctest::Approx(curve(false, decode, curve(true, encode, .5))).epsilon(1e-5));
            seekPlan(direct, 0);
            // Small signals are level-matched for every pair (Unity staging).
            const auto quiet = run(direct, .001f, 128, 256);
            const double db = 20 * std::log10(static_cast<double>(quiet[200]) / .001);
            CHECK(std::fabs(db) < .005);
            worst = std::max(worst, std::fabs(db));
            // Through a buss: two encodes and two decodes.
            auto viaBuss = plan(monitoredWith(consoles(encode, decode), 1, true), pool);
            const auto two = run(viaBuss, .001f, 128, 256);
            const double dbBuss = 20 * std::log10(static_cast<double>(two[200]) / .001);
            CHECK(std::fabs(dbBuss) < .01);
            worstBuss = std::max(worstBuss, std::fabs(dbBuss));
            // A render is deterministic and independent of the block size.
            auto again = plan(monitoredWith(consoles(encode, decode), 1, true), pool);
            CHECK(run(again, .001f, 37, 256) == two);
        }
    std::printf("console pairs at -60 dBFS: worst %.6f dB direct, %.6f dB through a buss\n", worst,
                worstBuss);
}

TEST_CASE("console summing: sends encode with console_encode, decoded by the buss" *
          doctest::description("rt")) {
    auto pool = emptyPool();
    const double send = console9::faderGain(-6);
    for (const auto& [encode, decode] : {std::pair{Console::None, Console::None},
                                         std::pair{Console::Console6, Console::ConsoleZero},
                                         std::pair{Console::Original, Console::Console9},
                                         std::pair{Console::None, Console::BShifty},
                                         std::pair{Console::Console9, Console::SinAsin}})
        for (auto tap : {model::Tap::PreFx, model::Tap::PreFader, model::Tap::PostFader}) {
            CAPTURE(static_cast<int>(encode));
            CAPTURE(static_cast<int>(decode));
            CAPTURE(static_cast<int>(tap));
            model::EditTxn t(monitoredWith(consoles(encode, decode)), 2);
            const Id source{model::Kind::Track, 1};
            const Id bus = strip(t, model::StripType::Buss);
            model::Route route;
            route.from.track = source;
            route.to.track = bus;
            route.tap = tap;
            route.volumeDb = -6;  // its own encoder (a 0 dB post-fader send shares the strip's)
            route.pan = 0;
            t.create(route);
            auto s = requireValue(t.commit());
            auto p = plan(s, pool);
            run(p, .5f, 128, 256);
            // The buss's output: its decode of the send, then its own encode.
            const Node& b = p.nodes[nodeOf(p, bus)];
            const double expected =
                curve(true, encode, curve(false, decode, curve(true, encode, .5 * send)));
            CHECK(static_cast<double>(b.post.l[100]) == doctest::Approx(expected).epsilon(1e-5));
            CHECK(static_cast<double>(b.post.r[100]) == doctest::Approx(expected).epsilon(1e-5));
        }
}

TEST_CASE("console summing: a project.set change crossfades in 10 ms to the new algorithm" *
          doctest::description("rt")) {
    auto pool = emptyPool();
    const auto steady = [&](Console encode, Console decode) {
        auto p = plan(monitoredWith(consoles(encode, decode)), pool);
        return static_cast<double>(run(p, .5f, 128, 256)[200]);
    };
    const std::pair<Console, Console> path[] = {
        {Console::Console9, Console::Console9},    {Console::Console6, Console::Console9},
        {Console::Console6, Console::ConsoleZero}, {Console::None, Console::ConsoleZero},
        {Console::BShifty, Console::None},         {Console::Console9, Console::Console9}};
    std::optional<Plan> current =
        plan(monitoredWith(consoles(path[0].first, path[0].second)), pool);
    run(*current, .5f, 128, 512);
    for (std::size_t step = 1; step < std::size(path); ++step) {
        const auto [encode, decode] = path[step];
        const auto [oldEncode, oldDecode] = path[step - 1];
        CAPTURE(step);
        auto next = plan(monitoredWith(consoles(encode, decode)), pool);
        carryPlan(*current, next, NodeClass::All, NodeClass::All);
        const Node& master = next.nodes[next.mainMaster];
        const Node& channel = next.nodes[nodeOf(next, Id{model::Kind::Track, 1})];
        CHECK(channel.encoder.left == (encode != oldEncode ? 480u : 0u));
        CHECK(master.decoder.left == (decode != oldDecode ? 480u : 0u));
        const double from = steady(oldEncode, oldDecode), to = steady(encode, decode);
        // Both stages may fade at once: bound a step by the spread of the
        // four steady levels they mix between, over the fade.
        const double levels[] = {from, to, steady(encode, oldDecode), steady(oldEncode, decode)};
        const double spread = *std::max_element(std::begin(levels), std::end(levels)) -
                              *std::min_element(std::begin(levels), std::end(levels));
        const double limit = 4 * spread / 480 + 1e-5;
        const auto out = run(next, .5f, 64, 1024);
        for (std::size_t i = 1; i < out.size(); ++i)
            CHECK(std::fabs(double(out[i]) - double(out[i - 1])) <= limit);
        CHECK(double(out.front()) == doctest::Approx(from).epsilon(1e-3));
        CHECK(double(out.back()) == doctest::Approx(to).epsilon(1e-5));
        CHECK(master.decoder.left == 0);
        CHECK(channel.encoder.left == 0);
        current.reset();
        current.emplace(std::move(next));
    }
}

TEST_CASE("console summing: switching back mid-fade reverses it; a third choice fades anew" *
          doctest::description("rt")) {
    auto pool = emptyPool();
    auto a = plan(monitoredWith(consoles(Console::Console6, Console::Console6)), pool);
    run(a, .5f, 128, 512);
    const float steadyA = a.nodes[a.mainMaster].post.l[127];
    // Halfway to Console Zero, then back to Console 6: the fade reverses from
    // the mix heard and is back at Console 6 sooner than a full fade.
    auto b = plan(monitoredWith(consoles(Console::ConsoleZero, Console::ConsoleZero)), pool);
    carryPlan(a, b, NodeClass::All, NodeClass::All);
    run(b, .5f, 240, 240);
    const float heard = b.nodes[b.mainMaster].post.l[239];
    auto back = plan(monitoredWith(consoles(Console::Console6, Console::Console6)), pool);
    carryPlan(b, back, NodeClass::All, NodeClass::All);
    const Node& channel = back.nodes[nodeOf(back, Id{model::Kind::Track, 1})];
    CHECK(channel.encoder.left == 480);
    CHECK(channel.encoder.fadeFrom == doctest::Approx(.5));
    CHECK(channel.encoder.current.algorithm == Console::Console6);
    CHECK(channel.encoder.previous.algorithm == Console::ConsoleZero);
    const auto reversed = run(back, .5f, 1, 1);
    CHECK(std::fabs(reversed[0] - heard) < 2e-3f);
    const auto settled = run(back, .5f, 128, 512);
    CHECK(double(settled.back()) == doctest::Approx(double(steadyA)).epsilon(1e-6));
    // Halfway again, then to a third algorithm: a fresh fade from the one
    // being faded to.
    auto c = plan(monitoredWith(consoles(Console::ConsoleZero, Console::ConsoleZero)), pool);
    carryPlan(back, c, NodeClass::All, NodeClass::All);
    run(c, .5f, 240, 240);
    auto third = plan(monitoredWith(consoles(Console::Original, Console::Original)), pool);
    carryPlan(c, third, NodeClass::All, NodeClass::All);
    const Node& fresh = third.nodes[nodeOf(third, Id{model::Kind::Track, 1})];
    CHECK(fresh.encoder.left == 480);
    CHECK(fresh.encoder.fadeFrom == 0);
    CHECK(fresh.encoder.current.algorithm == Console::Original);
    CHECK(fresh.encoder.previous.algorithm == Console::ConsoleZero);
    const auto out = run(third, .5f, 128, 1024);
    for (float x : out) CHECK(std::isfinite(x));
    auto ref = plan(monitoredWith(consoles(Console::Original, Console::Original)), pool);
    CHECK(double(out.back()) ==
          doctest::Approx(double(run(ref, .5f, 128, 256)[200])).epsilon(1e-5));
}

TEST_CASE("console summing: switches continue the dither streams; a rebuild changes nothing" *
          doctest::description("rt")) {
    auto pool = emptyPool();
    // An unchanged rebuild carries every stage as it was: bit-identical output.
    for (const auto& [encode, decode] : {std::pair{Console::Console7, Console::BShifty},
                                         std::pair{Console::Console9, Console::Console9},
                                         std::pair{Console::SinAsin, Console::Original}}) {
        auto one = plan(monitoredWith(consoles(encode, decode), 2, true), pool);
        auto ref = plan(monitoredWith(consoles(encode, decode), 2, true), pool);
        const auto first = run(one, .25f, 128, 512);
        const auto expected = run(ref, .25f, 128, 1024);
        auto rebuilt = plan(monitoredWith(consoles(encode, decode), 2, true), pool);
        carryPlan(one, rebuilt, NodeClass::All, NodeClass::All);
        auto second = run(rebuilt, .25f, 128, 512);
        std::vector<float> joined = first;
        joined.insert(joined.end(), second.begin(), second.end());
        CHECK(joined == expected);
    }
    // everyconsole → everyconsole and → Console 9 continue the old stream words.
    ConsoleEncode from, to, c9;
    from.init({20000, 30000}, Console::Console6);
    float l, r;
    for (int i = 0; i < 100; ++i) from.sample(.25f, .25f, l, r);
    const auto words = from.current.every.streams();
    CHECK_FALSE(words == console::Seeds{20000, 30000});
    to.init({20000, 30000}, Console::ConsoleZero);
    to.carry(from, 480);
    CHECK(to.current.every.streams() == words);
    CHECK(to.previous.every.streams() == words);
    c9.init({20000, 30000}, Console::Console9);
    c9.carry(from, 480);
    console9::Channel expectedC9;
    expectedC9.setStaging(console::Staging::Unity);
    expectedC9.set(1);
    expectedC9.reset({words.left, words.right});
    float a = 0, b = 0, x = .25f;
    const float* in[] = {&x, &x};
    float* out[] = {&a, &b};
    expectedC9.process(in, out, 1);
    float ol = 0, orr = 0;
    c9.current.sample(.25f, .25f, ol, orr, 1, false);
    CHECK(ol == a);
    CHECK(orr == b);
}

TEST_CASE("edges sum through their delay; static key sends match per-frame controls") {
    // A delay streamed in blocks across its wrap is the input `length` later.
    Delay line;
    line.init(3);
    std::vector<float> seen;
    float k = 1;
    for (std::uint32_t frames : {2u, 5u, 1u, 7u}) {
        std::vector<float> l(frames), r(frames);
        for (auto& x : l) x = k++;
        r = l;
        line.process(l.data(), r.data(), frames);
        CHECK(l == r);
        seen.insert(seen.end(), l.begin(), l.end());
    }
    for (std::size_t i = 0; i < seen.size(); ++i)
        CHECK(seen[i] == (i < 3 ? 0.0f : static_cast<float>(i - 2)));

    // A plain edge adds its delayed tap; a key send at static controls is
    // bit-identical to the same send through constant curves.
    Plan p;
    p.nodes.resize(1);
    Stereo& tap = p.nodes[0].postKey;
    tap.init(8);
    const auto send = [](bool curves) {
        Edge e;
        e.stage = 0;
        e.volumeDb = -7.3;
        e.pan = 31;
        e.invert = true;
        e.mapped = true;
        e.map[0][1] = .25f;
        e.delay.init(5);
        if (curves) {
            e.autoVolume.draw(
                {.points = {{0, -7.3, model::PointShape::Square, 0}}, .originals = {}});
            e.autoPan.draw({.points = {{0, 31., model::PointShape::Square, 0}}, .originals = {}});
        }
        return e;
    };
    for (bool mono : {false, true}) {
        Edge plain, fixed = send(false), curved = send(true);
        plain.stage = -1;
        plain.delay.init(5);
        fixed.mono = curved.mono = mono;
        Stereo a, b, c;
        a.init(8);
        b.init(8);
        c.init(8);
        std::vector<float> fed;
        float x = .1f;
        for (int block = 0; block < 4; ++block) {
            for (std::size_t i = 0; i < 8; ++i) {
                tap.l[i] = x;
                tap.r[i] = -.5f * x;
                fed.push_back(x);
                x += .037f;
            }
            p.nodes[0].post = tap;  // Plain and key sends read distinct post-fader buffers.
            a.clear(8);
            b.clear(8);
            c.clear(8);
            for (std::size_t i = 0; i < 8; ++i) a.l[i] = a.r[i] = 1;
            addEdge(p, plain, a, block * 8, 8);
            addEdge(p, fixed, b, block * 8, 8);
            addEdge(p, curved, c, block * 8, 8);
            for (std::size_t i = 0; i < 8; ++i) {
                const std::size_t at = static_cast<std::size_t>(block) * 8 + i;
                CHECK(a.l[i] == (at < 5 ? 1.0f : 1.0f + fed[at - 5]));
                CHECK(a.r[i] == (at < 5 ? 1.0f : 1.0f + -.5f * fed[at - 5]));
            }
            CHECK(b.l == c.l);
            CHECK(b.r == c.r);
        }
        CHECK(std::any_of(b.l.begin(), b.l.end(), [](float v) { return v != 0; }));
    }
}

TEST_CASE("beside a renderer only what the callback runs fades as the callback says") {
    // The window is the callback's own and changes as it runs, so that a strip the renderer runs
    // may not even look at it: also not one whose fades a plan has just moved elsewhere.
    static const FadeCurve kSilent{};
    const std::vector<float> down(8, 0.0f);
    const CutWindow window{.down = down.data(),
                           .curve = &kSilent,
                           .risen = 8,
                           .length = 144,
                           .valid = 8,
                           .split = 8,
                           .first = 2,
                           .second = 2,
                           .continues = true,
                           .fades = true};
    Plan p;
    p.nodes.resize(2);
    p.nodes[0].post.init(8);
    std::ranges::fill(p.nodes[0].post.l, 1.0f);
    const auto heard = [&](bool split, bool live, bool frontier) {
        p.split = split;
        p.nodes[1].live = live;
        Edge e;
        e.to = 1;
        e.frontier = frontier;
        e.frontierBuf = p.nodes[0].post;
        for (CutTail& tail : e.tails) tail.move(true);
        Stereo sum;
        sum.init(8);
        addEdge(p, e, sum, 0, 8);
        return sum.l[7];
    };
    p.cut = &window;
    CHECK(heard(false, false, false) == 0);
    CHECK(heard(true, true, false) == 0);
    CHECK(heard(true, true, true) == 1);
    CHECK(heard(true, false, false) == 1);
    p.cut = nullptr;
    p.cutAhead = &window;
    CHECK(heard(true, true, true) == 0);
    CHECK(heard(true, true, false) == 1);
    CHECK(heard(true, false, false) == 1);
}

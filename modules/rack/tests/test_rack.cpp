// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The rack runtime (docs/specs/rack.md#running): order, cables, feedback, the
// grid's invariance to the host's block, and the host modules.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "restart_check.h"
#include "stock_lookup.h"
#include "supple/rack/host_modules.h"
#include "supple/rack/schedule.h"
#include "supple/rack/stock.h"

using namespace supple::rack;

namespace {

struct FixedClock final : Clock {
    supple::script::Transport t;
    double rate = 48000.0;
    std::int64_t origin = 0;
    supple::script::Transport transport(std::int64_t position) override {
        supple::script::Transport x = t;
        if (t.playing) x.beats = t.beats + (position - origin) * t.tempo / 60.0 / rate;
        return x;
    }
};

std::shared_ptr<const ModuleType> vcaType() {
    static const auto t = ModuleType::fromCode(
        std::shared_ptr<const sd::Code>(&test::stock("vca"), [](const sd::Code*) {}),
        Origin::Stock);
    return t;
}

// Transport's beat output into a VCA's input, the VCA into Out: renders a
// gate pattern into floats.
struct Rig {
    std::unique_ptr<Instance> transport, vca, out;
    std::unique_ptr<Schedule> schedule;
    explicit Rig(ParamCurve* level = nullptr) {
        Instance::Setup setup;
        transport = host::make(host::transportType(), setup);
        vca = Instance::make(vcaType(), setup);
        out = host::make(host::outType(), setup);
        Patch p;
        p.modules = {
            {1, transport.get(), false, {}}, {2, vca.get(), false, {}}, {3, out.get(), false, {}}};
        if (level) p.modules[1].automation.emplace_back(0, level);
        p.cables = {{0, 6, 1, false, 0, 1.0},   // beat phase -> vca in
                    {1, 0, 2, false, 0, 1.0}};  // vca out -> out l
        std::string error;
        schedule = Schedule::build(p, &error);
        REQUIRE_MESSAGE(schedule, error);
    }
    std::vector<float> render(int frames, int block, FixedClock& clock, std::int64_t origin = 0) {
        std::vector<float> l(static_cast<std::size_t>(frames), 0.0f), r = l;
        auto* o = static_cast<host::Out*>(out->host());
        for (int at = 0; at < frames; at += block) {
            const int n = std::min(block, frames - at);
            o->bind(l.data() + at, r.data() + at);
            schedule->process(origin + at, n, clock);
        }
        return l;
    }
};

}  // namespace

TEST_CASE("rack: modules run in cable order and Out takes the audio") {
    Rig rig;
    CHECK(rig.schedule->steps().size() == 3);
    FixedClock clock;
    clock.t.playing = true;
    clock.t.tempo = 120;
    const std::vector<float> l = rig.render(48000, 64, clock);
    // The beat phase ramps 0..1 every half second at 120 BPM.
    CHECK(l[6000] == doctest::Approx(0.25).epsilon(1e-3));
    CHECK(l[23999] == doctest::Approx(1.0).epsilon(1e-3));

    // Add a cable to the steady level knob, then return to the old
    // schedule with the same live instances. No modulation may leak back.
    auto patch = rig.schedule->patch();
    patch.cables.push_back({0, 6, 1, true, 0, -12.0});
    auto original = std::move(rig.schedule);
    rig.schedule = Schedule::build(patch);
    REQUIRE(rig.schedule);
    rig.render(32, 32, clock, 12000);
    CHECK(rig.vca->paramMember(0).at(0) == doctest::Approx(-6.0));
    rig.schedule = std::move(original);
    CHECK(rig.render(32, 32, clock, 12000).front() == doctest::Approx(0.5));
}

TEST_CASE("rack: the output does not depend on the host's block") {
    FixedClock clock;
    clock.t.playing = true;
    clock.t.tempo = 133;
    Rig a, b, c;
    const auto x = a.render(20000, 1024, clock);
    const auto y = b.render(20000, 7, clock);
    const auto z = c.render(20000, 333, clock);
    CHECK(x == y);
    CHECK(x == z);
}

namespace {
struct LevelCurve final : ParamCurve {
    double offset = 0;
    int calls = 0;
    bool offGrid = false;
    double at(std::int64_t position) override {
        ++calls;
        offGrid |= position % kGrid != 0;
        return -20.0 + offset + static_cast<double>(position) * 0.0002;
    }
};
}  // namespace

TEST_CASE("rack: smoothed automation holds across host block fragments" *
          doctest::description("rt")) {
    for (std::int64_t origin : {0, 7, -7}) {
        INFO("origin " << origin);
        FixedClock clock;
        clock.t.playing = true;
        clock.t.tempo = 133;
        LevelCurve a, b;
        Rig large(&a), small(&b);
        const auto x = large.render(20000, 1024, clock, origin);
        const auto y = small.render(20000, 37, clock, origin);
        CHECK(x == y);
        CHECK_FALSE(a.offGrid);
        CHECK_FALSE(b.offGrid);
        CHECK(a.calls == b.calls);
    }
}

TEST_CASE("rack: automation resamples after a locate within the same grid interval" *
          doctest::description("rt")) {
    LevelCurve curve;
    Rig rig(&curve);
    FixedClock clock;
    rig.schedule->process(0, 7, clock);
    CHECK(rig.vca->paramMember(0).value() == -20.0);
    curve.offset = 10;
    rig.schedule->process(7, 0, clock);
    rig.schedule->process(7, 1, clock);  // contiguous: hold this interval's target
    CHECK(rig.vca->paramMember(0).value() == -20.0);
    CHECK(curve.calls == 1);
    rig.schedule->process(13, 1, clock);  // locate: sample the containing interval again
    CHECK(rig.vca->paramMember(0).value() == -10.0);
    CHECK(curve.calls == 2);
    CHECK_FALSE(curve.offGrid);
}

// A locate's restart: every stock module, restarted on the audio thread
// after playing, plays again as when new. Under rtsan, restart() is
// checked not to allocate, free or lock.
TEST_CASE("rack: a restart gives every stock module its prepared state back" *
          doctest::description("rt")) {
    int restarted = 0;
    for (const StockModule* m : stockModules()) {
        INFO(m->name);
        restarted += test::replaysAfterRestart(m->code, Origin::Stock);
    }
    CHECK(restarted > 40);
}

TEST_CASE("rack: a loop runs frame by frame with one frame of delay") {
    Instance::Setup setup;
    auto a = Instance::make(vcaType(), setup);
    auto b = Instance::make(vcaType(), setup);
    auto in = host::make(host::inType(), setup);
    Patch p;
    // in -> a; a -> b; b -> a (feedback: b's id is higher, so a reads it late)
    p.modules = {{1, in.get(), false, {}}, {2, a.get(), false, {}}, {3, b.get(), false, {}}};
    p.cables = {{0, 0, 1, false, 0, 1.0}, {1, 0, 2, false, 0, 1.0}, {2, 0, 1, false, 0, 1.0}};
    a->setParam(0, -6.0);  // level: the loop decays
    b->setParam(0, -6.0);
    auto s = Schedule::build(p);
    REQUIRE(s);
    CHECK(s->feedback(2));
    CHECK_FALSE(s->feedback(1));
    std::vector<float> impulse(64, 0.0f), silent(64, 0.0f);
    impulse[0] = 1.0f;
    static_cast<host::In*>(in->host())->bind(impulse.data(), silent.data());
    FixedClock clock;
    s->process(0, 32, clock);
    const double g = std::pow(10.0, -6.0 / 20.0);
    const double* out = s->output(2, 0);  // b's output
    // a(0) = g, b(0) = g^2; a(1) = g * b(0), b(1) = g^4 ...
    CHECK(out[0] == doctest::Approx(g * g));
    CHECK(out[1] == doctest::Approx(g * g * g * g));
}

TEST_CASE("rack: Notes turns MIDI into poly pitch and gates") {
    Instance::Setup setup;
    auto notes = host::make(host::notesType(), setup);
    Patch p;
    p.modules = {{1, notes.get(), false, {}}};
    auto s = Schedule::build(p);
    REQUIRE(s);
    std::vector<host::MidiEvent> events = {
        {0, 0x90, 72, 100}, {10, 0x90, 55, 64}, {20, 0x80, 72, 0}};
    static_cast<host::Notes*>(notes->host())->bind(events);
    FixedClock clock;
    s->process(0, 32, clock);
    CHECK(s->outputChannels(0, 0) == 8);
    const double* pitch = s->output(0, 0);
    const double* gate = s->output(0, 1);
    CHECK(pitch[5] == doctest::Approx(1.0));                 // C5: an octave up
    CHECK(pitch[kGrid + 15] == doctest::Approx(-5.0 / 12));  // G3 on channel 1
    CHECK(gate[19] == 1.0);
    CHECK(gate[21] == 0.0);
    CHECK(gate[kGrid + 21] == 1.0);
}

TEST_CASE("rack: Transport's clock counts the divisions") {
    Instance::Setup setup;
    auto transport = host::make(host::transportType(), setup);
    transport->setParam(0, 4);  // 1/16
    Patch p;
    p.modules = {{1, transport.get(), false, {}}};
    auto s = Schedule::build(p);
    REQUIRE(s);
    FixedClock clock;
    clock.t.playing = true;
    clock.t.tempo = 120;  // a sixteenth is 6000 frames
    int rises = 0;
    double last = 0;
    for (int at = 0; at < 48000; at += 32) {
        s->process(at, 32, clock);
        const double* c = s->output(0, 4);
        for (int i = 0; i < 32; ++i) {
            if (c[i] >= 0.5 && last < 0.5) ++rises;
            last = c[i];
        }
    }
    CHECK(rises == 8);  // one second: eight sixteenths, the first at 0
}

TEST_CASE("rack: Transport triggers once at each bar and beat, on the grid or off it") {
    // The timeline's bars: barStart is the bar the grid interval starts in.
    struct BarClock final : Clock {
        double rate = 48000, tempo = 120, bar = 4;
        int numerator = 4;
        supple::script::Transport transport(std::int64_t position) override {
            supple::script::Transport t;
            t.playing = true;
            t.tempo = tempo;
            t.beats = static_cast<double>(position) * tempo / 60.0 / rate;
            t.timeSigNumerator = numerator;
            t.timeSigDenominator = 4;
            t.barStart = std::floor(t.beats / bar + 1e-12) * bar;
            return t;
        }
    };
    struct Case {
        double rate, tempo;
        int numerator;
    };
    // At 120 bpm and 48 kHz every bar line falls on the 32-frame grid, at 123 none
    // after the first; at 16 kHz a trigger is shorter than a grid interval.
    for (const Case k : {Case{48000, 120, 4}, Case{48000, 123, 4}, Case{44100, 120, 4},
                         Case{48000, 120, 1}, Case{16000, 123, 3}}) {
        CAPTURE(k.rate);
        CAPTURE(k.tempo);
        CAPTURE(k.numerator);
        Instance::Setup setup;
        setup.sampleRate = k.rate;
        auto transport = host::make(host::transportType(), setup);
        Patch p;
        p.modules = {{1, transport.get(), false, {}}};
        auto s = Schedule::build(p);
        REQUIRE(s);
        BarClock clock;
        clock.rate = k.rate;
        clock.tempo = k.tempo;
        clock.numerator = k.numerator;
        clock.bar = k.numerator;
        const double beatFrames = k.rate * 60.0 / k.tempo;
        std::vector<int> bars, beats;
        double lastBar = 0, lastBeat = 0;
        const int frames = static_cast<int>(beatFrames * 12.5) / kGrid * kGrid;
        for (int at = 0; at < frames; at += kGrid) {
            s->process(at, kGrid, clock);
            const double *bar = s->output(0, 2), *beat = s->output(0, 3);
            for (int i = 0; i < kGrid; ++i) {
                if (bar[i] >= 0.5 && lastBar < 0.5) bars.push_back(at + i);
                if (beat[i] >= 0.5 && lastBeat < 0.5) beats.push_back(at + i);
                lastBar = bar[i];
                lastBeat = beat[i];
            }
        }
        REQUIRE(beats.size() == 13);
        REQUIRE(bars.size() == static_cast<std::size_t>(12 / k.numerator + 1));
        for (std::size_t b = 0; b < beats.size(); ++b)
            CHECK(std::abs(beats[b] - static_cast<double>(b) * beatFrames) <= 1.0);
        for (std::size_t b = 0; b < bars.size(); ++b)
            CHECK(bars[b] == beats[b * static_cast<std::size_t>(k.numerator)]);
    }
}

namespace {
// A module whose one output is the constant it is given.
class Constant final : public HostModule {
  public:
    double value = 0;
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& out = ctx.instance->outputMember(0);
        out.setChannels(1);
        for (int f = 0; f < ctx.frames; ++f) out[0][f] = value;
    }
};
std::unique_ptr<Instance> constant(Constant*& module) {
    sd::InfoModel info;
    info.id = "test.rack.constant";
    info.name = "Constant";
    sd::PortModel out;
    out.key = "out";
    out.output = true;
    auto host = std::make_unique<Constant>();
    module = host.get();
    return Instance::make(ModuleType::host(info, {}, {out}), std::move(host), {});
}
}  // namespace

TEST_CASE("rack: a sample that is not finite, or past any signal, leaves a module as 0" *
          doctest::description("rt")) {
    Constant* source = nullptr;
    auto from = constant(source);
    auto vca = Instance::make(vcaType(), {});
    Patch p;
    p.modules = {{1, from.get(), false, {}}, {2, vca.get(), false, {}}};
    p.cables = {{0, 0, 1, false, 0, 1.0}};
    auto s = Schedule::build(p);
    REQUIRE(s);
    FixedClock clock;
    const auto heard = [&](double value) {
        source->value = value;
        s->process(0, kGrid, clock);
        return std::pair{s->output(0, 0)[7], s->output(1, 0)[7]};
    };
    const double inf = std::numeric_limits<double>::infinity();
    for (const double bad : {std::nan(""), inf, -inf, 1e40, -1e40}) {
        CAPTURE(bad);
        CHECK(heard(bad) == std::pair{0.0, 0.0});
    }
    const auto loud = heard(1e6);  // far past any signal's level, and left alone
    CHECK(loud.first == 1e6);
    CHECK(loud.second != 0.0);
}

namespace {
// A slow wave whose samples are now and then `bad` instead.
class Faulty final : public HostModule {
  public:
    double bad = 0.0;
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& out = ctx.instance->outputMember(0);
        out.setChannels(2);
        for (int f = 0; f < ctx.frames; ++f) {
            const std::int64_t at = ctx.position + f;
            for (int c = 0; c < 2; ++c)
                out[c][f] = at % 211 < 3 ? bad : std::sin(0.03 * static_cast<double>(at) + c);
        }
    }
};

// What a stock module plays with the wave in all its inputs, and with its
// first output fed back into the first of them.
std::vector<double> playFaulty(const sd::Code& code, double bad, bool loop) {
    sd::InfoModel info;
    info.id = "test.rack.faulty";
    info.name = "Faulty";
    sd::PortModel out;
    out.key = "out";
    out.output = true;
    auto host = std::make_unique<Faulty>();
    host->bad = bad;
    auto from = Instance::make(ModuleType::host(info, {}, {out}), std::move(host), {});
    const auto type = ModuleType::fromCode(
        std::shared_ptr<const sd::Code>(&code, [](const sd::Code*) {}), Origin::Stock);
    REQUIRE(type);
    auto module = Instance::make(type, {});
    Patch p;
    p.modules = {{1, from.get(), false, {}}, {2, module.get(), false, {}}};
    for (int i = 0; i < static_cast<int>(type->inputs().size()); ++i)
        p.cables.push_back({0, 0, 1, false, i, 1.0});
    if (loop) p.cables.push_back({1, 0, 1, false, 0, 1.0});
    auto s = Schedule::build(p);
    REQUIRE(s);
    FixedClock clock;
    clock.t.playing = true;
    std::vector<double> heard;
    for (int block = 0; block < 40; ++block) {
        s->process(block * kGrid, kGrid, clock);
        for (int o = 0; o < static_cast<int>(type->outputs().size()); ++o)
            heard.insert(heard.end(), s->output(1, o),
                         s->output(1, o) + s->outputChannels(1, o) * kGrid);
    }
    return heard;
}
}  // namespace

// So a module's filters and delays need no check of their own: what reaches
// them is finite, and a fault upstream leaves nothing in their memory.
TEST_CASE("rack: every stock module plays a faulty sample upstream as a 0") {
    for (const StockModule* m : stockModules()) {
        CAPTURE(m->name);
        const auto& type = *m->code;
        const bool in = std::any_of(type.ports().begin(), type.ports().end(),
                                    [](const sd::PortModel& p) { return !p.output; });
        const bool out = std::any_of(type.ports().begin(), type.ports().end(),
                                     [](const sd::PortModel& p) { return p.output; });
        if (!in || !out) continue;
        for (const bool loop : {false, true}) {
            CAPTURE(loop);
            const auto expected = playFaulty(type, 0.0, loop);
            for (const double bad : {std::nan(""), std::numeric_limits<double>::infinity()}) {
                CAPTURE(bad);
                CHECK(playFaulty(type, bad, loop) == expected);  // NaN equals nothing
            }
        }
    }
}

TEST_CASE("rack: a knob's telemetry is what its cables make it, in a feedback loop too") {
    for (const bool loop : {false, true}) {
        CAPTURE(loop);
        Constant* source = nullptr;
        auto from = constant(source);
        source->value = 1.0;
        auto in = host::make(host::inType(), {});
        in->watch(true);
        Patch p;
        p.modules = {{1, from.get(), false, {}}, {2, in.get(), false, {}}};
        p.cables = {{0, 0, 1, true, 0, -6.0}};                  // the level, 6 dB down
        if (loop) p.cables.push_back({1, 1, 1, true, 0, 0.0});  // its own output into it
        auto s = Schedule::build(p);
        REQUIRE(s);
        FixedClock clock;
        s->process(0, 4096, clock);
        Telemetry t;
        REQUIRE(in->readTelemetry(t));
        CHECK(t.params[0] == doctest::Approx(-6.0));
    }
}

namespace {
class PolyLevel final : public HostModule {
  public:
    double level = -0.75;
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& out = ctx.instance->outputMember(0);
        out.setChannels(2);
        for (int f = 0; f < ctx.frames; ++f) {
            out[0][f] = 0.0;
            out[1][f] = level;
        }
    }
};
}  // namespace

TEST_CASE("rack: output levels cover every poly channel without a telemetry watch" *
          doctest::description("rt")) {
    sd::InfoModel info;
    info.id = "com.example.poly-level";
    info.name = "Poly level";
    sd::PortModel out;
    out.key = out.name = "out";
    out.output = true;
    auto host = std::make_unique<PolyLevel>();
    auto* source = host.get();
    auto instance = Instance::make(ModuleType::host(info, {}, {out}), std::move(host), {});
    REQUIRE(instance);
    CHECK_FALSE(instance->watched());
    CHECK(instance->outputLevel(0) == 0.0f);
    CHECK(instance->outputLevel(-1) == 0.0f);
    CHECK(instance->outputLevel(1) == 0.0f);
    Patch patch;
    patch.modules = {{1, instance.get(), false, {}}};
    auto schedule = Schedule::build(patch);
    REQUIRE(schedule);
    FixedClock clock;
    schedule->process(0, 37, clock);
    CHECK(instance->outputLevel(0) == 0.75f);
    CHECK(instance->outputLevel(0) == 0.75f);  // reading never consumes it
    CHECK(schedule->output(0, 0)[0] == 0.0);
    CHECK(schedule->output(0, 0)[kGrid] == -0.75);
    source->level = 2.0;
    instance->watch(true);
    schedule->process(37, 37, clock);
    CHECK(instance->outputLevel(0) == 2.0f);
    source->level = 0.0;
    instance->watch(false);
    schedule->process(74, 37, clock);
    CHECK(instance->outputLevel(0) == 0.0f);
    source->level = -0.25;
    schedule->process(111, 37, clock);
    CHECK(instance->outputLevel(0) == 0.25f);
    instance->reset();
    CHECK(instance->outputLevel(0) == 0.0f);
}

namespace {
class NoteSignal final : public HostModule {
  public:
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& pitch = ctx.instance->outputMember(0);
        auto& gate = ctx.instance->outputMember(1);
        auto& velocity = ctx.instance->outputMember(2);
        pitch.setChannels(1);
        gate.setChannels(2);
        velocity.setChannels(1);
        for (int i = 0; i < ctx.frames; ++i) {
            const auto at = ctx.position + i;
            pitch[0][i] = at < 10 ? 0.5 : 4.0;  // note-offs retain their rise's pitch
            gate[0][i] = at < 5 || at >= 12 ? 0.249 : at == 5 ? 0.5 : 0.3;
            gate[1][i] = at >= 8 && at < 20 ? 1.0 : 0.0;
            velocity[0][i] = 0.5;
        }
    }
};
}  // namespace

TEST_CASE("rack: Note Out shares capture rules, latches its notes and ends them on locate" *
          doctest::description("rt")) {
    sd::InfoModel info;
    info.id = "com.example.note-signal";
    info.name = "Note signal";
    std::vector<sd::PortModel> ports(3);
    for (int k = 0; k < 3; ++k) {
        ports[static_cast<std::size_t>(k)].key = k == 0 ? "pitch" : k == 1 ? "gate" : "velocity";
        ports[static_cast<std::size_t>(k)].name = ports[static_cast<std::size_t>(k)].key;
        ports[static_cast<std::size_t>(k)].output = true;
    }
    auto signal =
        Instance::make(ModuleType::host(info, {}, ports), std::make_unique<NoteSignal>(), {});
    CHECK(host::notesOutType()->problems().empty());
    auto output = host::make(host::notesOutType(), {});
    REQUIRE(output);
    output->setParam(0, 3);
    auto* notes = static_cast<host::NotesOut*>(output->host());
    Patch patch;
    patch.modules = {{1, signal.get(), false, {}}, {2, output.get(), false, {}}};
    patch.cables = {{0, 0, 1, false, 0, 1}, {0, 1, 1, false, 1, 1}, {0, 2, 1, false, 2, 1}};
    SUBCASE("connected mono velocity is shared by the voices") {}
    SUBCASE("unconnected velocity defaults to 96") { patch.cables.pop_back(); }
    auto schedule = Schedule::build(patch);
    REQUIRE(schedule);
    FixedClock clock;
    clock.t.playing = true;
    std::array<host::NotesOut::Event, 128> events{};
    std::size_t count = 0;
    notes->bind(events, count);
    schedule->process(0, 37, clock);
    REQUIRE(count == 4);
    CHECK(events[0].midi.frame == 5);
    CHECK(events[0].midi.status == 0x92);
    CHECK(events[0].midi.data1 == 66);
    CHECK(events[0].midi.data2 == (patch.cables.size() == 3 ? 64 : 96));
    CHECK(events[1].midi.frame == 8);
    CHECK(events[1].voice == 1);
    CHECK(events[2].midi.frame == 12);
    CHECK(events[2].midi.status == 0x82);
    CHECK(events[2].midi.data1 == 66);
    CHECK(events[3].midi.frame == 20);
    CHECK(host::noteKey(-100) == 0);
    CHECK(host::noteKey(100) == 127);
    CHECK(host::noteVelocity(-1, true) == 1);
    CHECK(host::noteVelocity(2, true) == 127);
    // A locate while gates are high ends them, then starts the held gate anew.
    notes->bind(events, count);
    schedule->process(5, 4, clock);
    REQUIRE(count == 2);
    output->setParam(0, 7);  // held notes still end on channel 3
    notes->endAll();
    notes->bind(events, count);
    schedule->process(9, 1, clock);
    REQUIRE(count == 3);
    CHECK(events[0].midi.status == 0x82);
    CHECK(events[1].midi.status == 0x82);
    CHECK(events[2].midi.status == 0x96);
    clock.t.playing = false;
    notes->bind(events, count);
    schedule->process(10, 4, clock);
    REQUIRE(count == 1);
    CHECK(events[0].midi.status == 0x86);
    notes->bind(events, count);
    schedule->process(14, 4, clock);
    CHECK(count == 0);
    // Unless someone plays there.
    notes->hear(true);
    notes->bind(events, count);
    schedule->process(18, 1, clock);
    REQUIRE(count == 1);
    CHECK(events[0].midi.status == 0x96);
    notes->hear(false);
    notes->bind(events, count);
    schedule->process(19, 1, clock);
    REQUIRE(count == 1);
    CHECK(events[0].midi.status == 0x86);
}

namespace {
// A note held from frame 5 to 100 whose pressure is its frame's number, and one from 10 on.
class PressedSignal final : public HostModule {
  public:
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& gate = ctx.instance->outputMember(0);
        auto& pressure = ctx.instance->outputMember(1);
        gate.setChannels(2);
        pressure.setChannels(2);
        for (int i = 0; i < ctx.frames; ++i) {
            const auto at = ctx.position + i;
            gate[0][i] = at >= 5 && at < 100 ? 1.0 : 0.0;
            gate[1][i] = at >= 10 ? 1.0 : 0.0;
            pressure[0][i] = double(at) / 127.0;
            pressure[1][i] = 7.0;  // held to the range
        }
    }
};
}  // namespace

TEST_CASE("rack: Note Out sends the pressure of each held note, however the blocks are cut" *
          doctest::description("rt")) {
    sd::InfoModel info;
    info.id = "com.example.pressed-signal";
    info.name = "Pressed signal";
    std::vector<sd::PortModel> ports(2);
    ports[0].key = ports[0].name = "gate";
    ports[1].key = ports[1].name = "pressure";
    ports[0].output = ports[1].output = true;
    using Told = std::vector<std::array<int, 4>>;  // frame, status, key, value
    const auto play = [&](bool cable, int block) {
        auto signal = Instance::make(ModuleType::host(info, {}, ports),
                                     std::make_unique<PressedSignal>(), {});
        auto output = host::make(host::notesOutType(), {});
        REQUIRE(output);
        auto* notes = static_cast<host::NotesOut*>(output->host());
        Patch patch;
        patch.modules = {{1, signal.get(), false, {}}, {2, output.get(), false, {}}};
        patch.cables = {{0, 0, 1, false, 1, 1}};
        if (cable) patch.cables.push_back({0, 1, 1, false, 3, 1});
        auto schedule = Schedule::build(patch);
        REQUIRE(schedule);
        FixedClock clock;
        clock.t.playing = true;
        std::array<host::NotesOut::Event, 128> events{};
        std::size_t count = 0;
        Told told;
        for (int at = 0; at < 120; at += block) {
            const int frames = std::min(block, 120 - at);
            notes->bind(events, count);
            schedule->process(at, frames, clock);
            for (const auto& e : std::span(events).first(count))
                told.push_back({at + int(e.midi.frame), e.midi.status, e.midi.data1, e.midi.data2});
        }
        CHECK(notes->held()[1].pressure == (cable ? 127 : 0));
        return told;
    };
    const Told want{{5, 0x90, 60, 96},  {6, 0xa0, 60, 6},   {10, 0x90, 60, 96}, {11, 0xa0, 60, 127},
                    {32, 0xa0, 60, 32}, {64, 0xa0, 60, 64}, {96, 0xa0, 60, 96}, {100, 0x80, 60, 0}};
    for (const int block : {1, 7, 32, 120}) {
        CAPTURE(block);
        CHECK(bool(play(true, block) == want));
        CHECK(bool(play(false, block) == Told{want[0], want[2], want[7]}));
    }
}

namespace {

// The Transport's sixteenths into a Clock Tree and an Arpeggio, another Clock
// Tree on the song without a cable, and one clocked by the notes alone.
struct TimeRig {
    std::vector<std::unique_ptr<Instance>> modules;
    std::unique_ptr<Schedule> schedule;
    FixedClock clock;
    static constexpr int kTree = 1, kArpeggio = 2, kSongTree = 3, kNoteTree = 4, kNotes = 5;

    // `loop`: the first tree is in a feedback loop, which runs frame by frame.
    explicit TimeRig(bool loop = false) {
        const auto stock = [](const char* name) {
            return ModuleType::fromCode(
                std::shared_ptr<const sd::Code>(&test::stock(name), [](const sd::Code*) {}),
                Origin::Stock);
        };
        const Instance::Setup setup;
        modules.push_back(host::make(host::transportType(), setup));
        modules.push_back(Instance::make(stock("divider"), setup));
        modules.push_back(Instance::make(stock("arpeggio"), setup));
        modules.push_back(Instance::make(stock("divider"), setup));
        modules.push_back(Instance::make(stock("divider"), setup));
        modules.push_back(host::make(host::notesType(), setup));
        modules[0]->setParam(0, 4);  // sixteenths
        modules[kArpeggio]->setParam(modules[kArpeggio]->type().param("length"), 2000);
        Patch p;
        for (std::size_t m = 0; m < modules.size(); ++m)
            p.modules.push_back({static_cast<std::uint32_t>(m + 1), modules[m].get(), false, {}});
        p.cables = {{0, 4, kTree, false, 0, 1.0},
                    {0, 4, kArpeggio, false, 3, 1.0},
                    {kNotes, 1, kNoteTree, false, 0, 1.0}};
        if (loop) p.cables.push_back({kTree, 4, kTree, true, 1, 0.0});
        std::string error;
        schedule = Schedule::build(p, &error);
        REQUIRE_MESSAGE(schedule, error);
        REQUIRE(modules[kArpeggio]->type().input("clock") == 3);
        clock.t.playing = true;
        clock.t.tempo = 120;  // a sixteenth is 6000 frames
    }
    // The first channel of each output, by module, from `from` on.
    using Played = std::vector<std::vector<std::vector<double>>>;
    Played play(std::int64_t from, int frames) {
        Played out(modules.size());
        for (std::size_t m = 0; m < modules.size(); ++m)
            out[m].resize(modules[m]->type().outputs().size());
        for (int at = 0; at < frames; at += kGrid) {
            const int n = std::min(kGrid, frames - at);
            schedule->process(from + at, n, clock);
            for (std::size_t m = 0; m < modules.size(); ++m)
                for (std::size_t o = 0; o < out[m].size(); ++o) {
                    const double* x = schedule->output(static_cast<int>(m), static_cast<int>(o));
                    out[m][o].insert(out[m][o].end(), x, x + n);
                }
        }
        return out;
    }
    void restart() {
        for (auto& m : modules) m->restart();
        schedule->restart();
    }
    double last(int module, int output) const {
        return schedule->output(module, output)[kGrid - 1];
    }
};

}  // namespace

TEST_CASE("rack: a rewind takes what keeps time with the song to its first step" *
          doctest::description("rt")) {
    for (const bool loop : {false, true}) {
        CAPTURE(loop);
        TimeRig played(loop), fresh(loop);
        played.play(0, 5 * 6000 + 3200);
        played.schedule->rewind();
        fresh.restart();
        // From another place, on a tick and between two, what the song clocks is as
        // if it began there: its gates at once, but that an open one closes for a
        // frame, and with the first tick all of it. What reads its place in the song
        // is right with the next step.
        for (const std::int64_t from : {96000, 115200}) {
            CAPTURE(from);
            const auto a = played.play(from, 40000), b = fresh.play(from, 40000);
            for (const int module : {0, TimeRig::kTree, TimeRig::kArpeggio, TimeRig::kSongTree}) {
                const auto m = static_cast<std::size_t>(module);
                for (std::size_t o = 0; o < a[m].size(); ++o) {
                    CAPTURE(module);
                    CAPTURE(o);
                    const bool gate =
                        played.modules[m]->type().output(static_cast<int>(o)).signal ==
                        sd::PortModel::Signal::Gate;
                    const auto since = gate && module != TimeRig::kSongTree ? 1 : 6000;
                    const auto at = std::mismatch(a[m][o].begin() + since, a[m][o].end(),
                                                  b[m][o].begin() + since);
                    CHECK(at.first - a[m][o].begin() == 40000);
                }
            }
            played.schedule->rewind();
            fresh.restart();
        }
    }
}

namespace {

// One module, with the Transport's sixteenths in its Clock (`cabled`) and the notes
// of a player in its In and Write.
struct ClockedRig {
    std::unique_ptr<Instance> transport = host::make(host::transportType(), {}), module,
                              notes = host::make(host::notesType(), {});
    std::unique_ptr<Schedule> schedule;
    FixedClock clock;

    ClockedRig(const char* name, bool cabled) {
        module = Instance::make(
            ModuleType::fromCode(
                std::shared_ptr<const sd::Code>(&test::stock(name), [](const sd::Code*) {}),
                Origin::Stock),
            {});
        transport->setParam(0, 4);
        const ModuleType& type = module->type();
        Patch p;
        p.modules = {{1, transport.get(), false, {}},
                     {2, module.get(), false, {}},
                     {3, notes.get(), false, {}}};
        if (cabled) p.cables.push_back({0, 4, 1, false, type.input("clock"), 1.0});
        if (type.input("write") >= 0)
            p.cables.insert(p.cables.end(), {{2, 0, 1, false, type.input("in"), 1.0},
                                             {2, 1, 1, false, type.input("write"), 1.0}});
        std::string error;
        schedule = Schedule::build(p, &error);
        REQUIRE_MESSAGE(schedule, error);
        clock.t.playing = true;
        clock.t.tempo = 120;
    }
    bool gate(std::size_t output) const {
        return module->type().output(static_cast<int>(output)).signal ==
               sd::PortModel::Signal::Gate;
    }
    // Another schedule of the same patch goes on where this one is.
    void replace() {
        auto next = Schedule::build(schedule->patch());
        REQUIRE(next);
        next->carry(*schedule);
        schedule = std::move(next);
    }
    // Every output's first channel, from `from` on.
    std::vector<std::vector<double>> play(std::int64_t from, int frames) {
        std::vector<std::vector<double>> out(module->type().outputs().size());
        for (int at = 0; at < frames; at += kGrid) {
            schedule->process(from + at, kGrid, clock);
            for (std::size_t o = 0; o < out.size(); ++o) {
                const double* x = schedule->output(1, static_cast<int>(o));
                out[o].insert(out[o].end(), x, x + kGrid);
            }
        }
        return out;
    }
};

}  // namespace

TEST_CASE("rack: what a rewind takes to its first step plays as if it began there" *
          doctest::description("rt")) {
    // Drawing from a seed, walking, a Reset that beats the Clock, one that plays by itself.
    struct Case {
        const char* name;
        bool cabled;
    };
    for (const auto& [name, cabled] :
         {Case{"dice", true}, {"dice", false}, {"walk", false}, {"latch", true}, {"pivot", true}}) {
        CAPTURE(name);
        CAPTURE(cabled);
        for (const std::int64_t from : {96000, 115200}) {  // on a tick and between two
            CAPTURE(from);
            ClockedRig played(name, cabled), fresh(name, cabled);
            const auto before = played.play(0, 7 * 6000 + 3200);
            played.schedule->rewind();
            const auto a = played.play(from, 96000), b = fresh.play(from, 96000);
            const auto tick = static_cast<std::ptrdiff_t>((6000 - from % 6000) % 6000);
            for (std::size_t o = 0; o < a.size(); ++o) {
                CAPTURE(o);
                const auto since = played.gate(o) ? 1 : 24000;
                const auto at =
                    std::mismatch(a[o].begin() + since, a[o].end(), b[o].begin() + since);
                CHECK(at.first - a[o].begin() == 96000);
                // Until then a voltage stays as it was.
                if (!played.gate(o) && tick > 0)
                    CHECK(std::count(a[o].begin(), a[o].begin() + tick, before[o].back()) == tick);
            }
        }
    }
}

TEST_CASE("rack: a schedule that takes over goes on with a rewind" * doctest::description("rt")) {
    ClockedRig one("dice", true);
    one.play(0, 7 * 6000 + 3200);
    one.schedule->rewind();
    const auto waiting = one.play(115200, 3200), then = one.play(118400, 48000);
    for (const bool before : {true, false}) {
        CAPTURE(before);
        ClockedRig other("dice", true);
        other.play(0, 7 * 6000 + 3200);
        if (before) other.replace();  // on the frame of the jump, before it has run
        other.schedule->rewind();
        if (before) other.replace();
        CHECK(other.play(115200, 3200) == waiting);
        if (!before) other.replace();
        CHECK(other.play(118400, 48000) == then);
    }
}

TEST_CASE("rack: a rewind keeps what was played into a module" * doctest::description("rt")) {
    for (const bool cabled : {true, false}) {
        CAPTURE(cabled);
        ClockedRig rig("memory", cabled);
        auto* notes = static_cast<host::Notes*>(rig.notes->host());
        const int gate = rig.module->type().output("gate");
        REQUIRE(gate >= 0);
        const std::vector<host::MidiEvent> on = {{0, 0x90, 60, 100, true, 1}},
                                           off = {{0, 0x80, 60, 0, true, 1}};
        notes->bind(on);
        rig.play(0, kGrid);
        notes->bind(off);
        rig.play(kGrid, kGrid);
        notes->bind({});
        rig.schedule->rewind();
        const auto out = rig.play(96000, 12000)[static_cast<std::size_t>(gate)];
        CHECK(std::count(out.begin(), out.end(), 1.0) > 0);
    }
}

TEST_CASE("rack: a rewind keeps the keys that an arpeggio has latched" *
          doctest::description("rt")) {
    // A Reset by a cable lets go of those that are up.
    for (const bool clocked : {true, false})
        for (const bool asked : {false, true}) {
            CAPTURE(clocked);
            CAPTURE(asked);
            const Instance::Setup setup;
            std::vector<std::unique_ptr<Instance>> modules;
            modules.push_back(host::make(host::transportType(), setup));
            modules.push_back(host::make(host::notesType(), setup));
            modules.push_back(Instance::make(
                ModuleType::fromCode(std::shared_ptr<const sd::Code>(&test::stock("arpeggio"),
                                                                     [](const sd::Code*) {}),
                                     Origin::Stock),
                setup));
            modules[0]->setParam(0, 4);  // sixteenths
            const ModuleType& arpeggio = modules[2]->type();
            modules[2]->setParam(arpeggio.param("latch"), 1);
            Patch p;
            for (std::size_t m = 0; m < modules.size(); ++m)
                p.modules.push_back(
                    {static_cast<std::uint32_t>(m + 1), modules[m].get(), false, {}});
            p.cables = {{1, 0, 2, false, arpeggio.input("chord"), 1.0},
                        {1, 1, 2, false, arpeggio.input("active"), 1.0},
                        {1, 6, 2, false, arpeggio.input("reset"), 1.0}};
            if (clocked) p.cables.push_back({0, 4, 2, false, arpeggio.input("clock"), 1.0});
            std::string error;
            auto schedule = Schedule::build(p, &error);
            REQUIRE_MESSAGE(schedule, error);
            FixedClock clock;
            clock.t.playing = true;
            clock.t.tempo = 120;
            auto* notes = static_cast<host::Notes*>(modules[1]->host());
            std::int64_t at = 0;
            bool high = false;
            const auto steps = [&](int frames) {
                int rises = 0;
                for (int done = 0; done < frames; done += kGrid, at += kGrid) {
                    schedule->process(at, kGrid, clock);
                    notes->bind({});
                    const double* gate = schedule->output(2, arpeggio.output("gate"));
                    for (int i = 0; i < kGrid; ++i) {
                        rises += gate[i] >= 0.5 && !high;
                        high = gate[i] >= 0.5;
                    }
                }
                return rises;
            };
            const std::vector<host::MidiEvent> on = {{0, 0x90, 60, 100, true, 1},
                                                     {0, 0x90, 64, 100, true, 1}},
                                               off = {{0, 0x80, 60, 0, true, 1},
                                                      {0, 0x80, 64, 0, true, 1}},
                                               wheel = {{0, 0xB0, 1, 127, true, 1}};
            notes->bind(on);
            steps(3200);
            notes->bind(off);
            CHECK(steps(24000) == 4);
            schedule->rewind();
            at = 96000;
            CHECK(steps(24000) == 4);
            if (asked) notes->bind(wheel);  // the Reset's cable
            CHECK(steps(24000) == (asked ? 0 : 4));
        }
}

TEST_CASE("rack: a rewind leaves alone what the song does not clock" * doctest::description("rt")) {
    TimeRig rig;
    auto* notes = static_cast<host::Notes*>(rig.modules[TimeRig::kNotes]->host());
    const auto press = [&] {  // one tick of the tree's clock
        const std::vector<host::MidiEvent> on = {{0, 0x90, 60, 100, true, 1}},
                                           off = {{0, 0x80, 60, 0, true, 1}};
        notes->bind(on);
        rig.play(0, kGrid);
        const double pulse = rig.last(TimeRig::kNoteTree, 0);
        notes->bind(off);
        rig.play(0, 10 * kGrid);
        notes->bind({});
        return pulse;
    };
    rig.modules[TimeRig::kNotes]->setParam(0, 1);
    CHECK(press() == 1.0);  // the first in two
    rig.schedule->rewind();
    CHECK(press() == 0.0);
    CHECK(press() == 1.0);
    // One that runs by itself without a cable goes on where it is.
    ClockedRig moved("chaosfield", false), stayed("chaosfield", false);
    moved.play(0, 6400);
    stayed.play(0, 6400);
    moved.schedule->rewind();
    CHECK(moved.play(96000, 6400) == stayed.play(6400, 6400));
}

TEST_CASE("rack: a rewind of a song that stops ends the gates it left open, no more" *
          doctest::description("rt")) {
    TimeRig rig;
    rig.play(0, 2 * 6000 + 640);
    REQUIRE(rig.last(TimeRig::kArpeggio, 1) == 1.0);  // it has no clock to end it
    const double pitch = rig.last(TimeRig::kArpeggio, 0);
    CHECK(pitch != 0.0);
    rig.schedule->rewind();
    rig.clock.t.playing = false;
    rig.play(0, 640);
    CHECK(rig.last(TimeRig::kArpeggio, 1) == 0.0);
    CHECK(rig.last(TimeRig::kArpeggio, 0) == pitch);  // under what rings out
    // Also one whose Reset plays by itself.
    ClockedRig chords("pivot", true);
    chords.play(0, 7 * 6000);
    chords.schedule->rewind();
    chords.clock.t.playing = false;
    const auto out = chords.play(0, 6400);
    const auto gate = static_cast<std::size_t>(chords.module->type().output("gate"));
    CHECK(std::count(out[gate].begin(), out[gate].end(), 0.0) == 6400);
}

TEST_CASE("rack: a tick is heard where the song jumps in the middle of another" *
          doctest::description("rt")) {
    TimeRig rig;
    rig.play(0, kGrid);  // the first tick's trigger is still high
    REQUIRE(rig.last(0, 4) == 1.0);
    rig.schedule->rewind();
    rig.clock.t.beats = 8;  // to another beat, on a tick as well
    rig.schedule->process(0, kGrid, rig.clock);
    CHECK(rig.schedule->output(0, 4)[0] == 0.0);
    CHECK(rig.schedule->output(0, 4)[1] == 1.0);
    CHECK(rig.schedule->output(TimeRig::kTree, 0)[1] == 1.0);  // its first step again
}

TEST_CASE("rack: Notes cuts a source off under the notes of another") {
    const auto gates = [](const Schedule& s, int frame) {
        double total = 0;
        for (int c = 0; c < s.outputChannels(0, 1); ++c) total += s.output(0, 1)[c * kGrid + frame];
        return total;
    };
    for (const int mode : {0, 1, 2, 3, 4, 5}) {
        CAPTURE(mode);
        auto notes = host::make(host::notesType(), {});
        notes->setParam(1, mode);
        Patch p;
        p.modules = {{1, notes.get(), false, {}}};
        auto s = Schedule::build(p);
        REQUIRE(s);
        auto* module = static_cast<host::Notes*>(notes->host());
        FixedClock clock;
        CHECK_FALSE(module->holds(1));
        // A player's note and one of the song, which the mono modes play.
        const int sung = mode == 4 ? 50 : 70;
        const std::vector<host::MidiEvent> both = {
            {0, 0x90, 60, 127, true, 1},
            {1, 0x90, static_cast<std::uint8_t>(sung), 20, false, 0, 5}};
        module->bind(both);
        s->process(0, kGrid, clock);
        CHECK(module->holds(0));
        CHECK(module->holds(1));
        module->cutSource(0);
        CHECK_FALSE(module->holds(0));
        CHECK(module->holds(1));
        module->bind({});
        s->process(kGrid, kGrid, clock);
        const bool mono = mode >= 3;
        CHECK(gates(*s, 0) == (mono ? 0 : 1));  // the player's key starts on the voice it takes
        CHECK(gates(*s, 1) == 1);
        CHECK(s->output(0, 0)[1] == 0.0);
        CHECK(s->output(0, 2)[1] == 1.0);  // its own velocity
        // What the song plays there at once starts too, on whichever voice it gets.
        module->bind(std::span(both).last(1));
        s->process(2 * kGrid, kGrid, clock);
        CHECK(module->holds(0));
        module->cutSource(0);
        const std::vector<host::MidiEvent> next = {
            {0, 0x90, static_cast<std::uint8_t>(sung), 20, false, 0, 6}};
        module->bind(next);
        s->process(3 * kGrid, kGrid, clock);
        if (mode == 1 || mono) CHECK(gates(*s, 0) == (mono ? 0 : 1));
        CHECK(gates(*s, 1) == (mono ? 1 : 2));
        module->cutSource(1);
        CHECK_FALSE(module->holds(1));
        CHECK(module->holds(0));
    }
}

TEST_CASE("rack: Notes plays a note that follows an all-notes-off on the same frame") {
    for (const int mode : {0, 3}) {  // rotate, mono
        CAPTURE(mode);
        auto notes = host::make(host::notesType(), {});
        notes->setParam(1, mode);
        Patch p;
        p.modules = {{1, notes.get(), false, {}}};
        auto s = Schedule::build(p);
        REQUIRE(s);
        auto* module = static_cast<host::Notes*>(notes->host());
        FixedClock clock;
        const std::vector<host::MidiEvent> first = {{0, 0x90, 60, 100}};
        module->bind(first);
        s->process(0, kGrid, clock);
        CHECK(s->output(0, 1)[kGrid - 1] == 1.0);
        const std::vector<host::MidiEvent> next = {{5, 0xB0, 123, 0}, {5, 0x90, 64, 100}};
        module->bind(next);
        s->process(kGrid, kGrid, clock);
        const int channel = mode == 0 ? 1 : 0;  // the next voice in turn, or the one voice
        const double* gate = s->output(0, 1);
        CHECK(gate[4] == 1.0);
        if (mode == 0) CHECK(gate[5] == 0.0);  // the old note's voice
        CHECK(gate[channel * kGrid + 5] == 1.0);
        CHECK(gate[channel * kGrid + kGrid - 1] == 1.0);
        CHECK(s->output(0, 0)[channel * kGrid + 5] == doctest::Approx(4.0 / 12.0));
    }
}

TEST_CASE("rack: Notes puts its controllers at rest where they are all reset") {
    auto notes = host::make(host::notesType(), Instance::Setup{});
    Patch patch;
    patch.modules = {{1, notes.get(), false, {}}};
    auto schedule = Schedule::build(patch);
    REQUIRE(schedule);
    auto* module = static_cast<host::Notes*>(notes->host());
    FixedClock clock;
    // A key held, one that only the pedal holds, and all that Notes hears of controllers.
    const std::vector<host::MidiEvent> moved = {
        {0, 0x90, 60, 100}, {0, 0x90, 64, 100}, {1, 0xB0, 64, 127}, {2, 0x80, 64, 0},
        {2, 0xB0, 1, 127},  {2, 0xE0, 0, 0},    {2, 0xD0, 90, 0},   {2, 0xA0, 60, 127}};
    module->bind(moved);
    schedule->process(0, kGrid, clock);
    const auto at = [&](std::size_t output, int voice, int frame) {
        return schedule->output(0, output)[voice * kGrid + frame];
    };
    CHECK(at(1, 0, kGrid - 1) == 1.0);
    CHECK(at(1, 1, kGrid - 1) == 1.0);
    CHECK(at(3, 0, kGrid - 1) == 1.0);
    CHECK(at(5, 0, kGrid - 1) == -1.0);
    CHECK(at(6, 0, kGrid - 1) == 1.0);
    const std::vector<host::MidiEvent> reset = {{5, 0xB0, 121, 0}};
    module->bind(reset);
    schedule->process(kGrid, kGrid, clock);
    CHECK(at(6, 0, 4) == 1.0);
    CHECK(at(6, 0, 5) == 0.0);
    CHECK(at(5, 0, 5) == 0.0);
    CHECK(at(3, 0, 5) == 0.0);
    CHECK(at(1, 0, 5) == 1.0);  // the key is down still
    CHECK(at(1, 1, 5) == 0.0);
    schedule->process(2 * kGrid, kGrid, clock);
}

TEST_CASE("rack: Notes keeps equal-pitch MIDI sources independent in every allocation mode") {
    for (int mode = 0; mode < 6; ++mode) {
        CAPTURE(mode);
        auto notes = host::make(host::notesType(), Instance::Setup{});
        notes->setParam(1, mode);
        Patch patch;
        patch.modules = {{1, notes.get(), false, {}}};
        auto schedule = Schedule::build(patch);
        REQUIRE(schedule);
        std::array<host::MidiEvent, 5> events{{{0, 0x90, 60, 100, false, 11, 7},
                                               {1, 0x90, 60, 80, false, 12, 8},
                                               {2, 0xA0, 60, 127, false, 12, -1},
                                               {10, 0x80, 60, 0, false, 11, 7},
                                               {20, 0x80, 60, 0, false, 12, 8}}};
        static_cast<host::Notes*>(notes->host())->bind(events);
        FixedClock clock;
        schedule->process(0, 32, clock);
        const auto* gate = schedule->output(0, 1);
        auto gates = [&](int frame) {
            double total = 0;
            for (int voice = 0; voice < schedule->outputChannels(0, 1); ++voice)
                total += gate[voice * kGrid + frame];
            return total;
        };
        CHECK(gates(5) == (mode >= 3 ? 1 : 2));
        // A key's pressure presses the note of its own source.
        double pressure = 0;
        for (int voice = 0; voice < schedule->outputChannels(0, 3); ++voice)
            pressure += schedule->output(0, 3)[voice * kGrid + 5];
        CHECK(pressure == 1);
        CHECK(gates(15) == 1);
        CHECK(gates(25) == 0);
    }
}

TEST_CASE("rack: Notes knows a note held through an edit of the song by its id") {
    for (int mode = 0; mode < 6; ++mode) {
        CAPTURE(mode);
        auto notes = host::make(host::notesType(), Instance::Setup{});
        notes->setParam(1, mode);
        Patch patch;
        patch.modules = {{1, notes.get(), false, {}}};
        auto schedule = Schedule::build(patch);
        REQUIRE(schedule);
        auto* module = static_cast<host::Notes*>(notes->host());
        const auto sum = [&](int port) {
            double total = 0;
            for (int voice = 0; voice < schedule->outputChannels(0, port); ++voice)
                total += schedule->output(0, port)[voice * kGrid + kGrid - 1];
            return total;
        };
        const bool mono = mode >= 3;
        // Two notes of the song and a player's between them.
        const std::array<host::MidiEvent, 3> struck{{{0, 0x90, 60, 100, false, 0, 5},
                                                     {1, 0x90, 48, 100, true, 1},
                                                     {2, 0x90, 62, 100, false, 0, 6}}};
        FixedClock clock;
        module->bind(struck);
        schedule->process(0, kGrid, clock);
        CHECK(sum(1) == (mono ? 1 : 3));
        // The song has the second one still.
        module->endOthers(std::array{6});
        module->bind({});
        schedule->process(kGrid, kGrid, clock);
        CHECK(sum(1) == (mono ? 1 : 2));
        CHECK(module->holds(0));
        // Written elsewhere now, it keeps the key that it sounds with, and its pressure and its end
        // come to it. (With the lowest key the player's note sounds.)
        const std::array<host::MidiEvent, 1> pressed{{{0, 0xA0, 65, 127, false, 0, 6}}};
        module->bind(pressed);
        schedule->process(2 * kGrid, kGrid, clock);
        CHECK(sum(3) == (mode == 4 ? 0 : 1));
        const std::array<host::MidiEvent, 1> ended{{{0, 0x80, 65, 0, false, 0, 6}}};
        module->bind(ended);
        schedule->process(3 * kGrid, kGrid, clock);
        CHECK_FALSE(module->holds(0));
        CHECK(module->holds(1));
        CHECK(sum(1) == 1);
    }
}

TEST_CASE("rack: Notes source off releases the track while preserving route inputs") {
    for (int mode : {0, 3, 4, 5}) {
        CAPTURE(mode);
        auto notes = host::make(host::notesType(), Instance::Setup{});
        notes->setParam(1, mode);
        auto* input = static_cast<host::Notes*>(notes->host());
        input->trackInput(1);
        Patch patch;
        patch.modules = {{1, notes.get(), false, {}}};
        auto schedule = Schedule::build(patch);
        REQUIRE(schedule);
        std::array<host::MidiEvent, 2> events{
            {{0, 0x90, 60, 100, false, 12, 8}, {1, 0x90, 60, 80, false, 0, 3}}};
        input->bind(events);
        FixedClock clock;
        schedule->process(0, 32, clock);
        input->bind({});
        input->trackInput(UINT64_MAX);
        schedule->process(32, 32, clock);
        double gates = 0;
        for (int voice = 0; voice < schedule->outputChannels(0, 1); ++voice)
            gates += schedule->output(0, 1)[voice * kGrid + 5];
        CHECK(gates == 1);
        input->retainRoutes({});
        schedule->process(64, 32, clock);
        gates = 0;
        for (int voice = 0; voice < schedule->outputChannels(0, 1); ++voice)
            gates += schedule->output(0, 1)[voice * kGrid + 5];
        CHECK(gates == 0);
    }
}

namespace {
// Transport's beat phase into Mod Out's third input; renders the values the
// host reads, block by block.
struct ModRig {
    std::unique_ptr<Instance> transport, mod;
    std::unique_ptr<Schedule> schedule;
    ModRig() {
        Instance::Setup setup;
        transport = host::make(host::transportType(), setup);
        mod = host::make(host::modOutType(), setup);
        REQUIRE(mod);
        Patch p;
        p.modules = {{1, transport.get(), false, {}}, {2, mod.get(), false, {}}};
        p.cables = {{0, 6, 1, false, 2, 1.0}};  // beat phase -> in_3
        std::string error;
        schedule = Schedule::build(p, &error);
        REQUIRE_MESSAGE(schedule, error);
    }
    std::vector<double> render(int frames, int block, FixedClock& clock, std::int64_t origin) {
        std::vector<double> v(static_cast<std::size_t>(frames), -9.0);
        auto* m = static_cast<host::ModOut*>(mod->host());
        for (int at = 0; at < frames; at += block) {
            const int n = std::min(block, frames - at);
            host::ModOut::Buffers buffers{};
            buffers[2] = v.data() + at;
            m->bind(buffers);
            schedule->process(origin + at, n, clock);
        }
        return v;
    }
};
}  // namespace

TEST_CASE("rack: Mod Out holds each input's value from grid point to grid point" *
          doctest::description("rt")) {
    for (std::int64_t origin : {std::int64_t{0}, std::int64_t{5}, std::int64_t{-37}}) {
        CAPTURE(origin);
        FixedClock clock;
        clock.t.playing = true;
        clock.t.tempo = 97;
        clock.origin = origin;
        ModRig a, b, c;
        const auto x = a.render(9000, 1024, clock, origin);
        const auto y = b.render(9000, 7, clock, origin);
        const auto z = c.render(9000, 333, clock, origin);
        CHECK(x == y);  // the same whatever the host's block
        CHECK(x == z);
        // Constant inside each grid interval of the timeline, and the beat
        // phase at the interval's first frame.
        for (std::size_t i = 0; i < x.size(); ++i) {
            const std::int64_t position = origin + static_cast<std::int64_t>(i);
            const std::int64_t grid = position - (((position % kGrid) + kGrid) % kGrid);
            const std::size_t first =
                static_cast<std::size_t>(std::max<std::int64_t>(grid - origin, 0));
            if (grid < origin) continue;  // the first interval began before the render
            if (first != i) REQUIRE(x[i] == x[first]);
        }
        CHECK(std::any_of(x.begin(), x.end(), [](double v) { return v > 0.25; }));  // 0.3 of a beat
        CHECK(std::all_of(x.begin(), x.end(), [](double v) { return v >= 0.0 && v <= 1.0; }));
    }
}

TEST_CASE("rack: Mod Out has its value from the first frame of a run, which may come late" *
          doctest::description("rt")) {
    ModRig rig;
    auto* m = static_cast<host::ModOut*>(rig.mod->host());
    FixedClock clock;
    clock.t.playing = true;
    clock.t.tempo = 97;
    clock.origin = 1000;
    const auto at = [&](std::int64_t first, int block) {
        rig.mod->restart();
        rig.schedule->restart();
        if (first > 0) m->await(2, first);
        return rig.render(200, block, clock, 1005);
    };
    const auto once = at(0, 200);
    CHECK(once[0] > 0.0);
    CHECK(once[18] == once[0]);  // 1023 is before the grid's next point
    CHECK(once[19] > once[0]);
    CHECK(at(0, 7) == once);
    const auto late = at(30, 200);
    CHECK(late[29] == once[19]);
    CHECK(late[30] > late[29]);
    CHECK(late[50] == late[30]);
    CHECK(late[51] == once[51]);
    CHECK(at(30, 7) == late);
}

TEST_CASE("rack: Mod Out clamps to -1..1, reads NaN as 0 and restarts at 0" *
          doctest::description("rt")) {
    Constant* value = nullptr;
    auto source = constant(value);
    auto mod = host::make(host::modOutType(), {});
    Patch p;
    p.modules = {{1, source.get(), false, {}}, {2, mod.get(), false, {}}};
    p.cables = {{0, 0, 1, false, 0, 1.0}};
    auto s = Schedule::build(p);
    REQUIRE(s);
    auto* m = static_cast<host::ModOut*>(mod->host());
    FixedClock clock;
    std::vector<double> v(kGrid);
    host::ModOut::Buffers buffers{};
    buffers[0] = v.data();
    auto run = [&](double x, std::int64_t at) {
        value->value = x;
        m->bind(buffers);
        s->process(at, kGrid, clock);
        return v[kGrid - 1];
    };
    CHECK(run(3.0, 0) == 1.0);
    CHECK(run(-2.5, kGrid) == -1.0);
    CHECK(run(0.25, 2 * kGrid) == 0.25);
    CHECK(m->held(0) == 0.25);
    CHECK(run(std::nan(""), 3 * kGrid) == 0.0);
    CHECK(run(0.5, 4 * kGrid) == 0.5);
    mod->restart();
    CHECK(m->held(0) == 0.0);
    CHECK(m->held(5) == 0.0);  // an unpatched input reads its normal, 0
}

TEST_CASE(
    "rack: Align delays independent lanes verbatim, preserves polyphony and block invariance" *
    doctest::description("rt")) {
    CHECK(host::alignType()->problems().empty());
    // Four-channel ramp/CV source with values outside [-1, 1] (like pitch/CV).
    struct PolySource final : HostModule {
        std::int64_t sample = 0;
        bool vary = false;
        void restart(Instance&) SUPPLE_RT override { sample = 0; }
        void process(const HostContext& ctx) SUPPLE_RT override {
            supple::script::Output& out = ctx.instance->outputMember(0);
            const int width = vary && sample >= 64 && sample < 160 ? 1 : 4;
            out.setChannels(width);
            for (int i = 0; i < ctx.frames; ++i) {
                for (int c = 0; c < width; ++c)
                    out[c][i] = (c + 1) * 2.5 + static_cast<double>(sample + i) * 0.01;
            }
            sample += ctx.frames;
        }
    };
    struct Sink final : HostModule {
        std::array<std::vector<std::array<double, 4>>, host::kAlignLanes> recorded;
        std::array<int, host::kAlignLanes> lastChannels{};
        Sink() {
            for (auto& lane : recorded) lane.reserve(1024);
        }
        void process(const HostContext& ctx) SUPPLE_RT override {
            for (int k = 0; k < host::kAlignLanes; ++k) {
                const supple::script::Input& in = ctx.instance->inputMember(k);
                lastChannels[static_cast<std::size_t>(k)] = in.channels();
                for (int i = 0; i < ctx.frames; ++i) {
                    std::array<double, 4> frame{};
                    for (int c = 0; c < 4; ++c) frame[static_cast<std::size_t>(c)] = in[c][i];
                    recorded[static_cast<std::size_t>(k)].push_back(frame);
                }
            }
        }
    };
    auto srcType = [] {
        sd::InfoModel i;
        i.id = "com.suppleaudio.test.polysrc";
        i.name = "PolySrc";
        sd::PortModel o;
        o.key = o.member = "out";
        o.name = "Out";
        o.output = true;
        o.signal = sd::PortModel::Signal::Cv;
        return ModuleType::host(i, {}, {o});
    }();
    auto sinkType = [] {
        sd::InfoModel i;
        i.id = "com.suppleaudio.test.polysink";
        i.name = "PolySink";
        std::vector<sd::PortModel> ports;
        for (int k = 0; k < host::kAlignLanes; ++k) {
            sd::PortModel p;
            p.key = p.member = "in_" + std::to_string(k + 1);
            p.name = "In " + std::to_string(k + 1);
            p.signal = sd::PortModel::Signal::Audio;
            ports.push_back(p);
        }
        return ModuleType::host(i, {}, ports);
    }();

    const std::array<std::int64_t, host::kAlignLanes> delays = {0, 17, 64, 0};
    auto runWithBlock = [&](int blockSize, bool vary = false) {
        auto src = Instance::make(srcType, std::make_unique<PolySource>(), {});
        static_cast<PolySource*>(src->host())->vary = vary;
        auto align = host::make(host::alignType(), {});
        auto sink = Instance::make(sinkType, std::make_unique<Sink>(), {});
        auto* alignHost = static_cast<host::Align*>(align->host());
        alignHost->configure(delays);
        align->watch(true);
        Patch p;
        p.modules = {
            {1, src.get(), false, {}}, {2, align.get(), false, {}}, {3, sink.get(), false, {}}};
        // Connect lanes 0, 1, 2; leave lane 3 unconnected.
        for (int k = 0; k < 3; ++k) {
            p.cables.push_back({0, 0, 1, false, k, 1.0});
            p.cables.push_back({1, k, 2, false, k, 1.0});
        }
        p.cables.push_back({1, 3, 2, false, 3, 1.0});
        auto sched = Schedule::build(p);
        REQUIRE(sched);
        FixedClock clock;
        for (int at = 0; at < 1024; at += blockSize) {
            const int n = std::min(blockSize, 1024 - at);
            sched->process(at, n, clock);
        }
        Telemetry tel;
        REQUIRE(align->readTelemetry(tel));
        REQUIRE(tel.params.size() == static_cast<std::size_t>(host::kAlignLanes));
        for (int k = 0; k < host::kAlignLanes; ++k)
            CHECK(tel.params[static_cast<std::size_t>(k)] ==
                  static_cast<double>(delays[static_cast<std::size_t>(k)]));

        auto* s = static_cast<Sink*>(sink->host());
        auto out = s->recorded;
        CHECK(s->lastChannels[0] == 4);
        CHECK(s->lastChannels[1] == 4);
        CHECK(s->lastChannels[2] == 4);
        CHECK(s->lastChannels[3] == 1);
        align->restart();
        src->restart();
        sched->restart();
        for (auto& lane : s->recorded) lane.clear();
        sched->process(0, 64, clock);
        for (std::size_t k : {1u, 2u})
            for (std::size_t i = 0; i < static_cast<std::size_t>(delays[k]); ++i)
                CHECK(s->recorded[k][i][0] == 0.0);
        return out;
    };

    // A width change reaches the middle of a grid interval after 17 samples.
    // Mono must still reach every downstream voice, however the host splits it.
    const auto varied = runWithBlock(32, true);
    CHECK(varied == runWithBlock(1, true));
    CHECK(varied == runWithBlock(7, true));
    for (std::size_t i = 64; i < 160; ++i) CHECK(varied[1][i + 17][3] == varied[0][i][0]);

    const auto by32 = runWithBlock(32);
    const auto by1 = runWithBlock(1);
    const auto by7 = runWithBlock(7);
    CHECK(by32 == by1);
    CHECK(by32 == by7);
    for (int k = 0; k < 3; ++k) {
        const auto d = static_cast<std::size_t>(delays[static_cast<std::size_t>(k)]);
        for (std::size_t i = 0; i < d; ++i)
            for (int c = 0; c < 4; ++c)
                CHECK(by32[static_cast<std::size_t>(k)][i][static_cast<std::size_t>(c)] == 0.0);
        for (std::size_t i = d; i < 1024; ++i)
            for (int c = 0; c < 4; ++c)
                CHECK(by32[static_cast<std::size_t>(k)][i][static_cast<std::size_t>(c)] ==
                      doctest::Approx((c + 1) * 2.5 + static_cast<double>(i - d) * 0.01));
    }
    // Unconnected lane 3 stays zero.
    for (std::size_t i = 0; i < 1024; ++i) CHECK(by32[3][i][0] == 0.0);
}

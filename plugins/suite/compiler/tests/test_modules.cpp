// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Rack modules through the compiler: their ports, identity and limits, and
// that a compiled module computes what the same file computes as C++.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <sstream>
#include <vector>

#include "compile_checks.h"
#include "supple/script_native.h"
#include "supple/script_program.h"

namespace supple::script::module_test {
#include "module_array_bounds.h"
#include "module_arrays.h"
#include "module_song.h"
#include "module_surface.h"
}  // namespace supple::script::module_test

using namespace supple;
using scripttest::compileOk;
using scripttest::firstError;
using scripttest::kGain;

namespace {
std::string moduleScript(const std::string& members,
                         const std::string& hooks = "void process(int frames) {}") {
    return "#include <supple/script.h>\nstruct TestModule : Module {\n"
           "static constexpr ModuleInfo info = {.name = \"Test\", .id = \"com.example.test\"};\n" +
           members + "\n" + hooks + "\n};";
}
}  // namespace

TEST_CASE("modules describe ports, identity, parameters, presets and face hooks") {
    const auto r = compileOk(R"cpp(
#include <supple/script.h>
        struct TestModule : Module {
            static constexpr ModuleInfo info = {.name = "Test",
                                                .id = "com.example.test",
                                                .vendor = "Example",
                                                .version = "2.3.4",
                                                .description = "A test.",
                                                .url = "https://example.com",
                                                .tags = {"utility", "poly"},
                                                .width = 120,
                                                .height = 300};
            Input audioInlet = audioIn("In").help("Audio.").in("Inputs").normal(0.25);
            Input pitch = pitchIn("Pitch");
            Input gate = gateIn("Gate");
            Input cv = cvIn("CV");
            Input uni = unipolarIn("Uni");
            Input phase = phaseIn("Phase");
            Input generic = portSpec("Generic", SignalKind::Cv, false);
            Output out = audioOut("Out").withKey("signal_out");
            Output pitchOutJack = pitchOut("Pitch");
            Output gateOutJack = gateOut("Gate");
            Output cvOutJack = cvOut("CV");
            Output uniOutJack = unipolarOut("Uni");
            Output phaseOutJack = phaseOut("Phase");
            Param level = percent("Level", 25).smoothed(10).help("Gain.");
            Param mode = choice("Mode", {"A", "B"}, 0);
            Param enabled = toggle("Enabled", true);
            Param reading = continuous("Reading", 0, 1, 0).meter();
            Shared<double> seen;
            Random random;
            void prepare() { random.seed(seed()); }
            void update() { seen.set(level.value()); }
            void process(int frames) {
                auto t = transport();
                out.setChannels(channels());
                for (int c = 0; c < out.channels(); ++c)
                    for (int i = 0; i < frames; ++i)
                        out[c][i] = audioInlet[c][i] * level.at(i, c) + t.tempo * 0.0;
            }
            void panel(Panel& p) {
                p.size(120, 300);
                p.knob(level, 30, 50);
                p.knob(level, 80, 50, 24);
                p.slider(level, 10, 80, 100, 20);
                p.choice(mode, 10, 110, 100, 20);
                p.toggle(enabled, 10, 140, 100, 20);
                p.readout(reading, 10, 170, 100, 20);
                p.input(audioInlet, 30, 220);
                p.output(out, 90, 220);
                p.display(10, 240, 100, 30);
            }
            void draw(Canvas& g) { g.fillText(format("%.2f", seen.get()), 10, 260); }
            void pointer(const Pointer& p) {
                if (p.action() == PointerAction::Press) level.edit(0.5);
            }
            void factoryPatches(Patches& p) { p.add("Half").set(level, 50).set(mode, "b"); }
        };
    )cpp");
    CHECK(r.program->kind() == scriptc::PluginKind::Module);
    CHECK(r.program->process() == nullptr);
    CHECK(r.program->editor() == nullptr);
    const auto& module = r.program;
    CHECK(module->info().tags == std::vector<std::string>{"utility", "poly"});
    CHECK(module->info().width == 120);
    CHECK(module->info().height == 300);
    REQUIRE(module->ports().size() == 13);
    CHECK(module->ports()[0].member == "audioInlet");
    CHECK(module->ports()[0].key == "audio_inlet");
    CHECK(module->ports()[0].normal == 0.25);
    CHECK(module->ports()[0].group == "Inputs");
    CHECK(module->ports()[0].description == "Audio.");
    CHECK(module->ports()[6].signal == script::detail::PortModel::Signal::Cv);
    CHECK(module->ports()[7].key == "signal_out");
    CHECK(module->ports()[7].index == 0);
    CHECK(module->ports()[7].output);
    CHECK(module->shared().size() == 1);
    CHECK(module->factoryPatches().size() == 1);
    CHECK(module->prepare());
    CHECK(module->update());
    CHECK(module->processFrames());
    CHECK(module->panel());
    CHECK(module->draw());
    CHECK(module->pointer());
    CHECK(compileOk(kGain).program->processFrames() == nullptr);
}

TEST_CASE("modules reject plugin-only declarations with module diagnostics") {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {moduleScript("Source lfo = source(\"LFO\");"), "script.module.source"},
        {moduleScript("AudioFile file = audioFile(\"File\");"), "script.module.file"},
        {moduleScript("Convolver room = impulseResponse(\"Room\");"), "script.module.file"},
        {moduleScript("", "void process(Block& io) {}"), "script.module.process"},
        {moduleScript("", "void process(int frames) {} void editor(Editor& e) {}"),
         "script.module.editor"},
        {moduleScript("", "void process(int frames) {} void startVoice(int v) {}"),
         "script.module.voice"},
        {moduleScript("", "void process(int frames) {} void releaseVoice(int v) {}"),
         "script.module.voice"},
        {moduleScript("", "void process(int frames) {} void stopVoice(int v) {}"),
         "script.module.voice"},
        {moduleScript("", "void process(int frames) { int v = voiceCount(); }"),
         "script.module.voice"},
        {moduleScript("", "void process(int frames) {} void prepare() { setLatency(0); }"),
         "script.module.latency"},
        {moduleScript("", "void process(int frames) { setTail(0); }"), "script.module.tail"},
        {moduleScript("", "void process(int frames) { setSettling(0); }"), "script.module.tail"},
        {moduleScript("Param gain = percent(\"Gain\", 50);",
                      "void process(int frames) {} void factoryPatches(Patches& p) { "
                      "p.add(\"P\").route(\"lfo>gain\", 1); }"),
         "script.module.route"},
        {moduleScript("Input a = audioIn(\"A\"), b = audioIn(\"B\");"),
         "script.module.port_declaration"},
        {moduleScript("Array<Input, 2> in;"), "script.module.port_location"},
        {moduleScript("Input in = audioOut(\"In\");"), "script.module.port_direction"},
        {moduleScript("Output out = audioIn(\"Out\");"), "script.module.port_direction"},
        {moduleScript("Input in;"), "script.module.port_declaration"},
        {moduleScript("Input in = audioIn(\"\");"), "script.module.port_name"},
        {moduleScript("Input in = audioIn(\"In\").withKey(\"BAD\");"), "script.module.key"},
        {moduleScript("Input in = audioIn(\"In\").smoothed(10);"), "script.module.port_modifier"},
        {moduleScript("", "void process(int frames) { Input in = audioIn(\"In\"); }"),
         "script.module.port_location"},
    };
    for (const auto& [source, code] : cases) {
        CAPTURE(source);
        CHECK(firstError(source) == code);
    }
}

TEST_CASE("module ports and parameters share keys and each direction has a limit") {
    CHECK(
        firstError(moduleScript(
            "Param level = percent(\"Level\", 50); Input in = cvIn(\"In\").withKey(\"level\");")) ==
        "script.module.key");
    CHECK(firstError(moduleScript(
              "Input in = cvIn(\"In\"); Output out = cvOut(\"Out\").withKey(\"in\");")) ==
          "script.module.key");
    for (const char* direction : {"In", "Out"}) {
        std::string members;
        for (int i = 0; i < 32; ++i)
            members += std::string(direction == std::string("In") ? "Input" : "Output") + " p" +
                       std::to_string(i) + " = audio" + direction + "(\"Port\");\n";
        compileOk(moduleScript(members));
        members += std::string(direction == std::string("In") ? "Input" : "Output") +
                   " extra = audio" + direction + "(\"Extra\");";
        CHECK(firstError(moduleScript(members)) == "script.module.port_limit");
    }
}

TEST_CASE("plugins refuse the module-only surface") {
    const auto plugin = [](const std::string& members, const std::string& body) {
        return "#include <supple/script.h>\nstruct P : Effect { static constexpr Info info = "
               "{.name = \"P\", .id = \"com.example.p\"};" +
               members + "void process(Block& io) {" + body + "}};";
    };
    CHECK(firstError(plugin("Input in = audioIn(\"In\");", "")) == "script.module.port_location");
    CHECK(firstError(plugin("Output out = audioOut(\"Out\");", "")) ==
          "script.module.port_location");
    CHECK(firstError(plugin("Param p = percent(\"P\", 50);", "double x = p.at(0, 0);")) ==
          "script.plugin.param_channel");
    CHECK(firstError(plugin("", "int x = seed();")) == "script.plugin.module");
    CHECK(firstError(plugin("", "auto t = transport();")) == "script.plugin.module");
    CHECK(firstError(plugin("void panel(Panel& p) {}", "")) == "script.plugin.panel");
    // Existing plugins (Marram) use panel as an ordinary drawing helper.
    compileOk(
        plugin("void panel(Canvas& g, double x) { g.fillRect(x, 0, 10, 10); } "
               "void draw(Canvas& g) { panel(g, 20); }",
               ""));
}

namespace {
namespace sd = script::detail;
namespace ss = script;

void callRealtimeModule(sd::Hooks::FramesHook hook, void* instance, void* self, std::int64_t frames)
#if defined(__clang__) && __has_cpp_attribute(clang::nonblocking)
    [[clang::nonblocking]]
#endif
{
    hook(instance, self, frames);
}

struct ModuleRun {
    const sd::Code& code;
    sd::Instance record;
    void* self;
    std::array<double, 64> input{}, output{};
    std::array<double, 16> modulation{};
    std::array<double, 4> zero{}, glide{0.4, 0.3, 0.2, 0.1};
    double spare = 0;

    ModuleRun(const sd::Code& codeIn, int inputChannels, int modChannels)
        : code(codeIn), self(code.create()) {
        REQUIRE(self != nullptr);
        record.channels = 4;
        record.maxBlockSize = 32;
        record.seed = 1741;
        record.transport.tempo = 137.5;
        record.offline = true;
        sd::Instance::bind(*static_cast<ss::Plugin*>(self), &record);
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = inputChannels ? double(i) * 0.03125 : 0.25;
        for (std::size_t i = 0; i < modulation.size(); ++i) modulation[i] = double(i) * 0.015625;
        auto* base = static_cast<unsigned char*>(self);
        auto& in = *reinterpret_cast<ss::Input*>(base + code.ports()[0].offset);
        auto& out = *reinterpret_cast<ss::Output*>(base + code.ports()[1].offset);
        sd::PortBinding::setSlot(in, 0);
        sd::PortBinding::setSlot(out, 0);
        sd::PortBinding::bindInput(in, input.data(), zero.data(), inputChannels <= 1 ? 0 : 4,
                                   inputChannels, 4);
        sd::PortBinding::bindOutput(out, output.data(), &spare, 4, 4, 4);
        auto& p = *reinterpret_cast<ss::Param*>(base + code.params()[0].offset);
        sd::ParamBinding::setSlot(p, 0);
        sd::ParamBinding::setValue(p, 0.5, true);
        sd::ParamBinding::setGlide(p, glide.data(), 4);
        sd::ParamBinding::setModulation(p, modulation.data(), 4, modChannels);
        sd::CurrentScope scope(&record);
        if (code.prepare()) code.prepare()(&record, self);
        if (code.update()) code.update()(&record, self);
    }
    ~ModuleRun() { code.destroy(self); }
    void run(bool interpret = false) {
        sd::CurrentScope scope(&record);
        record.budget = 65536 * 4;
        if (interpret)
            code.processFrames()(&record, self, 4);
        else
            callRealtimeModule(code.processFrames(), &record, self, 4);
    }
};

struct PanelCalls final : sd::PanelBuilder {
    std::vector<double> calls;
    void size(double w, double h) override { calls.insert(calls.end(), {1, w, h}); }
    void control(Control kind, int slot, double x, double y, double w, double h) override {
        calls.insert(calls.end(), {2, double(kind), double(slot), x, y, w, h});
    }
    void jack(bool output, int index, double x, double y) override {
        calls.insert(calls.end(), {3, double(output), double(index), x, y});
    }
    void display(double x, double y, double w, double h) override {
        calls.insert(calls.end(), {4, x, y, w, h});
    }
};
}  // namespace

TEST_CASE("module bounds, modulation fallbacks, transport and panel match native C++") {
    const std::string file = __FILE__;
    std::ifstream in(file.substr(0, file.find_last_of("/\\") + 1) + "module_surface.h");
    REQUIRE(in);
    std::stringstream text;
    text << in.rdbuf();
    const sd::NativeCode<script::module_test::ModuleSurface> native;
    for (bool interpret : {false, true}) {
        auto r = compileOk(text.str(), {.interpret = interpret});
        const auto& compiled = r.program;
        // Only the adapter retains this Program now, including string literals and thunks.
        for (int inputChannels : {0, 1, 2, 4}) {
            for (int modChannels : {0, 1, 2, 4}) {
                CAPTURE(interpret);
                CAPTURE(inputChannels);
                CAPTURE(modChannels);
                ModuleRun a(native, inputChannels, modChannels),
                    b(*compiled, inputChannels, modChannels);
                a.run();
                b.run(interpret);
                for (std::size_t i = 0; i < a.output.size(); ++i)
                    CHECK(std::bit_cast<std::uint64_t>(a.output[i]) ==
                          std::bit_cast<std::uint64_t>(b.output[i]));
                CHECK(a.record.status.outOfRange.load() == b.record.status.outOfRange.load());
                CHECK(a.record.status.outOfRange.load() == 12);
                CHECK(b.record.status.budgetExceeded.load() == 0);
                CHECK(a.output[14 * 4 + 1] == 0.5);
                CHECK(a.output[14 * 4 + 2] == 0.5);
                CHECK(a.output[14 * 4 + 3] == (modChannels == 1 ? 0.0 : 0.4));
                CHECK(a.output[15 * 4 + 1] == 137.5);
                ss::Panel pa, pb;
                PanelCalls ca, cb;
                sd::Layout::bind(pa, &ca);
                sd::Layout::bind(pb, &cb);
                native.panel()(&a.record, a.self, &pa);
                compiled->panel()(&b.record, b.self, &pb);
                CHECK(ca.calls == cb.calls);
                CHECK_FALSE(ca.calls.empty());
                // Copy all runtime objects and bindings as native assignment does.
                void* copy = compiled->create();
                compiled->copy(copy, b.self);
                b.run(interpret);
                const auto next = b.output;
                {
                    sd::CurrentScope scope(&b.record);
                    b.record.budget = 65536 * 4;
                    if (interpret)
                        compiled->processFrames()(&b.record, copy, 4);
                    else
                        callRealtimeModule(compiled->processFrames(), &b.record, copy, 4);
                }
                for (std::size_t i = 0; i < next.size(); ++i)
                    CHECK(std::bit_cast<std::uint64_t>(next[i]) ==
                          std::bit_cast<std::uint64_t>(b.output[i]));
                compiled->destroy(copy);
            }
        }
    }
}

TEST_CASE("a module process hook receives its frame count and respects its budget") {
    const auto source = moduleScript(
        "Output out = audioOut(\"Out\");",
        "void process(int frames) { for (int i = 0; i < frames * 70000; ++i) out[0][0] = i; }");
    for (bool interpret : {false, true}) {
        auto r = compileOk(source, {.interpret = interpret});
        auto module = r.program;
        void* self = module->create();
        sd::Instance instance;
        sd::Instance::bind(*static_cast<ss::Plugin*>(self), &instance);
        double data[4] = {}, spare = 0;
        auto& out = *reinterpret_cast<ss::Output*>(static_cast<unsigned char*>(self) +
                                                   module->ports()[0].offset);
        sd::PortBinding::bindOutput(out, data, &spare, 4, 1, 4);
        for (int frames : {1, 4}) {
            instance.status.clear();
            instance.budget = 65536 * frames;
            sd::CurrentScope scope(&instance);
            module->processFrames()(&instance, self, frames);
            CHECK(instance.status.budgetExceeded.load() == 1);
            CHECK(instance.budget < 0);
            CHECK(data[0] >= 65000 * frames);
        }
        module->destroy(self);
    }
}

TEST_CASE("module identity and context checks preserve the script subset") {
    auto identity = [](const std::string& body) {
        return "#include <supple/script.h>\nstruct T : Module { static constexpr ModuleInfo info = "
               "{" +
               body + "}; void process(int frames) {} };";
    };
    CHECK(firstError(identity(".name = \"T\"")) == "script.module.id");
    CHECK(firstError(identity(".id = \"com.example.t\"")) == "script.module.name");
    CHECK(firstError(identity(".name = \"T\", .id = \"bad_id\"")) == "script.module.id");
    CHECK(firstError(identity(".name = \"T\", .id = \"com.example.t\", .tags = {\"UPPER\"}")) ==
          "script.module.info");
    CHECK(firstError(identity(".name = \"T\", .id = \"com.example.t\", .tags = {\"a\", \"b\", "
                              "\"c\", \"d\", \"e\"}")) == "script.module.info");
    CHECK(firstError(identity(".name = \"T\", .id = \"com.example.t\", .width = -1")) ==
          "script.module.info");
    CHECK(firstError(identity(".name = \"T\", .id = \"com.example.t\", .name = \"U\"")) ==
          "script.module.info");
    CHECK(firstError(moduleScript(
              "Param a = percent(\"A\", 50); Param b = percent(\"B\", 25).withKey(\"a\");")) ==
          "script.module.key");
    CHECK(firstError(moduleScript("Input in = audioIn(\"In\");",
                                  "void process(int frames) { auto copy = in; }")) ==
          "script.module.port_location");
    CHECK(firstError(
              moduleScript("", "void process(int frames) { panel(); } void panel(Panel& p) {}")) ==
          "script.call.arguments");
    CHECK(firstError(moduleScript(
              "Input in = audioIn(\"In\");",
              "void process(int frames) {} void draw(Canvas& g) { double x = in[0][0]; }")) ==
          "script.editor.port");
    CHECK(firstError(moduleScript(
              "Output out = audioOut(\"Out\");",
              "void process(int frames) {} void panel(Panel& p) { out.setChannels(2); }")) ==
          "script.editor.call");
    CHECK(firstError(moduleScript(
              "Param p = percent(\"P\", 50);",
              "void process(int frames) {} void panel(Panel& face) { p.edit(0.5); }")) ==
          "script.editor.edit");
    CHECK(firstError(moduleScript("Buffer<double> data;",
                                  "void process(int frames) { data.resize(16); }")) ==
          "script.rt.allocation");
    CHECK(firstError(
              moduleScript("Input in = portSpec(\"In\", static_cast<SignalKind>(99), false);")) ==
          "script.module.port_declaration");
    compileOk(moduleScript("Input in = portSpec(\"In\", SignalKind::Audio, 0);"));
    CHECK(firstError(moduleScript("", "void process(int frames) { this->setTail(0); }")) ==
          "script.module.tail");
    CHECK(
        firstError(moduleScript("Param p = frequency(\"P\", 20, 20000, 1000).polyModulated();")) ==
        "script.module.modulation");
}

TEST_CASE("defined 32-bit helpers cover every shift count without UB") {
    CHECK(ss::shl(1, 31) == std::numeric_limits<int>::min());
    CHECK(ss::shr(-1, 1) == std::numeric_limits<int>::max());
    CHECK(ss::popcount(-1) == 32);
    CHECK(ss::popcount(std::numeric_limits<int>::min()) == 1);
    for (int n :
         {std::numeric_limits<int>::min(), -32, -1, 32, 33, std::numeric_limits<int>::max()}) {
        CHECK(ss::shl(-1, n) == 0);
        CHECK(ss::shr(-1, n) == 0);
        CHECK(ss::bit(-1, n) == 0);
    }
    const auto source = moduleScript("Output out = audioOut(\"Out\");", R"(
        void process(int frames) {
            for (int n = -2; n < 34; ++n) {
                int x = n - 2;
                int y = shl(x, n);
                int z = shr(x, n);
                out[0][0] += y * 0.000001 + z * 0.0000001 + bit(x, n) + popcount(x);
            }
        })");
    for (bool interpret : {false, true}) {
        auto r = compileOk(source, {.interpret = interpret});
        auto code = r.program;
        void* self = code->create();
        sd::Instance record;
        sd::Instance::bind(*static_cast<ss::Plugin*>(self), &record);
        double sample = 0, spare = 0;
        auto& port = *reinterpret_cast<ss::Output*>(static_cast<unsigned char*>(self) +
                                                    code->ports()[0].offset);
        sd::PortBinding::bindOutput(port, &sample, &spare, 1, 1, 1);
        sd::CurrentScope scope(&record);
        if (interpret)
            code->processFrames()(&record, self, 1);
        else
            callRealtimeModule(code->processFrames(), &record, self, 1);
        double expected = 0;
        for (int n = -2; n < 34; ++n) {
            int x = n - 2;
            int y = ss::shl(x, n), z = ss::shr(x, n);
            expected += y * 0.000001 + z * 0.0000001 + ss::bit(x, n) + ss::popcount(x);
        }
        CHECK(std::bit_cast<std::uint64_t>(sample) == std::bit_cast<std::uint64_t>(expected));
        code->destroy(self);
    }
}

TEST_CASE("gate helpers follow hysteresis and frame-count pulse lengths") {
    ss::Trigger t;
    CHECK_FALSE(t.high());
    CHECK_FALSE(t.rose(0.49));
    CHECK(t.rose(0.5));
    CHECK(t.high());
    CHECK_FALSE(t.rose(0.25));
    CHECK(t.high());
    CHECK_FALSE(t.rose(0.249));
    CHECK_FALSE(t.high());
    CHECK(t.rose(1));
    ss::Trigger copy = t;
    t.clear();
    CHECK_FALSE(t.high());
    CHECK(copy.high());
    ss::Pulse p;
    CHECK(p.next() == 0);
    for (double rate : {1000.0, 44100.0, 48000.0, 96000.0}) {
        sd::Instance record;
        record.sampleRate = rate;
        sd::CurrentScope scope(&record);
        p.fire();
        const int frames = ss::ceilToInt(rate * 0.001);
        for (int i = 0; i < frames; ++i) CHECK(p.next() == 1);
        CHECK(p.next() == 0);
    }
    p.fire(2);
    ss::Pulse copyPulse = p;
    CHECK(p.next() == 1);
    p.fire(1);
    CHECK(p.next() == 1);
    CHECK(p.next() == 0);
    CHECK(copyPulse.next() == 1);
    p.fire(-1);
    CHECK(p.next() == 0);
    copyPulse.clear();
    CHECK(copyPulse.next() == 0);
}

TEST_CASE("module declaration arrays flatten metadata and preserve helper references") {
    const std::string file = __FILE__;
    std::ifstream in(file.substr(0, file.find_last_of("/\\") + 1) + "module_arrays.h");
    REQUIRE(in);
    std::stringstream text;
    text << in.rdbuf();
    const sd::NativeCode<script::module_test::ArrayModule> native(
        [](const script::module_test::ArrayModule& m) {
            return sd::NamedMembers{{&m.pitch, "pitch"},           {&m.enabled, "enabled"},
                                    {&m.amount, "amount"},         {&m.signalIn, "signal_in"},
                                    {&m.signalOut, "signal_out"},  {&m.gate, "gate"},
                                    {&m.triggerOut, "trigger_out"}};
        });
    REQUIRE(native.valid());
    REQUIRE(native.params().size() == 8);
    REQUIRE(native.ports().size() == 6);
    CHECK(native.params()[0].name == "Step Pitch 1");
    CHECK(native.params()[3].name == "Step Pitch 4");
    CHECK(native.params()[3].key == "note_4");
    CHECK(native.params()[6].key == "amount_1");
    CHECK(native.ports()[0].key == "signal_in_1");
    CHECK(native.ports()[3].key == "signal_out_2");
    for (bool interpret : {false, true}) {
        auto r = compileOk(text.str(), {.interpret = interpret});
        auto code = r.program;
        REQUIRE(code->params().size() == native.params().size());
        for (std::size_t i = 0; i < native.params().size(); ++i) {
            CHECK(native.params()[i].name == code->params()[i].name);
            CHECK(native.params()[i].key == code->params()[i].key);
            CHECK(native.params()[i].id == code->params()[i].id);
            CHECK(native.params()[i].activeWhen == code->params()[i].activeWhen);
        }
        CHECK(native.factoryPatches() == code->factoryPatches());
        void* self = code->create();
        sd::Instance record;
        sd::Instance::bind(*static_cast<ss::Plugin*>(self), &record);
        ss::Panel panel;
        PanelCalls calls;
        sd::Layout::bind(panel, &calls);
        sd::CurrentScope scope(&record);
        code->panel()(&record, self, &panel);
        CHECK_FALSE(calls.calls.empty());
        code->destroy(self);
    }
}

namespace {
struct NativeAtLimit : ss::Module {
    static constexpr ss::ModuleInfo info = {.name = "Limit", .id = "com.example.limit"};
    ss::Params<256> values = ss::percent("Value", 50);
    void process(int) {}
};
struct NativeOverPorts : ss::Module {
    static constexpr ss::ModuleInfo info = {.name = "Ports", .id = "com.example.ports"};
    ss::Inputs<32> in = ss::audioIn("In");
    ss::Input extra = ss::audioIn("Extra");
};
struct NativeOverLimit : ss::Module {
    static constexpr ss::ModuleInfo info = {.name = "Too Many", .id = "com.example.too-many"};
    ss::Params<128> a = ss::percent("A", 50);
    ss::Params<128> b = ss::percent("B", 50);
    ss::Param extra = ss::percent("Extra", 50);
    void process(int) {}
};
}  // namespace

TEST_CASE("declaration arrays respect total module limits and storage rules") {
    const sd::NativeCode<NativeAtLimit> atLimit(
        [](const NativeAtLimit& m) { return sd::NamedMembers{{&m.values, "values"}}; });
    REQUIRE(atLimit.valid());
    REQUIRE(atLimit.params().size() == 256);
    CHECK(atLimit.params().back().key == "values_256");
    const sd::NativeCode<NativeOverLimit> overLimit;
    CHECK_FALSE(overLimit.valid());
    CHECK(overLimit.error() == "script.module.param_limit: a module has at most 256 parameters");
    CHECK(overLimit.params().size() == 257);
    CHECK(overLimit.create() == nullptr);
    CHECK(overLimit.processFrames() == nullptr);
    const sd::NativeCode<NativeOverPorts> tooManyPorts;
    CHECK_FALSE(tooManyPorts.valid());
    CHECK(tooManyPorts.error() ==
          "script.module.port_limit: a module has at most 32 inputs and 32 outputs");
    CHECK(tooManyPorts.create() == nullptr);
    compileOk(moduleScript("Params<256> values = percent(\"Value\", 50);"));
    CHECK(firstError(moduleScript("Params<128> a = percent(\"A\", 50);\nParams<128> b = "
                                  "percent(\"B\", 50);\nParam extra = percent(\"Extra\", 50);")) ==
          "script.module.param_limit");
    CHECK(firstError(moduleScript("Params<257> values = percent(\"Value\", 50);")) ==
          "script.module.array_size");
    CHECK(firstError(moduleScript(
              "Inputs<32> in = audioIn(\"In\");\nInput extra = audioIn(\"Extra\");")) ==
          "script.module.port_limit");
    CHECK(firstError(
              moduleScript("Outputs<16> a = audioOut(\"A\");\nOutputs<17> b = audioOut(\"B\");")) ==
          "script.module.port_limit");
    CHECK(firstError(moduleScript("Inputs<0> in = audioIn(\"In\");")) ==
          "script.module.array_size");
    CHECK(firstError(moduleScript("Outputs<33> out = audioOut(\"Out\");")) ==
          "script.module.array_size");
    CHECK(firstError(moduleScript("Inputs<2> in = audioOut(\"In\");")) ==
          "script.module.port_direction");
    CHECK(firstError(moduleScript("Params<2> values;")) == "script.module.array_declaration");
    CHECK(firstError(moduleScript("Params<2> values = percent(\"Value\", 50).withId(13);")) ==
          "script.module.array_id");
    CHECK(firstError(moduleScript("Params<2> values = percent(\"Value\", 50);\nParam clash = "
                                  "percent(\"Clash\", 50).withKey(\"values_2\");")) ==
          "script.module.key");
    CHECK(firstError(moduleScript("Params<2> values = percent(\"Value\", 50);",
                                  "void process(int frames) { auto copy = values; }")) ==
          "script.module.array_location");
    CHECK(firstError(moduleScript("Params<2> values = percent(\"Value\", 50);",
                                  "void process(int frames) { values = values; }")) ==
          "script.module.array_assignment");
    CHECK(firstError(moduleScript("Params<2> values = percent(\"Value\", 50);",
                                  "void process(int frames) { values.fill(values[0]); }")) ==
          "script.module.array_method");
    CHECK(firstError(moduleScript("Params<2> values = percent(\"Value\", 50);",
                                  "void process(int frames) { values[0] = values[1]; }")) ==
          "script.param.read_only");
    CHECK(firstError(moduleScript(
              "", "void process(int frames) { Params<2> values = percent(\"Value\", 50); }")) ==
          "script.module.array_location");
    CHECK(firstError(moduleScript(
              "Inputs<2> in = audioIn(\"In\");",
              "void process(int frames) {} void draw(Canvas& g) { double x = in[0][0][0]; }")) ==
          "script.editor.port");
}

TEST_CASE("invalid declaration-array elements are reset zero-valued disconnected spares") {
    using T = script::module_test::ArrayBounds;
    const sd::NativeCode<T> native([](const T& m) {
        return sd::NamedMembers{{&m.knobs, "knobs"}, {&m.in, "in"}, {&m.out, "out"}};
    });
    const std::string file = __FILE__;
    std::ifstream in(file.substr(0, file.find_last_of("/\\") + 1) + "module_array_bounds.h");
    REQUIRE(in);
    std::stringstream source;
    source << in.rdbuf();
    for (bool interpret : {false, true}) {
        auto r = compileOk(source.str(), {.interpret = interpret});
        auto jit = r.program;
        std::array<double, 8> expected{};
        std::uint32_t faults = 0;
        for (const sd::Code* code :
             {static_cast<const sd::Code*>(&native), static_cast<const sd::Code*>(jit.get())}) {
            void* self = code->create();
            sd::Instance record;
            record.channels = 1;
            sd::Instance::bind(*static_cast<ss::Plugin*>(self), &record);
            std::array<double, 8> audio{};
            const double normal[4] = {0.5, 0.5, 0.5, 0.5}, zero[4] = {};
            double spare = 0;
            auto* base = static_cast<unsigned char*>(self);
            for (const auto& param : code->params()) {
                auto& p = *reinterpret_cast<ss::Param*>(base + param.offset);
                sd::ParamBinding::setValue(p, 0.25, true);
            }
            for (const auto& port : code->ports()) {
                if (port.output)
                    sd::PortBinding::bindOutput(*reinterpret_cast<ss::Output*>(base + port.offset),
                                                audio.data() + port.index * 4, &spare, 4, 1, 4);
                else
                    sd::PortBinding::bindInput(*reinterpret_cast<ss::Input*>(base + port.offset),
                                               normal, zero, 0, 0, 4);
            }
            sd::CurrentScope scope(&record);
            record.budget = 65536 * 4;
            if (interpret)
                code->processFrames()(&record, self, 4);
            else
                callRealtimeModule(code->processFrames(), &record, self, 4);
            CHECK(audio[0] == 0.75);
            CHECK(audio[1] == 0);
            CHECK(audio[2] == 0);
            CHECK(audio[3] == 1);
            CHECK(audio[4] == 0.75);
            CHECK(record.status.outOfRange.load() == 20);
            CHECK(record.status.budgetExceeded.load() == 0);
            if (code == &native) {
                expected = audio;
                faults = record.status.outOfRange.load();
            } else {
                CHECK(audio == expected);
                CHECK(record.status.outOfRange.load() == faults);
            }
            code->destroy(self);
        }
    }
}

TEST_CASE("module banks and gate helpers run in real-time native and generated hooks") {
    using T = script::module_test::ArrayModule;
    const sd::NativeCode<T> native([](const T& m) {
        return sd::NamedMembers{{&m.pitch, "pitch"},           {&m.enabled, "enabled"},
                                {&m.amount, "amount"},         {&m.signalIn, "signal_in"},
                                {&m.signalOut, "signal_out"},  {&m.gate, "gate"},
                                {&m.triggerOut, "trigger_out"}};
    });
    const std::string file = __FILE__;
    std::ifstream in(file.substr(0, file.find_last_of("/\\") + 1) + "module_arrays.h");
    REQUIRE(in);
    std::stringstream source;
    source << in.rdbuf();
    auto r = compileOk(source.str());
    auto jit = r.program;
    std::array<double, 192> expected{};
    for (const sd::Code* code :
         {static_cast<const sd::Code*>(&native), static_cast<const sd::Code*>(jit.get())}) {
        void* self = code->create();
        sd::Instance record;
        record.channels = 4;
        record.sampleRate = 44100;
        sd::Instance::bind(*static_cast<ss::Plugin*>(self), &record);
        std::array<double, 192> audio{};
        std::array<double, 64> input{};
        input.fill(0.5);
        double spare = 0;
        auto* base = static_cast<unsigned char*>(self);
        for (const auto& param : code->params()) {
            auto& p = *reinterpret_cast<ss::Param*>(base + param.offset);
            sd::ParamBinding::setValue(
                p, param.def * (param.unit == sd::ParamModel::Unit::Percent ? 0.01 : 1.0), true);
        }
        for (const auto& port : code->ports()) {
            if (port.output)
                sd::PortBinding::bindOutput(*reinterpret_cast<ss::Output*>(base + port.offset),
                                            audio.data() + port.index * 64, &spare, 4, 4, 4);
            else
                sd::PortBinding::bindInput(*reinterpret_cast<ss::Input*>(base + port.offset),
                                           input.data(), input.data(), 4, 4, 4);
        }
        sd::CurrentScope scope(&record);
        record.budget = 65536 * 4;
        callRealtimeModule(code->processFrames(), &record, self, 4);
        CHECK(record.status.outOfRange.load() == 0);
        CHECK(record.status.budgetExceeded.load() == 0);
        CHECK(audio[128] == 1);  // Trigger -> Pulse at 44.1 kHz, independently for each channel.
        if (code == &native)
            expected = audio;
        else
            for (std::size_t i = 0; i < audio.size(); ++i)
                CHECK(std::bit_cast<std::uint64_t>(audio[i]) ==
                      std::bit_cast<std::uint64_t>(expected[i]));
        code->destroy(self);
    }
}

TEST_CASE("a step clock starts each of the song's steps once") {
    const std::string file = __FILE__;
    std::ifstream in(file.substr(0, file.find_last_of("/\\") + 1) + "module_song.h");
    REQUIRE(in);
    std::stringstream text;
    text << in.rdbuf();
    using Song = script::module_test::ModuleSong;
    const sd::NativeCode<Song> native(
        [](const Song& s) { return sd::NamedMembers{{&s.length, "length"}, {&s.out, "out"}}; });
    constexpr double kStep = 0.001;  // quarter notes: 21 frames at 137.5 BPM
    constexpr double kRate = 48000.0;

    // What the module says of every frame: whether a step starts, and which.
    struct Heard {
        std::vector<double> starts, all;
    };
    // Plays `intervals` of the rack's 32-frame grid in calls of 4 frames.
    // move(k, song) sets the transport of interval k.
    const auto play = [&](const sd::Code& code, bool interpret, int intervals, auto move) {
        ModuleRun run(code, 2, 0);
        Heard heard;
        script::Transport song;
        song.playing = true;
        song.tempo = 137.5;
        for (int k = 0; k < intervals; ++k) {
            move(k, song);
            for (int call = 0; call < 8; ++call) {
                run.record.gridTransport = song;
                run.record.gridTransport.offset = 4 * call;
                run.run(interpret);
                for (std::size_t i = 0; i < 4; ++i) {
                    if (run.output[i] != 0.0) heard.starts.push_back(run.output[4 + i]);
                    for (std::size_t c = 0; c < 4; ++c) heard.all.push_back(run.output[4 * c + i]);
                }
            }
            song.beats += 32 * song.tempo / 60.0 / kRate;
        }
        return heard;
    };
    const auto consecutive = [](const std::vector<double>& starts, double first) {
        for (std::size_t i = 0; i < starts.size(); ++i)
            if (starts[i] != first + double(i)) return false;
        return !starts.empty();
    };
    const auto steady = [](int, script::Transport&) {};
    // Every tempo a whole-number ratio away, up and down, so that steps fall
    // on every place around a change.
    const auto ramp = [](int k, script::Transport& song) { song.tempo = 90.0 + (k * 37) % 80; };
    const auto stopped = [](int, script::Transport& song) { song.playing = false; };
    const auto jumps = [](int k, script::Transport& song) {
        if (k == 4) song.beats = 50.4 * kStep;  // into the middle of a step
        if (k == 8) song.beats = 80 * kStep;    // onto one
    };
    // A loop as long as one step, 32 frames.
    const auto loop = [](int, script::Transport& song) {
        song.tempo = kStep * kRate * 60.0 / 32.0;
        song.beats = 7 * kStep;
    };

    const Heard even = play(native, false, 400, steady);
    CHECK(consecutive(even.starts, 0));
    CHECK(even.starts.size() == std::size_t(std::ceil(400 * 32 * 137.5 / 60.0 / kRate / kStep)));
    const Heard ramped = play(native, false, 4000, ramp);
    CHECK(consecutive(ramped.starts, 0));
    CHECK(ramped.starts.size() > 5000);
    CHECK(play(native, false, 4, stopped).starts.empty());
    const Heard jumped = play(native, false, 12, jumps);
    CHECK(std::count(jumped.starts.begin(), jumped.starts.end(), 50.0) == 0);
    CHECK(std::count(jumped.starts.begin(), jumped.starts.end(), 51.0) == 1);
    CHECK(std::count(jumped.starts.begin(), jumped.starts.end(), 80.0) == 1);
    CHECK(play(native, false, 6, loop).starts == std::vector<double>(6, 7.0));
    // Two channels of ModuleRun's input: the mean of 0 and 4 / 32.
    CHECK(even.all[3] == 0.0625);

    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        auto r = compileOk(text.str(), {.interpret = interpret});
        const auto& compiled = r.program;
        CHECK(play(*compiled, interpret, 40, steady).all == play(native, false, 40, steady).all);
        CHECK(play(*compiled, interpret, 40, ramp).all == play(native, false, 40, ramp).all);
        CHECK(play(*compiled, interpret, 12, jumps).all == jumped.all);
    }
}

TEST_CASE("Output::setLatency is prepare()-only and agrees across JIT and interpreter") {
    const std::string bad[] = {
        moduleScript("Output out = audioOut(\"Out\");",
                     "void process(int frames) { out.setLatency(16); }"),
        moduleScript("Output out = audioOut(\"Out\");",
                     "void update() { out.setLatency(16); } void process(int frames) {}"),
        moduleScript("Output out = audioOut(\"Out\");",
                     "void panel(Panel& p) { out.setLatency(16); } void process(int frames) {}"),
        moduleScript("Output out = audioOut(\"Out\");",
                     "void draw(Canvas& g) { out.setLatency(16); } void process(int frames) {}"),
        moduleScript("Output out = audioOut(\"Out\");",
                     "void pointer(const Pointer& e) { out.setLatency(16); } "
                     "void process(int frames) {}"),
    };
    for (const std::string& src : bad) {
        CAPTURE(src);
        CHECK_FALSE(firstError(src).empty());
    }
    const std::string good = moduleScript(
        "Output a = audioOut(\"A\"); Output b = cvOut(\"B\"); Outputs<2> pair = audioOut(\"P\");",
        "void prepare() {"
        "  int base = sampleRate() > 50000 ? 128 : 64;"
        "  a.setLatency(base);"
        "  b.setLatency(-5);"
        "  pair[0].setLatency(base * 2);"
        "  pair[1].setLatency(0);"
        "}"
        "void process(int frames) {}");
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        auto r = compileOk(good, {.interpret = interpret});
        const auto& code = *r.program;
        for (double sr : {48000.0, 96000.0}) {
            const int base = sr > 50000 ? 128 : 64;
            void* self = code.create();
            sd::Instance record;
            record.sampleRate = sr;
            record.maxBlockSize = 32;
            record.channels = 1;
            sd::Instance::bind(*static_cast<ss::Plugin*>(self), &record);
            auto* mem = static_cast<unsigned char*>(self);
            for (const auto& port : code.ports())
                if (port.output)
                    sd::PortBinding::setLatency(*reinterpret_cast<ss::Output*>(mem + port.offset),
                                                0);
            {
                const sd::Preparing preparing(record);
                record.budget = std::int64_t{1} << 22;
                code.prepare()(&record, self);
            }
            std::vector<int> got;
            for (const auto& port : code.ports())
                if (port.output)
                    got.push_back(sd::PortBinding::latency(
                        *reinterpret_cast<const ss::Output*>(mem + port.offset)));
            code.destroy(self);
            CHECK(got == std::vector<int>{base, 0, base * 2, 0});
        }
    }
}

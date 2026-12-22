// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music code components exported as rack modules
// (docs/specs/music-components.md#exported-modules): the generated source compiles with
// the module compiler, each channel runs the component with its own state
// and delay lanes, and music.module installs it in the library as
// module.write would. Evaluating a program never installs anything.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "../../../../modules/tests/module_harness.h"
#include "engine_fixture.h"
#include "rack/module_library.h"
#include "supple/engine/app.h"
#include "supple/product.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;

namespace {

const cmd::Origin origin{cmd::Origin::Type::Test, "music-module", ""};

const std::string kClay =
    "local clay = component [[\n"
    "struct Clay : Processor {\n"
    "    double y = 0;\n"
    "    double process(double x, double heat) {\n"
    "        y += 0.1 * (tanh((1 + 4 * heat) * x) - y);\n"
    "        return y;\n"
    "    }\n"
    "};]]\n";
const std::string kClayExport =
    kClay +
    "module('Clay', clay, {inputs = {x = 'audio', heat = {kind = 'cv', normal = 0.5}},"
    " output = 'audio'})\n";

// The component by hand, as the reference: one state per channel.
struct ClayByHand {
    double y = 0;
    double step(double x, double heat) {
        y += 0.1 * (std::tanh((1 + 4 * heat) * x) - y);
        if (std::abs(y) < 1e-30) y = 0;
        return y;
    }
};

const std::string kEcho =
    "local echo = component [[\n"
    "struct Echo : Processor {\n"
    "    double process(double in, double t) { return in + 0.5 * delay(in, t, 0.1, 0.4); }\n"
    "};]]\n"
    "module('Echo', echo, {inputs = {['in'] = 'audio', t = {kind = 'cv', normal = 0.01}}})\n";

// The default id of an export whose library name is `slug`.
std::string defaultId(const std::string& slug) {
    return std::string(product::kVendorId) + ".music-module." + slug;
}

// A member that must be there.
const json::Value& field(const json::Value& v, std::string_view key) {
    const auto* found = v.find(key);
    REQUIRE_MESSAGE(found, key);
    return *found;
}

struct Fixture {
    std::filesystem::path dir = supple::test::uniqueTempDir("music-module-");
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    Fixture() {
        std::filesystem::create_directories(dir);
        AppOptions options;
        options.workdir = dir;
        app = createApp(options);
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    ~Fixture() {
        bus.reset();
        app.reset();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    Result<json::Value> call(std::string name, json::Value args) {
        return bus->execute({std::move(name), std::move(args), origin});
    }
    json::Value run(std::string name, std::string_view text = "{}") {
        return requireValue(call(std::move(name), requireValue(json::parse(text))));
    }
    Result<json::Value> install(const std::string& source, json::Value extra = json::Value()) {
        auto args = extra.isObject() ? std::move(extra) : json::Value::object();
        args["source"] = source;
        return call("music.module", std::move(args));
    }
    std::size_t libraryFiles() const {
        std::size_t n = 0;
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(app->moduleDir(), ec), end;
             !ec && it != end; it.increment(ec))
            n += it->is_regular_file();
        return n;
    }
};

// The module music.module writes for the program's only export, compiled
// as the library compiles it. Nothing is saved (dry_run).
std::shared_ptr<const rack::ModuleType> compiledType(const std::string& program) {
    Fixture f;
    const auto out = requireValue(f.install(program, json::Value::object({{"dry_run", true}})));
    CHECK(f.libraryFiles() == 0);
    auto compiled =
        engine::detail::compileModule(field(out, "source").asString(), rack::Origin::Library);
    for (const auto& d : compiled.diagnostics) MESSAGE(d.severity << ": " << d.message);
    REQUIRE(compiled.type);
    return compiled.type;
}

}  // namespace

TEST_CASE("an exported component compiles as a poly module with its ports") {
    const auto type = compiledType(kClayExport);
    CHECK(type->info().name == "Clay");
    CHECK(type->id() == defaultId("clay"));
    const auto& ports = type->code()->ports();
    REQUIRE(ports.size() == 3);
    int inputs = 0, outputs = 0;
    for (const auto& p : ports) {
        if (p.output) {
            ++outputs;
            CHECK(p.key == "out");
        } else {
            ++inputs;
            CHECK((p.key == "x" || p.key == "heat"));
            if (p.key == "heat") CHECK(p.normal == 0.5);
        }
    }
    CHECK(inputs == 2);
    CHECK(outputs == 1);
    CHECK(type->code()->params().empty());
}

TEST_CASE("each channel runs the component with its own state") {
    const auto type = compiledType(kClayExport);
    rack::test::ModuleHarness h(*type->code());
    // Three channels of x, each its own wave; heat one mono cable that
    // reaches every channel.
    const auto x = [](int c, std::int64_t n) {
        return std::sin(0.01 * double(n) * (c + 1)) * (0.3 + 0.2 * c);
    };
    const auto heat = [](int, std::int64_t n) { return 0.5 + 0.5 * std::sin(0.003 * double(n)); };
    h.input("x", 3, x);
    h.input("heat", 1, heat);
    constexpr std::int64_t frames = 4000;
    h.run(frames);
    CHECK(h.channels("out") == 3);
    for (int c = 0; c < 3; ++c) {
        ClayByHand ref;
        const auto& out = h.output("out", c);
        REQUIRE(out.size() == static_cast<std::size_t>(frames));
        double furthest = 0;
        for (std::int64_t n = 0; n < frames; ++n)
            furthest = std::max(furthest, std::abs(out[static_cast<std::size_t>(n)] -
                                                   ref.step(x(c, n), heat(c, n))));
        CAPTURE(c);
        CHECK(furthest < 1e-12);
    }
    CHECK(h.output("out", 0) != h.output("out", 1));
}

TEST_CASE("a disconnected input reads its normal; a fresh module starts from the declared state") {
    const auto type = compiledType(kClayExport);
    rack::test::ModuleHarness h(*type->code());
    h.input("x", 1, [](int, std::int64_t) { return 0.25; });
    h.run(64);
    ClayByHand ref;
    for (std::size_t n = 0; n < 64; ++n)
        CHECK(h.output("out", 0)[n] == doctest::Approx(ref.step(0.25, 0.5)).epsilon(1e-12));
    // A second instance is independent of the first.
    rack::test::ModuleHarness other(*type->code());
    other.input("x", 1, [](int, std::int64_t) { return 0.25; });
    other.run(64);
    CHECK(other.output("out", 0) == h.output("out", 0));
}

TEST_CASE("delays get lanes per channel") {
    const auto type = compiledType(kEcho);
    rack::test::ModuleHarness h(*type->code());
    // An impulse at frame 0 on channel 0 and at frame 100 on channel 1; t is
    // its normal, 10 ms: 480 frames at 48 kHz.
    h.input("in", 2, [](int c, std::int64_t n) { return n == (c == 0 ? 0 : 100) ? 1.0 : 0.0; });
    h.run(2000);
    for (int c = 0; c < 2; ++c) {
        const auto& out = h.output("out", c);
        const std::size_t at = c == 0 ? 0 : 100;
        CAPTURE(c);
        // The impulse, then echoes every 480 frames: 0.5, 0.2, 0.08, ...
        std::vector<double> expected(out.size(), 0.0);
        expected[at] = 1.0;
        double echo = 0.5;
        for (std::size_t n = at + 480; n < out.size(); n += 480, echo *= 0.4) expected[n] = echo;
        double furthest = 0;
        for (std::size_t n = 0; n < out.size(); ++n)
            furthest = std::max(furthest, std::abs(out[n] - expected[n]));
        CHECK(furthest < 1e-12);
        CHECK(out[at + 960] == doctest::Approx(0.2));
    }
}

TEST_CASE("music.module installs the export into the library and racks can play it") {
    Fixture f;
    // Evaluating the program, as music.check does, installs nothing.
    auto checked = f.call("music.check",
                          json::Value::object({{"source", kClayExport + "play(clay(saw(pitch),"
                                                                        " 0), 0, 'C4', 1)\n"}}));
    REQUIRE(checked);
    CHECK(f.libraryFiles() == 0);

    auto out = requireValue(f.install(kClayExport));
    CHECK(field(out, "ok").asBool());
    CHECK(field(out, "installed").asBool());
    CHECK(field(out, "name").asString() == "clay");
    CHECK(field(out, "export").asString() == "Clay");
    CHECK(field(out, "id").asString() == defaultId("clay"));
    CHECK(field(field(field(out, "ports"), "inputs").at(0), "key").asString() == "x");
    CHECK(field(field(field(out, "ports"), "inputs").at(1), "kind").asString() == "cv");
    CHECK(field(field(field(out, "ports"), "output"), "key").asString() == "out");
    CHECK(!out.find("source"));
    CHECK(std::filesystem::is_regular_file(engine::detail::modulePath(f.app->moduleDir(), "clay")));
    CHECK(f.app->modules()->find(field(out, "id").asString(), rack::Origin::Library));

    // A normal custom module: module.add takes its id and cables reach it.
    f.run("rack.add");
    const auto added = requireValue(
        f.call("module.add",
               json::Value::object({{"rack", "rk_1"}, {"type", field(out, "id").asString()}})));
    CHECK(field(added, "type").asString() == field(out, "id").asString());
    const auto get = f.run("module.get", R"({"name": "clay"})");
    CHECK(field(get, "source").asString().find("struct MusicModule : Module") != std::string::npos);

    // Installing again replaces it, under the same name, and rebuilds it.
    out = requireValue(f.install(kClayExport + "-- again\n"));
    CHECK(field(out, "name").asString() == "clay");
    CHECK(field(out, "reloaded").asInt() == 1);
    CHECK(f.libraryFiles() == 1);
}

TEST_CASE("music.module places, checks and refuses") {
    Fixture f;
    // Another module already holds the name: the export takes clay-2.
    requireValue(
        f.call("module.write",
               json::Value::object(
                   {{"name", "clay"}, {"source", std::string(engine::detail::kExampleModule)}})));
    auto out = requireValue(f.install(kClayExport));
    CHECK(field(out, "name").asString() == "clay-2");
    // Asking for a taken name is refused.
    auto e = requireError(
        f.install(kClayExport, json::Value::object({{"name", "clay"}, {"id", "com.me.clay"}})));
    CHECK(e.code == "music.module");
    CHECK(e.path == "/args/name");
    // The same id again finds the name it was installed under.
    out = requireValue(f.install(kClayExport));
    CHECK(field(out, "name").asString() == "clay-2");

    // dry_run compiles and returns the source, saving nothing.
    const auto before = f.libraryFiles();
    out = requireValue(
        f.install(kClayExport, json::Value::object({{"dry_run", true}, {"id", "com.me.dry"}})));
    CHECK(!field(out, "installed").asBool());
    CHECK(field(out, "ok").asBool());
    CHECK(field(out, "source").asString().find(".id = \"com.me.dry\"") != std::string::npos);
    CHECK(f.libraryFiles() == before);
    CHECK(!f.app->modules()->find("com.me.dry", rack::Origin::Library));

    // A program without exports, an unknown export, a bad id, both or
    // neither source.
    e = requireError(f.install(kClay + "play(clay(saw(pitch), 0), 0, 'C4', 1)\n"));
    CHECK(e.code == "music.module");
    CHECK(e.path == "/args/export");
    e = requireError(f.install(kClayExport, json::Value::object({{"export", "Brick"}})));
    CHECK(e.path == "/args/export");
    e = requireError(f.install(kClayExport, json::Value::object({{"id", "not an id"}})));
    CHECK(e.path == "/args/id");
    e = requireError(f.install(kClayExport, json::Value::object({{"library", "x"}})));
    CHECK(e.code == "command.invalid_args");
    // A refused declaration is the program's error, with its line.
    e = requireError(f.install(kClay + "module('Clay', clay, {inputs = {x = 'audio'}})\n"));
    CHECK(e.code == "music.module");
    REQUIRE(e.loc);
    CHECK(e.loc->line == 9);
    for (const auto* call : {"local x = part()", "local x = buffer.input(0)"}) {
        e = requireError(f.install(kClayExport + "\n" + call));
        CHECK(e.code == "music.module");
        CHECK(e.hint.find("standalone") != std::string::npos);
    }
    // A stock id cannot be taken, even in a dry run.
    e = requireError(f.install(
        kClayExport, json::Value::object({{"id", "com.suppleaudio.rack.vca"}, {"dry_run", true}})));
    CHECK(e.code == "module.id_taken");
    e = requireError(f.install(kClayExport, json::Value::object({{"id", "com.suppleaudio.rack.vca"},
                                                                 {"name", "clay-vca"}})));
    CHECK(e.code == "module.id_taken");
}

TEST_CASE("music.module reads a saved score") {
    Fixture f;
    requireValue(f.call("music.library.save",
                        json::Value::object({{"name", "Clay kit"}, {"source", kClayExport}})));
    const auto out =
        requireValue(f.call("music.module", json::Value::object({{"library", "Clay kit"}})));
    CHECK(field(out, "name").asString() == "clay");
    const auto e =
        requireError(f.call("music.module", json::Value::object({{"library", "Missing"}})));
    CHECK(e.path == "/args/library");
}

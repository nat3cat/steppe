// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Scripts as the player runs them: through the framework's Engine, against
// the compiler's own runner, stopped when they spin, reset to what prepare
// left, and replaced while they play.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "Catalog.h"
#include "Check.h"
#include "Processor.h"
#include "core/Catalog.h"
#include "core/Engine.h"
#include "dsp/AudioFile.h"
#include "runner.h"
#include "supple/base/rt.h"
#include "supple/script_catalog.h"
#include "supple/script_export.h"
#include "supple/script_files.h"
#include "supple/script_native.h"
#include "supple/script_program.h"
#include "supple/suite/script_copy.h"

// Example scripts compiled as C++, as a source export builds them.
namespace supple::script::native_synth {
#include "synth.cpp"
}  // namespace supple::script::native_synth
namespace supple::script::native_sampler {
#include "sampler.cpp"
}  // namespace supple::script::native_sampler
namespace supple::script::native_reverb {
#include "reverb.cpp"
}  // namespace supple::script::native_reverb
namespace supple::script::native_restarts {
#include "once_table.h"
#include "pedals.h"
#include "scroll.h"
#include "sum_table.h"
}  // namespace supple::script::native_restarts
#ifdef SUPPLE_MARRAM_SCRIPT
namespace supple::script::native_marram {
#include SUPPLE_MARRAM_SCRIPT
}  // namespace supple::script::native_marram
#endif
// A plugin whose reset() copy a stock build would cut down: `table` is filled
// by prepare() and only read after, so its audio-state copy leaves it out.
namespace supple::script::native_held {
struct Held : Effect {
    static constexpr Info info = {.name = "Held", .id = "com.example.held", .vendor = "Example"};
    Param gain = percent("Gain", 50);
    Buffer<double> table;    // prepare()'s, read only after
    Buffer<double> history;  // what process() writes
    DelayLine line;
    double level = 0.0;
    int prepares = 0;

    void prepare() {
        ++prepares;
        const int n = toInt(sampleRate() / 1000.0);
        table.resize(n);
        for (int i = 0; i < n; ++i) table[i] = i + 1.0;
        history.resize(n);
        line.prepare(toInt(sampleRate()));
    }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) {
                const double x = io[c][i];
                line.push(x);
                history[i % history.size()] += x;
                level += std::fabs(x);
                io[c][i] = x * gain + 0.5 * line.read(10.0) + 1e-3 * table[i % table.size()] +
                           1e-3 * history[i % history.size()] + 1e-6 * level;
            }
    }
};
// What a stock build generates for it (scriptc::stockArguments): all but `table`.
void heldAudioState(Held& dst, const Held& src) {
    dst.gain = src.gain;
    dst.history = src.history;
    dst.line = src.line;
    dst.level = src.level;
    dst.prepares = src.prepares;
}
}  // namespace supple::script::native_held

using namespace supple;
using namespace supple::player;
using namespace supple::suite;

namespace {
int processId() {
#if defined(_WIN32)
    return _getpid();
#else
    return static_cast<int>(::getpid());
#endif
}

using Engine = BasicEngine<ScriptProcessor>;

std::shared_ptr<const ScriptDefinition> compileText(const std::string& source) {
    std::string problems;
    auto d = compileScript("test.cpp", source, &problems);
    CHECK_MSG(d != nullptr, "%s", problems.c_str());
    return d;
}

// Every test after a missing one would fail on its empty script, so this stops.
std::string libraryScript(const char* name) {
    std::string text;
    for (const auto& folder : libraryFolders())
        if (readScript(folder / name / (std::string(name) + ".cpp"), text)) return text;
    const char* named = std::getenv("SUPPLE_SCRIPT_LIBRARY");
    std::fprintf(stderr,
                 "no script %s in the library folders SUPPLE_SCRIPT_LIBRARY names (%s); "
                 "ctest sets it to the player's test/smoke and test/library\n",
                 name, named ? named : "unset");
    std::exit(1);
}

std::string exampleScript(const char* file) {
    std::ifstream in(std::string(SUPPLE_SCRIPT_EXAMPLES) + "/" + file);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// A mono WAV file of `frames` samples of make(n), in the temporary folder.
std::string writeWav(const char* name, int frames, double (*make)(int)) {
    dsp::AudioData a;
    a.sampleRate = 48000.0;
    a.channel.assign(1, std::vector<float>(static_cast<size_t>(frames)));
    for (int n = 0; n < frames; ++n)
        a.channel[0][static_cast<size_t>(n)] = static_cast<float>(make(n));
    const std::string path = (std::filesystem::temp_directory_path() /
                              ("supple-processor-" + std::to_string(processId()) + "-" + name))
                                 .string();
    CHECK(dsp::saveWavFile(path, a));
    return path;
}

// A noise burst, rendered in blocks of `block` through an activated engine.
std::vector<double> render(Engine& engine, int frames, int block = 64) {
    std::vector<double> left(static_cast<size_t>(frames)), right(static_cast<size_t>(frames));
    uint32_t seed = 1;
    for (int i = 0; i < frames; ++i) {
        seed = seed * 1664525u + 1013904223u;
        left[static_cast<size_t>(i)] = right[static_cast<size_t>(i)] =
            (seed >> 9) / 8388608.0 - 1.0;
    }
    for (int start = 0; start < frames; start += block) {
        const int n = std::min(block, frames - start);
        double* io[] = {left.data() + start, right.data() + start};
        engine.process(io, io, n);
    }
    return left;
}

void setPlain(Engine& engine, uint32_t id, double plain) {
    const ParamTable& t = engine.definition()->params();
    const int i = t.indexOf(id);
    engine.store().set(static_cast<size_t>(i), toHost(t.at(static_cast<size_t>(i)), plain));
}

// Notes for one block: those of `all` (frame, key, on) within it.
struct BlockNotes {
    const std::vector<std::tuple<int, int, bool>>* all = nullptr;
    int start = 0, frames = 0;
    size_t k = 0;
    bool next(EngineEvent& e) {
        for (; k < all->size(); ++k) {
            const auto [frame, key, on] = (*all)[k];
            if (frame < start || frame >= start + frames) continue;
            e = EngineEvent{};
            e.type = EngineEvent::Type::Note;
            e.time = static_cast<uint32_t>(frame - start);
            e.note.key = static_cast<int16_t>(key);
            e.note.type = on ? NoteEvent::Type::On : NoteEvent::Type::Off;
            e.note.velocity = 0.8;
            ++k;
            return true;
        }
        return false;
    }
};

// An instrument playing `notes`, in blocks of 64: its left channel, and
// the keys of the notes it reported over.
std::vector<double> playNotes(const DefinitionPtr& d,
                              const std::vector<std::tuple<int, int, bool>>& notes, int frames,
                              std::vector<int>& ended, const std::string& property = {}) {
    Engine engine(d);
    engine.activate(48000.0, 64, 0, 2);
    if (!property.empty()) engine.setProperty(0, property, true);  // a file, or the routes
    std::vector<double> left(static_cast<size_t>(frames)), right(static_cast<size_t>(frames));
    for (int start = 0; start < frames; start += 64) {
        const int n = std::min(64, frames - start);
        double* out[] = {left.data() + start, right.data() + start};
        BlockNotes events{&notes, start, n};
        engine.process<double>(nullptr, out, n, events);
        const NoteOutput& o = engine.noteOutput();
        for (int i = 0; i < o.count(); ++i)
            if (o[i].kind == NoteOutput::Kind::End) ended.push_back(o[i].note.key);
    }
    return left;
}

const char* const kSpinner = R"(#include <supple/script.h>
struct Spin : Effect {
    static constexpr Info info = {.name = "Spin", .id = "com.example.spin"};
    Param go = toggle("Go", false);
    int n = 0;
    void process(Block& io) {
        while (go.on()) ++n;
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= 0.5;
    }
};
)";

}  // namespace

TEST(native_container_bounds_report_runtime_status_without_a_source_line) {
    script::detail::Instance instance;
    script::Array<double, 1> array;
    script::Buffer<double> buffer;
    buffer.resize(1);
    double data[1] = {1.0}, spare = 0.0;
    script::Channel channel{data, 1, &spare};
    script::InputChannel input{data, 1};
    script::Block block;
    block.spare_ = &spare;
    const auto read = [&]() SUPPLE_REALTIME {
        script::detail::CurrentScope scope(&instance);
        const double result = array[-1] + buffer[1] + channel[1] + input[-1];
        (void)block[-1];
        (void)block.sidechain(-1);
        (void)block.output(-1, 0);
        return result;
    };
    CHECK(read() == 0.0);
    CHECK(instance.status.outOfRange.load() == 7);
    CHECK(instance.status.outOfRangeLine.load() == 0);
    CHECK(!instance.status.silent.load());
}

// MIR's interpreter allocates on the audio thread, so only a
// Debug player honours SUPPLE_SCRIPT_INTERPRET; a shipped one compiles to
// machine code whatever the environment says.
TEST(only_a_debug_player_runs_scripts_in_the_interpreter) {
#if defined(_WIN32)
    _putenv_s("SUPPLE_SCRIPT_INTERPRET", "1");
#else
    setenv("SUPPLE_SCRIPT_INTERPRET", "1", 1);
#endif
    const auto d = compileText(libraryScript("tilt"));
#if defined(_WIN32)
    _putenv_s("SUPPLE_SCRIPT_INTERPRET", "");
#else
    unsetenv("SUPPLE_SCRIPT_INTERPRET");
#endif
    const auto* program = dynamic_cast<const scriptc::Program*>(d->code().get());
    CHECK(program != nullptr);
#ifdef NDEBUG
    CHECK(program && !program->interpreted());
#else
    CHECK(program && program->interpreted());
#endif
}

TEST(a_script_becomes_a_definition_with_its_keys_units_and_ids) {
    const auto d = compileText(libraryScript("tilt"));
    CHECK(d->info().id == "com.example.tilt" && d->info().name == "Tilt" &&
          d->info().vendor == "Example");
    CHECK(d->info().stateTag.size() == 4 && d->info().stateTag == stateTagFor("com.example.tilt"));
    CHECK(d->info().offers(2) && d->info().offers(1));
    const ParamTable& t = d->params();
    CHECK(t.count() == 3);
    const ParamDef& pivot = t.at(1);
    CHECK(pivot.unit == supple::Unit::Hertz && pivot.taper == Taper::Log && pivot.hostTapered());
    CHECK(t.at(0).hostTapered());  // linear, but normalized for semantic hosts
    CHECK(t.at(2).smoothing == 20.0);
    CHECK(d->meaning().params[1].key == "pivot");
    CHECK(d->meaning().patchType == "supple.tilt-patch/1.0");
    const auto percent = compileText(R"(#include <supple/script.h>
struct P : Effect {
    static constexpr Info info = {.name = "P", .id = "com.example.p"};
    Param mix = percent("Mix", 25);
    Param mode = choice("Mode", {"Soft Clip", "Hard"}, 1);
    Param slope = choice("Slope", {"12 dB/oct", "24 dB/oct"}, 0).keys({"db12", "db24"});
    void process(Block& io) { io[0][0] *= mix; }
};
)");
    CHECK(percent->params().at(0).max == 1.0 && percent->params().at(0).def == 0.25);
    CHECK(percent->meaning().params[1].choiceKeys ==
          (std::vector<std::string>{"soft_clip", "hard"}));
    CHECK(percent->meaning().params[2].choiceKeys == (std::vector<std::string>{"db12", "db24"}));
}

TEST(the_engine_plays_a_script_as_its_own_runner_does_bit_for_bit) {
    const auto d = compileText(libraryScript("tilt"));
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    setPlain(engine, d->params().at(0).id, 4.5);
    setPlain(engine, d->params().at(1).id, 700.0);
    const std::vector<double> played = render(engine, 4096);

    // The runner gets what the engine hands the script: the host value's
    // plain value, which a log taper rounds to its own grid.
    scripttest::JitRunner runner(std::static_pointer_cast<const scriptc::Program>(d->code()),
                                 48000.0, 64, 2);
    const ParamTable& t = d->params();
    runner.setScript(0, toPlain(t.at(0), toHost(t.at(0), 4.5)));
    runner.setScript(1, toPlain(t.at(1), toHost(t.at(1), 700.0)));
    runner.prepare();
    runner.update();
    scripttest::Audio audio(2, 4096);
    uint32_t seed = 1;
    for (int i = 0; i < 4096; ++i) {
        seed = seed * 1664525u + 1013904223u;
        audio.data[0][static_cast<size_t>(i)] = audio.data[1][static_cast<size_t>(i)] =
            (seed >> 9) / 8388608.0 - 1.0;
    }
    runner.process(audio, 64);
    size_t first = 0;
    while (first < played.size() && played[first] == audio.data[0][first]) ++first;
    CHECK_MSG(first == played.size(), "first difference at %zu: %.17g vs %.17g", first,
              first < played.size() ? played[first] : 0.0,
              first < played.size() ? audio.data[0][first] : 0.0);
}

TEST(spectral_whisper_is_identical_across_host_block_sizes) {
    const auto d = compileText(exampleScript("spectral.cpp"));
    Engine small(d), large(d);
    small.activate(48000.0, 1024, 2, 2);
    large.activate(48000.0, 1024, 2, 2);
    setPlain(small, d->params().at(0).id, 2.0);
    setPlain(large, d->params().at(0).id, 2.0);
    CHECK(render(small, 4096, 64) == render(large, 4096, 1024));
}

TEST(a_reset_returns_the_script_to_what_prepare_left) {
    const auto d = compileText(libraryScript("tilt"));
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    setPlain(engine, d->params().at(0).id, -3.0);
    const std::vector<double> first = render(engine, 2048);
    engine.reset();
    CHECK(render(engine, 2048) == first);
}

// The whole struct when its code names no audio state (an export, a
// handwritten NativeCode); else the runtime record and the members named.
TEST(an_audio_state_copy_is_the_whole_struct_unless_members_are_named) {
    using Native = script::native_held::Held;
    using Code = script::detail::NativeCode<Native>;
    const Code full(
        [](const Native& m) { return script::detail::NamedMembers{{&m.gain, "gain"}}; });
    const Code typed(
        [](const Native& m) { return script::detail::NamedMembers{{&m.gain, "gain"}}; },
        &script::native_held::heldAudioState);
    script::detail::Instance record;
    record.sampleRate = 44100.0;
    for (const Code* code : {&full, &typed}) {
        Native from, to;
        script::detail::Instance::bind(from, &record);
        {
            const script::detail::Preparing preparing(record);
            from.prepare();
        }
        from.level = 2.0;
        code->copyAudioState(&to, &from);
        CHECK(to.sampleRate() == 44100.0);  // the record, bound
        CHECK(to.level == 2.0 && to.prepares == 1 && to.history.size() == 44);
        CHECK(to.table.size() == (code == &full ? 44 : 0));
    }
}

// What a stock build passes NativeCode; an export (catalogFields alone) passes
// nothing, and so copies the whole struct and prepares again for any change.
TEST(only_a_stock_catalog_carries_what_the_compiler_found) {
    const auto d = compileText(libraryScript("tilt"));
    const auto* program = dynamic_cast<const scriptc::Program*>(d->code().get());
    CHECK(program != nullptr);
    if (!program) return;
    const auto fields = scriptc::catalogFields(*program, "tilt.cpp");
    CHECK(fields.count("STOCK") == 1 && fields.at("STOCK").empty());
    const std::string found = scriptc::stockArguments(*program);
    CHECK((found.find("nullptr") != std::string::npos) == program->audioStateMembers().empty());
    for (const auto& member : program->audioStateMembers())
        CHECK_MSG(found.find("dst." + member + " = src." + member + ";") != std::string::npos, "%s",
                  member.c_str());
    for (size_t i = 0; i < program->params().size(); ++i) {
        const std::string id = " " + std::to_string(program->params()[i].id) + "u,";
        CHECK((found.find(id) != std::string::npos) == program->prepareReads(i));
    }
    const std::string text = scriptc::substitute("Code({@NAMES@}@STOCK@);", fields);
    CHECK(text.find('@') == std::string::npos);
}

// Prepared again and again, at other sizes, with the struct changed between:
// each reset() returns to the last prepare(), allocating nothing, and the copy
// holds a buffer still all zero, or a line still empty, as its size alone.
TEST(a_reset_returns_to_the_last_prepare_from_a_copy_kept_without_empty_storage) {
    using Native = script::native_held::Held;
    using Code = script::detail::NativeCode<Native>;
    for (bool typed : {false, true}) {
        const auto d = makeScriptDefinition(std::make_shared<const Code>(
            [](const Native& m) { return script::detail::NamedMembers{{&m.gain, "gain"}}; },
            typed ? &script::native_held::heldAudioState : nullptr));
        CHECK(d != nullptr);
        if (!d) continue;
        script::detail::Instance record;
        Generation g(d->code(), d->params(), d->properties(), &record);
        const ParamValues values(d->params());
        const size_t before = script::detail::bufferAllocations();
        g.prepare({48000.0, 64, 2, false}, values, 0);
        // The struct's table and history; the copy's history is its size
        // alone, and its table (all but zero) is held only when it is copied.
        CHECK(script::detail::bufferAllocations() - before == (typed ? 2u : 3u));
        for (double rate : {48000.0, 96000.0, 96000.0, 44100.0}) {
            g.prepare({rate, 64, 2, false}, values, 0);
            Native& held = *static_cast<Native*>(g.self());
            const int n = static_cast<int>(rate / 1000.0);
            CHECK(held.history.size() == n && held.table.size() == n);
            CHECK(held.prepares == 1);
            held.level = 7.0;
            held.history[n - 1] = 1.0;
            for (int i = 0; i < 20; ++i) held.line.push(1.0);
            held.table[0] = -1.0;  // what audio code never does
            const size_t kept = script::detail::bufferAllocations();
            g.reset();
            CHECK(script::detail::bufferAllocations() == kept);
            CHECK(held.level == 0.0 && held.prepares == 1);
            CHECK(held.history.size() == n && held.history[n - 1] == 0.0);
            CHECK(held.line.read(0.0) == 0.0 && held.line.read(10.0) == 0.0);
            // A typed copy leaves a member it does not name as it is.
            CHECK(held.table[0] == (typed ? -1.0 : 1.0));
            held.table[0] = 1.0;
            g.reset();  // twice: the same
            CHECK(held.level == 0.0 && held.history[n - 1] == 0.0 && held.table[0] == 1.0);
        }
        // The kept copy's flag lasts only as long as prepare(): a copy now
        // holds its storage, zeros or not.
        const size_t after = script::detail::bufferAllocations();
        const Native& held = *static_cast<const Native*>(g.self());
        script::Buffer<double> copy;
        copy = held.history;
        CHECK(copy.size() == held.history.size());
        CHECK(script::detail::bufferAllocations() == after + 1);
    }
}

// A script's text beside this file.
std::string restartScript(const char* file) {
    std::ifstream in(std::filesystem::path(__FILE__).parent_path() / file);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

constexpr const char* kInterpreter = "interpreter";
// The interpreter is a diagnostic, and allocates in process().
struct InterpreterAllocates {
    explicit InterpreterAllocates(const char* way) {
        if (way == kInterpreter) disabled.emplace();
    }
    std::optional<rt::ScopedRtsanDisabler> disabled;
};

// `file`'s script three ways: machine code, the interpreter and C++.
template <class Native>
std::vector<std::pair<const char*, DefinitionPtr>> threeWays(
    const char* file, script::detail::NamedMembers (*names)(const Native&)) {
    std::vector<std::pair<const char*, DefinitionPtr>> all;
    for (bool interpret : {false, true}) {
        auto result = scriptc::compile(restartScript(file), {.interpret = interpret});
        CHECK_MSG(result.program != nullptr, "%s", scriptc::toText(result.diagnostics).c_str());
        if (result.program)
            all.emplace_back(interpret ? kInterpreter : "machine code",
                             makeScriptDefinition(std::move(result.program)));
    }
    all.emplace_back("C++", makeScriptDefinition(
                                std::make_shared<const script::detail::NativeCode<Native>>(names)));
    return all;
}

TEST(retiring_the_last_parameters_leaves_no_controls_in_either_build) {
    using Native = script::native_restarts::OnceTable;
    const auto ways = threeWays<Native>("once_table.h", nullptr);
    for (const auto& [way, d] : ways) {
        CHECK_MSG(d != nullptr, "%s", way);
        if (!d) continue;
        CHECK(d->params().count() == 0);
        const PatchCodec codec(*d);
        CHECK(codec.meaning().retiredKeys == (std::vector<std::string>{"table_size", "normalize"}));
    }
}

// A script's author need not know that a host stops and starts a plugin.
TEST(an_activation_is_a_new_instances_whatever_prepare_takes_for_granted) {
    namespace N = script::native_restarts;
    const auto none = [](const auto&) { return script::detail::NamedMembers{}; };
    auto all = threeWays<N::OnceTable>("once_table.h", none);
    for (auto& way : threeWays<N::SumTable>("sum_table.h", none)) all.push_back(std::move(way));
    for (const auto& [way, d] : all) {
        CHECK(d != nullptr);
        if (!d) continue;
        const InterpreterAllocates allowed(way);
        Engine again(d);
        for (double rate : {48000.0, 48000.0, 48000.0, 44100.0, 96000.0, 48000.0}) {
            again.activate(rate, 64, 2, 2);
            Engine fresh(d);
            fresh.activate(rate, 64, 2, 2);
            const auto want = render(fresh, 256);
            CHECK(std::any_of(want.begin(), want.end(), [](double x) { return x != 0.0; }));
            CHECK_MSG(render(again, 256) == want, "%s as %s at %g Hz", d->info().id.c_str(), way,
                      rate);
            again.deactivate();
        }
    }
}

namespace supple::script::native_restarts {
int prepared = 0;
struct Counted : Effect {
    static constexpr Info info = {.name = "C", .id = "com.example.counted"};
    Param size = integer("Size", 1, 9, 4);
    Param gain = percent("Gain", 50);
    int n = 0;
    void prepare() {
        ++prepared;
        n = size.index();
    }
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) io[0][i] *= gain * n;
    }
};
}  // namespace supple::script::native_restarts

// A second activation runs prepare() only for something it can have read.
TEST(prepare_runs_again_only_when_what_it_reads_has_changed) {
    namespace N = script::native_restarts;
    using Code = script::detail::NativeCode<N::Counted>;
    const auto names = [](const N::Counted& m) {
        return script::detail::NamedMembers{{&m.size, "size"}, {&m.gain, "gain"}};
    };
    const std::uint32_t size = Code(names).params()[0].id;
    for (bool told : {false, true}) {
        const auto d = makeScriptDefinition(
            told ? std::make_shared<const Code>(names, nullptr, std::vector<std::uint32_t>{size})
                 : std::make_shared<const Code>(names));
        CHECK(d != nullptr);
        if (!d) return;
        Engine engine(d);
        const auto prepares = [&](double rate = 48000.0, int block = 64, int channels = 2) {
            N::prepared = 0;
            engine.activate(rate, block, channels, channels);
            render(engine, 64);
            engine.deactivate();
            return N::prepared;
        };
        CHECK(prepares() == 1);
        CHECK(prepares() == 0);
        CHECK(prepares(44100.0) == 1);
        CHECK(prepares(44100.0) == 0);
        CHECK(prepares(44100.0, 128) == 1);
        engine.setOffline(true);
        CHECK(prepares(44100.0, 128) == 1);
        CHECK(prepares(44100.0, 128) == 0);
        setPlain(engine, size, 7.0);
        CHECK(prepares(44100.0, 128) == 1);
        setPlain(engine, d->params().at(1).id, 80.0);
        CHECK(prepares(44100.0, 128) == (told ? 0 : 1));
        CHECK(prepares(44100.0, 128) == 0);
    }
}

TEST(the_compiler_finds_the_parameters_prepare_can_read) {
    const auto d = compileText(R"(#include <supple/script.h>
struct Knobs { Param depth = percent("Depth", 5); Param rate = percent("Rate", 5); };
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.reads"};
    Param here = percent("Here", 5);
    Param called = percent("Called", 5);
    Param played = percent("Played", 5);
    Param reached = percent("Reached", 5);
    Group<Knobs, 2> knobs = group("Knobs");
    double a = 0.0;
    void prepare() { a = here + helper() + of(reached) + knobs[1].depth; }
    double helper() { return called; }
    double of(const Param& p) { return p; }
    void process(Block& io) { io[0][0] = a * played * knobs[0].rate; }
};
)");
    if (!d) return;
    std::string found;
    for (size_t i = 0; i < d->code()->params().size(); ++i)
        if (d->code()->prepareReads(i)) found += d->code()->params()[i].key + " ";
    // A Group counts whole.
    CHECK_MSG(found == "here called reached knobs1.depth knobs1.rate knobs2.depth knobs2.rate ",
              "%s", found.c_str());
}

// restoreShared() gives a restart what the editor last saw, and nothing else:
// the sound is a new instance's.
TEST(a_display_scrolls_on_over_a_restart_when_its_script_asks) {
    using Native = script::native_restarts::Scroll;
    const auto ways = threeWays<Native>("scroll.h", [](const Native& m) {
        return script::detail::NamedMembers{
            {&m.ahead, "ahead"}, {&m.carry, "carry"}, {&m.level, "level"}};
    });
    for (const auto& [way, d] : ways) {
        CHECK(d != nullptr);
        if (!d) continue;
        const InterpreterAllocates allowed(way);
        const uint32_t ahead = d->params().at(0).id, carry = d->params().at(1).id;
        // The trail (its spare place left out) and the head, as an editor gets them.
        const auto shown = [](Engine& e) {
            std::vector<unsigned char> bytes;
            e.processor().telemetryTaken();
            const auto& channel = e.processor().editorChannel();
            std::uint64_t window = 0, picture = 0;
            CHECK(channel->take(bytes, window));
            std::vector<unsigned char> second;
            CHECK(channel->take(second, picture));
            CHECK(bytes == second);
            CHECK(!channel->take(bytes, window));
            CHECK(!channel->take(second, picture));
            std::vector<float> trail(4);
            std::memcpy(trail.data(), bytes.data(), 4 * sizeof(float));
            int head = 0;
            std::memcpy(&head, bytes.data() + bytes.size() - sizeof head, sizeof head);
            trail.push_back(static_cast<float>(head));
            return trail;
        };
        // Blocks of one value each, and what comes out.
        const auto play = [](Engine& e, std::initializer_list<double> values) {
            std::vector<double> out;
            for (double x : values) {
                std::vector<double> l(8, x), r(8, 0.0);
                double* io[] = {l.data(), r.data()};
                e.process(io, io, 8);
                out.insert(out.end(), l.begin(), l.end());
                out.insert(out.end(), r.begin(), r.end());
            }
            return out;
        };
        Engine fresh(d);
        fresh.activate(48000.0, 8, 2, 2);
        CHECK((shown(fresh) == std::vector<float>{-1, -1, -1, -1, 0}));
        const auto first = play(fresh, {0.5, 0.25});

        Engine engine(d);
        engine.activate(48000.0, 8, 2, 2);
        play(engine, {1, 2, 3, 4, 5});
        CHECK((shown(engine) == std::vector<float>{5, 2, 3, 4, 1}));
        float head = 1;
        for (bool changed : {false, true}) {  // the setup as it was, and a knob that restarts
            engine.deactivate();
            if (changed) setPlain(engine, ahead, 1.0);
            engine.activate(48000.0, 8, 2, 2);
            CHECK(engine.latency() == (changed ? 8 : 0));
            CHECK_MSG(shown(engine)[4] == head, "%s", way);
            CHECK(play(engine, {0.5, 0.25}) == first);
            head = head == 1 ? 3 : 1;
            CHECK(shown(engine)[4] == head);
        }
        CHECK((shown(engine) == std::vector<float>{0.25f, 0.5f, 0.25f, 0.5f, 1}));
        // A reset returns to what prepare() left: here, what it asked for.
        engine.reset();
        CHECK((shown(engine) == std::vector<float>{5, 0.5f, 0.25f, 4, 3}));
        CHECK(play(engine, {0.5, 0.25}) == first);
        // A script that does not ask starts its display again.
        engine.deactivate();
        setPlain(engine, carry, 0.0);
        engine.activate(48000.0, 8, 2, 2);
        CHECK((shown(engine) == std::vector<float>{-1, -1, -1, -1, 0}));
        play(engine, {1, 2});
        engine.deactivate();
        engine.activate(48000.0, 8, 2, 2);
        CHECK((shown(engine) == std::vector<float>{-1, -1, -1, -1, 0}));
    }
}

// What prepare() makes of the members it asked for is what plays: a reset has
// the storage it sized, and the host the latency it set.
TEST(what_prepare_makes_of_restored_members_is_kept_with_them) {
    const auto script = [](const char* members) {
        return compileText(std::string(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.restored"};
)") + members + "};\n");
    };
    const auto sized = script(R"(
    Shared<int> count;
    Buffer<double> hist;
    int at = 0;
    void prepare() {
        restoreShared();
        hist.resize(max(64, count.get()));
    }
    void process(Block& io) {
        count.set(4096);
        hist[at] = io[0][0];
        at = at + 1 < hist.size() ? at + 1 : 0;
        io[0][0] = hist.size();
    }
)");
    const auto late = script(R"(
    Shared<int> mode;
    int have = 0;
    void prepare() {
        restoreShared();
        have = mode.get() * 32;
        setLatency(have);
    }
    void process(Block& io) {
        mode.set(1);
        io[0][0] = have;
    }
)");
    if (!sized || !late) return;
    Engine a(sized), b(late);
    for (int k = 0; k < 3; ++k) {
        a.activate(48000.0, 64, 2, 2);
        CHECK(render(a, 64)[0] == (k ? 4096 : 64));
        const size_t before = script::detail::bufferAllocations();
        a.reset();
        CHECK(script::detail::bufferAllocations() == before);
        CHECK(render(a, 64)[0] == (k ? 4096 : 64));
        a.deactivate();
        b.activate(48000.0, 64, 2, 2);
        CHECK(b.latency() == (k ? 32 : 0));
        CHECK(render(b, 64)[0] == b.latency());
        b.reset();
        CHECK(render(b, 64)[0] == b.latency());
        b.deactivate();
    }
}

// What a script has not measured yet reads as its default, never as 0 dB.
TEST(a_readout_starts_at_its_default_and_keeps_its_value_over_an_edit) {
    const std::string text = R"(#include <supple/script.h>
struct M : Effect {
    static constexpr Info info = {.name = "M", .id = "com.example.measured"};
    Param level = decibels("Level", -90, 0, -60).meter();
    int heard = 0;
    void process(Block& io) {
        heard += io.frames;
        if (heard > 24000) level.set(-12.0);
    }
};
)";
    std::string deaf = text;
    deaf.replace(deaf.find("heard > 24000"), 13, "heard < 0");
    const auto d = compileText(text), next = compileText(deaf);
    if (!d || !next) return;
    Engine engine(d);
    const auto after = [&](int frames) {
        render(engine, frames);
        return toPlain(d->params().at(0), engine.store().get(0));
    };
    for (int k = 0; k < 2; ++k) {
        engine.activate(48000.0, 64, 2, 2);
        CHECK_NEAR(after(16000), -60.0, 1e-9);
        CHECK_NEAR(after(24000), -12.0, 1e-9);
        engine.reset();
        CHECK_NEAR(after(16000), -60.0, 1e-9);
        CHECK_NEAR(after(24000), -12.0, 1e-9);
        engine.deactivate();
    }
    engine.activate(48000.0, 64, 2, 2);
    CHECK_NEAR(after(40000), -12.0, 1e-9);
    CHECK(engine.processor().swap(next->code(), ParamValues(d->params())));
    CHECK_NEAR(after(16000), -12.0, 1e-9);
    engine.processor().collect();
}

// The routes read each build's Source members where that build has them: an
// edit may move one, or take away a large array before it.
TEST(an_edit_that_moves_a_source_keeps_its_routes) {
    const auto script = [](const char* before) {
        return std::string(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.moved"};
)") + before + R"(
    Source lfo = source("LFO");
    Param level = percent("Level", 0).modulated();
    void process(Block& io) {
        lfo.set(0.5);
        for (int i = 0; i < io.frames; ++i) io[0][i] = level.routed(i);
    }
};
)";
    };
    const auto plain = compileText(script(""));
    const auto small = compileText(script("    Array<double, 100> before = {0.9};\n"));
    const auto large = compileText(script("    Array<double, 1000000> before;\n"));
    if (!plain || !small || !large) return;
    for (const auto& [from, to] : {std::pair{plain, small}, {small, plain}, {large, plain}}) {
        CHECK(sameShape(*to, *from));
        Engine engine(from);
        engine.activate(48000.0, 64, 2, 2);
        engine.setProperty(static_cast<size_t>(from->meaning().routes), "lfo>level 100.0\n", true);
        CHECK_NEAR(render(engine, 512).back(), 0.5, 1e-12);
        CHECK(engine.processor().swap(to->code(), ParamValues(from->params())));
        CHECK_NEAR(render(engine, 4096).back(), 0.5, 1e-12);
        engine.processor().collect();
    }
}

// Through the engine: played, reset, played again the same, by either copy.
TEST(a_native_struct_resets_the_same_by_its_audio_state_or_whole) {
    using Native = script::native_held::Held;
    using Code = script::detail::NativeCode<Native>;
    std::vector<double> played[2];
    for (bool typed : {false, true}) {
        const auto d = makeScriptDefinition(std::make_shared<const Code>(
            [](const Native& m) { return script::detail::NamedMembers{{&m.gain, "gain"}}; },
            typed ? &script::native_held::heldAudioState : nullptr));
        CHECK(d != nullptr);
        if (!d) continue;
        Engine engine(d);
        engine.activate(48000.0, 64, 2, 2);
        const std::vector<double> first = render(engine, 2048);
        engine.reset();
        CHECK(render(engine, 2048) == first);
        engine.reset();
        CHECK(render(engine, 2048) == first);
        played[typed ? 1 : 0] = first;
    }
    CHECK(played[0] == played[1]);
}

TEST(a_script_that_spins_is_stopped_and_silent_and_says_where) {
    const auto d = compileText(kSpinner);
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(std::fabs(render(engine, 256).back()) > 0.0);
    setPlain(engine, d->params().at(0).id, 1.0);
    const std::vector<double> out = render(engine, 256);
    CHECK(out.back() == 0.0);
    const auto& status = engine.processor().instance().status;
    CHECK(status.budgetExceeded.load() >= 1);
    CHECK(status.budgetLine.load() == 7);
    // Off again, it stays stopped until it is prepared again.
    setPlain(engine, d->params().at(0).id, 0.0);
    CHECK(render(engine, 256).back() == 0.0);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(std::fabs(render(engine, 256).back()) > 0.0);
}

TEST(a_script_whose_prepare_asks_for_too_much_memory_is_stopped_and_not_swapped_in) {
    const std::string fits = R"(#include <supple/script.h>
struct Big : Effect {
    static constexpr Info info = {.name = "Big", .id = "com.example.big"};
    Buffer<double> table;
    DelayLine line;
    void prepare() {
        table.resize(1 << 20);
        line.prepare(1000);
    }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= 0.5;
    }
};
)";
    // A line of 2^27 samples is the limit on its own; after the table it
    // passes it, and is refused before anything is allocated.
    std::string tooBig = fits;
    tooBig.replace(tooBig.find("line.prepare(1000)"), 18, "line.prepare((1 << 27) - 4)");
    const auto good = compileText(fits), bad = compileText(tooBig);
    Engine stopped(bad);
    stopped.activate(48000.0, 64, 2, 2);
    const auto& status = stopped.processor().instance().status;
    CHECK(status.memoryRefused.load());
    CHECK(status.silent.load());
    CHECK(render(stopped, 256).back() == 0.0);
    stopped.reset();
    CHECK(render(stopped, 256).back() == 0.0);  // until it is prepared again

    Engine running(good);
    running.activate(48000.0, 64, 2, 2);
    CHECK(!running.processor().instance().status.memoryRefused.load());
    CHECK(std::fabs(render(running, 256).back()) > 0.0);
    CHECK(!running.processor().swap(bad->code(), ParamValues(good->params())));
    CHECK(running.processor().swapRefusedMemory());
    CHECK(!running.processor().instance().status.memoryRefused.load());
    CHECK(std::fabs(render(running, 256).back()) > 0.0);
}

TEST(a_new_compile_replaces_the_running_one_with_a_crossfade) {
    // Stateless, so the new code's output is the reference's exactly.
    const std::string level = R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.level"};
    Param level = decibels("Level", -12, 12, 0);
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= dbToGain(level);
    }
};
)";
    std::string louder = level;
    louder.replace(louder.find("*= dbToGain"), 11, "*= 2.0 * dbToGain");
    const auto d = compileText(level);
    const auto next = compileText(louder);
    CHECK(sameShape(*next, *d));
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    const std::vector<double> before = render(engine, 512);
    ParamValues values(d->params());
    engine.processor().swap(next->code(), values);
    // During the fade the output lies between the two; past it, the new code's.
    const std::vector<double> fading = render(engine, 64);
    CHECK(std::fabs(fading[32]) > std::fabs(before[32]) &&
          std::fabs(fading[32]) < 2.0 * std::fabs(before[32]));
    render(engine, 512);
    Engine reference(next);
    reference.activate(48000.0, 64, 2, 2);
    CHECK(render(engine, 512) == render(reference, 512));
    engine.processor().collect();
}

TEST(replacement_crossfades_each_output_bus_independently) {
    const std::string source = R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.level",
                                  .outputs = {"First", "Second"}};
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            io[0][i] = 1.0;
            io.output(0, 0)[i] += 1.0;
            io.output(1, 0)[i] += 2.0;
        }
    }
};
)";
    std::string louder = source;
    for (size_t at = 0; (at = louder.find("1.0", at)) != std::string::npos; at += 3)
        louder.replace(at, 3, "3.0");
    louder.replace(louder.find("+= 2.0"), 6, "+= 6.0");
    const auto d = compileText(source), next = compileText(louder);
    ScriptProcessor processor(d);
    ParamValues values(d->params());
    processor.prepare({.sampleRate = 1000.0, .maxBlockSize = 16, .channels = 1}, values);
    processor.swap(next->code(), values);
    double main[16]{}, first[16]{}, second[16]{};
    double* mainBus[] = {main};
    double* firstBus[] = {first};
    double* secondBus[] = {second};
    double* const* auxiliary[] = {firstBus, secondBus};
    supple::Block block;
    block.data = mainBus;
    block.channels = 1;
    block.frames = 16;
    block.auxOutputs = 2;
    block.auxData = auxiliary;
    const auto process = [](ScriptProcessor& p, supple::Block& b) SUPPLE_REALTIME { p.process(b); };
    process(processor, block);
    for (int i = 0; i < 16; ++i) {
        const double t = std::min(1.0, i / 10.0);
        CHECK_NEAR(main[i], 1.0 + 2.0 * t, 1e-12);
        CHECK_NEAR(first[i], main[i], 1e-12);
        CHECK_NEAR(second[i], 2.0 * main[i], 1e-12);
    }
    processor.collect();
}

TEST(an_edit_to_what_describes_the_plugin_redefines_it) {
    const std::string base = R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.level"};
    Param level = decibels("Level", -12, 12, 0);
    void process(Block& io) {}
};
)";
    const auto d = compileText(base);
    auto edited = [&](const char* from, const char* to) {
        std::string text = base;
        text.replace(text.find(from), std::string(from).size(), to);
        return compileText(text);
    };
    CHECK(sameShape(*edited("void process(Block& io) {}", "void process(Block& io) { }"), *d));
    // The struct is laid out differently, which is no one else's business.
    CHECK(sameShape(*edited("    Param level", "    double before = 0;\n    Param level"), *d));
    CHECK(sameShape(*edited("Param level = decibels(\"Level\", -12, 12, 0)",
                            "Param loud = decibels(\"Level\", -12, 12, 0).withKey(\"level\")"),
                    *d));
    CHECK(!sameShape(*edited("12, 0)", "12, 0).withKey(\"gain\")"), *d));
    CHECK(!sameShape(*edited("12, 0)", "12, 0).help(\"How loud.\")"), *d));
    CHECK(!sameShape(*edited("\"com.example.level\"", "\"com.example.level\", .latency = 4"), *d));
    CHECK(!sameShape(*edited("\"com.example.level\"", "\"com.example.level\", .tail = 100"), *d));
    CHECK(!sameShape(
        *edited("\"com.example.level\"", "\"com.example.level\", .retiredKeys = {\"old_level\"}"),
        *d));
}

TEST(a_replacement_reporting_another_latency_is_not_swapped) {
    const std::string source = R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.level"};
    void prepare() { setLatency(4); }
    void process(Block& io) {}
};
)";
    std::string later = source;
    later.replace(later.find("setLatency(4)"), 13, "setLatency(8)");
    const auto d = compileText(source), same = compileText(source), next = compileText(later);
    ScriptProcessor processor(d);
    ParamValues values(d->params());
    processor.prepare({.sampleRate = 48000.0, .maxBlockSize = 16, .channels = 1}, values);
    CHECK(processor.latencySamples() == 4);
    CHECK(!processor.swap(next->code(), values));
    CHECK(processor.swap(same->code(), values));
    processor.collect();
}

TEST(a_replacement_prepares_with_the_running_voice_count_and_offline_mode) {
    const std::string source = R"(#include <supple/script.h>
struct I : Instrument {
    static constexpr Info info = {.name = "I", .id = "com.example.count", .voices = 4};
    double counted = 0;
    void prepare() { counted = voiceCount() + (offline() ? 10 : 0); }
    void startVoice(int v) {}
    void releaseVoice(int v) { voiceFinished(v); }
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) io[0][i] = counted;
    }
};
)";
    std::string next = source;
    next.replace(next.find("io[0][i] = counted"), 18, "io[0][i] = counted + 0.0");
    const auto d = compileText(source), replacement = compileText(next);
    Engine engine(d);
    engine.setOffline(true);
    engine.activate(48000.0, 64, 0, 2);
    CHECK(render(engine, 64).back() == 14.0);
    ParamValues values(d->params());
    CHECK(engine.processor().swap(replacement->code(), values));
    render(engine, 1024);  // past the fade
    CHECK(render(engine, 64).back() == 14.0);
    engine.processor().collect();
}

TEST(offline_reports_the_host_render_mode_as_it_changes) {
    const auto d = compileText(R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.offline"};
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) io[0][i] = offline() ? 1.0 : 0.0;
    }
};
)");
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(render(engine, 64).back() == 0.0);
    engine.setOffline(true);
    CHECK(render(engine, 64).back() == 1.0);
}

TEST(replacements_wait_for_retirement_room_without_destroying_audio_state) {
    const auto d = compileText(R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.level"};
    Shared<double> level;
    void process(Block& io) { level.set(1.0); }
};
)");
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    std::vector<std::weak_ptr<SharedChannel>> channels;
    channels.push_back(engine.processor().editorChannel());
    for (int k = 0; k < 12; ++k) {
        engine.processor().swap(d->code(), ParamValues(d->params()));
        render(engine, 64);
        // The queue holds eight retired generations. Once it is full,
        // another fade must wait; only collect() may destroy audio state.
        if (k < 9) channels.push_back(engine.processor().editorChannel());
        for (const auto& channel : channels) CHECK(!channel.expired());
    }
    engine.processor().collect();
    render(engine, 512);
    engine.processor().collect();
    for (const auto& channel : channels) CHECK(channel.expired());
}

TEST(code_that_indexed_out_of_range_still_crossfades_and_its_faults_stay_its_own) {
    // The old code reads past its block every time; the replacement does not.
    const std::string level = R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.level"};
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= 1.0 + io[c][io.frames];
    }
};
)";
    std::string louder = level;
    louder.replace(louder.find("1.0 + io[c][io.frames]"), 22, "2.0");
    const auto d = compileText(level);
    const auto next = compileText(louder);
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    const std::vector<double> before = render(engine, 512);
    const auto& status = engine.processor().instance().status;
    CHECK(status.outOfRange.load() >= 1);
    engine.processor().swap(next->code(), ParamValues(d->params()));
    const std::vector<double> fading = render(engine, 64);
    CHECK(std::fabs(fading[32]) > std::fabs(before[32]) &&
          std::fabs(fading[32]) < 2.0 * std::fabs(before[32]));
    CHECK(status.outOfRange.load() == 0);
    render(engine, 512);
    CHECK(status.outOfRange.load() == 0);
    CHECK(!status.silent.load());
    engine.processor().collect();
}

TEST(a_new_compile_is_prepared_beside_the_one_playing) {
    // swap() runs the new code's prepare() on this thread while another
    // plays the old: they must share nothing a hook writes (TSan says if
    // they do), such as the loop budget.
    const auto d = compileText(R"(#include <supple/script.h>
struct W : Effect {
    static constexpr Info info = {.name = "W", .id = "com.example.work"};
    double sum = 0.0;
    void prepare() {
        for (int k = 0; k < 1000; ++k) sum += 1.0;
    }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= 0.5;
    }
};
)");
    if (!d) return;
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    std::atomic<bool> done{false};
    std::thread audio([&] {
        while (!done.load()) render(engine, 256);
    });
    const ParamValues values(d->params());
    for (int k = 0; k < 20; ++k) {
        engine.processor().swap(d->code(), values);
        engine.processor().collect();
    }
    done = true;
    audio.join();
    engine.processor().collect();
    CHECK(engine.processor().instance().status.budgetExceeded.load() == 0);
}

TEST(script_reads_are_bounded_and_reject_io_errors) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("supple-script-read-" + std::to_string(processId()) + ".cpp");
    std::string text;
    CHECK(!readScript(std::filesystem::temp_directory_path(), text));
    {
        std::ofstream out(path, std::ios::binary);
        out << std::string(scriptc::kMaxScriptBytes, 'x');
    }
    CHECK(readScript(path, text));
    CHECK(text.size() == scriptc::kMaxScriptBytes);
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        out << std::string(scriptc::kMaxScriptBytes, 'y');
    }
    CHECK(!readScript(path, text));
    CHECK(text.size() <= scriptc::kMaxScriptBytes + 1);
    std::filesystem::remove(path);
}

TEST(library_script_names_preserve_native_unicode_paths) {
    const auto root = std::filesystem::temp_directory_path() /
                      ("supple-script-names-" + std::to_string(processId()));
    const auto name = files::fromUtf8("\xe9\x9f\xb3\xe6\xa5\xbd-\xf0\x9f\x8e\xb5");
    auto filename = name;
    filename += ".cpp";
    const auto script = root / name / filename;
    std::filesystem::create_directories(script.parent_path());
    {
        std::ofstream out(script, std::ios::binary);
    }
    const auto found = libraryScripts(root);
    CHECK(found.size() == 1);
    if (found.size() == 1) CHECK(found[0] == script);
    std::filesystem::remove_all(root);
}

TEST(the_library_lists_a_plugin_per_script_that_compiles) {
    const std::vector<DefinitionPtr> plugins = catalog().list();
    CHECK(plugins.size() == 3);
    CHECK(catalog().find("com.example.tilt") != nullptr);
    const DefinitionPtr pluck = catalog().find("com.example.pluck");
    CHECK(pluck != nullptr && pluck->info().instrument() && pluck->info().voices == 4);
    CHECK(catalog().find("com.suppleaudio.script-player") != nullptr);
    CHECK(catalog().list()[0] == plugins[0]);  // unchanged, the same plugin
}

TEST(an_instrument_plays_its_notes_the_same_compiled_either_way_and_ends_each) {
    std::ifstream in(std::string(SUPPLE_SCRIPT_EXAMPLES) + "/synth.cpp");
    std::stringstream text;
    text << in.rdbuf();
    const auto jit = compileText(text.str());
    using Native = supple::script::native_synth::Synth;
    const auto native = makeScriptDefinition(
        std::make_shared<const supple::script::detail::NativeCode<Native>>([](const Native& m) {
            return script::detail::NamedMembers{{&m.attack, "attack"}, {&m.release, "release"},
                                                {&m.cutoff, "cutoff"}, {&m.rate, "rate"},
                                                {&m.voices, "voices"}, {&m.glide, "glide"},
                                                {&m.level, "level"},   {&m.lfo, "lfo"}};
        }));
    CHECK(jit != nullptr && native != nullptr);
    if (!jit || !native) return;
    CHECK(jit->info().instrument() && jit->info().takesNotes() && jit->info().voices == 8);

    // A chord, a note stolen from it (nine notes on eight voices), released.
    std::vector<std::tuple<int, int, bool>> notes = {{10, 60, true},    {100, 64, true},
                                                     {300, 67, true},   {2000, 60, false},
                                                     {2500, 64, false}, {3000, 67, false}};
    for (int k = 0; k < 6; ++k) {
        notes.push_back({400 + k, 70 + k, true});
        notes.push_back({3100 + k, 70 + k, false});
    }
    std::vector<int> jitEnded, nativeEnded;
    // The LFO and the velocity moving the cutoff, as the Wah factory patch does.
    const std::string wah = "lfo>cutoff 1.5\nvelocity>cutoff 1.0\n";
    const auto a = playNotes(jit, notes, 24000, jitEnded, wah);
    const auto b = playNotes(native, notes, 24000, nativeEnded, wah);
    CHECK(a == b);
    CHECK(jitEnded == nativeEnded);
    std::vector<int> unrouted;
    CHECK(playNotes(jit, notes, 24000, unrouted) != a);  // the routes are heard
    CHECK(jit->presets().size() == 1 && jit->presets()[0].texts.size() == 1 &&
          jit->presets()[0].texts[0].second == wah);
    double peak = 0.0;
    for (int i = 400; i < 2000; ++i) peak = std::max(peak, std::abs(a[static_cast<size_t>(i)]));
    CHECK(peak > 0.01);
    // Every note ended once (the first one stolen), and then silence.
    std::vector<int> sorted = jitEnded;
    std::sort(sorted.begin(), sorted.end());
    CHECK(sorted == (std::vector<int>{60, 64, 67, 70, 71, 72, 73, 74, 75}));
    for (int i = 23000; i < 24000; ++i) CHECK(a[static_cast<size_t>(i)] == 0.0);
}

TEST(a_sampler_plays_its_file_the_same_compiled_either_way_and_ends_with_it) {
    const auto jit = compileText(exampleScript("sampler.cpp"));
    using Native = supple::script::native_sampler::Sampler;
    using Code = supple::script::detail::NativeCode<Native>;
    const auto native = makeScriptDefinition(std::make_shared<const Code>([](const Native& m) {
        return script::detail::NamedMembers{{&m.root, "root"},
                                            {&m.attack, "attack"},
                                            {&m.release, "release"},
                                            {&m.level, "level"},
                                            {&m.sample, "sample"}};
    }));
    CHECK(jit != nullptr && native != nullptr);
    if (!jit || !native) return;
    CHECK(jit->properties().count() == 1 && jit->properties().at(0).isFile());
    CHECK(jit->meaning().properties.at(0).key == "sample");
    // A tenth of a second of a fading 440 Hz tone.
    const std::string tone = writeWav("tone.wav", 4800, [](int n) {
        return 0.5 * std::sin(2.0 * 3.141592653589793 * 440.0 * n / 48000.0) *
               std::exp(-n / 2000.0);
    });
    // The root key, and an octave up (twice as fast), both held long.
    const std::vector<std::tuple<int, int, bool>> notes = {
        {10, 60, true}, {500, 72, true}, {20000, 60, false}, {20000, 72, false}};
    std::vector<int> jitEnded, nativeEnded;
    const auto a = playNotes(jit, notes, 24000, jitEnded, tone);
    const auto b = playNotes(native, notes, 24000, nativeEnded, tone);
    std::filesystem::remove(tone);
    CHECK(a == b);
    double peak = 0.0;
    for (double x : a) peak = std::max(peak, std::abs(x));
    CHECK(peak > 0.05);
    // Each note ended with the sample, its key still down, and then silence.
    std::sort(jitEnded.begin(), jitEnded.end());
    CHECK(jitEnded == (std::vector<int>{60, 72}));
    for (int i = 5000; i < 24000; ++i) CHECK(a[static_cast<size_t>(i)] == 0.0);
}

TEST(a_files_peak_and_rms_over_any_range_are_what_its_samples_say) {
    // Over three levels of blocks (64, 4096, 262144 frames): each frame of
    // the output is a range's peak (left) and RMS (right), of ranges that
    // start and end anywhere, run past the file's end or hold nothing.
    const auto d = compileText(R"(#include <supple/script.h>
struct Levels : Effect {
    static constexpr Info info = {.name = "Levels", .id = "com.example.levels"};
    AudioFile s = audioFile("Sample");
    int n = 0;
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            const int from = n * 1171 - 300, to = from + 200000 - n * 791;
            io[0][i] = s.peak(0, from, to);
            io[1][i] = s.rms(0, from, to);
            ++n;
        }
    }
};
)");
    CHECK(d != nullptr);
    if (!d) return;
    constexpr int kFrames = 300000;
    auto shape = [](int n) {
        return (n == 123457 ? 0.95 : 0.0) + 0.5 * std::sin(n * 0.001) * std::sin(n * 0.37);
    };
    const std::string path = writeWav("levels.wav", kFrames, shape);
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    engine.setProperty(0, path, true);
    constexpr int kRanges = 384;
    std::vector<double> left(kRanges, 0.0), right(kRanges, 0.0);
    for (int start = 0; start < kRanges; start += 64) {
        double* io[] = {left.data() + start, right.data() + start};
        engine.process(io, io, 64);
    }
    std::filesystem::remove(path);
    for (int k = 0; k < kRanges; ++k) {
        const int from = k * 1171 - 300, to = from + 200000 - k * 791;
        double most = 0.0, sum = 0.0;
        for (int i = std::max(from, 0); i < std::min(to, kFrames); ++i) {
            const double x = static_cast<float>(shape(i));
            most = std::max(most, std::abs(x));
            sum += x * x;
        }
        CHECK(left[static_cast<size_t>(k)] == most);
        CHECK_NEAR(right[static_cast<size_t>(k)], to > from ? std::sqrt(sum / (to - from)) : 0.0,
                   1e-9);
    }
}

TEST(pitched_heads_preserve_treble_and_reject_audible_images_through_all_three_filter_lengths) {
    constexpr double tau = 6.283185307179586;
    script::detail::MeasuredAudio file;
    file.audio.channel.resize(2);
    auto& pass = file.audio.channel[0];
    auto& stop = file.audio.channel[1];
    pass.resize(16384);
    stop.resize(pass.size());
    for (double rate : {48000., 80000., 96000., 160000., 192000.}) {
        file.audio.sampleRate = rate;
        for (double speed : {1.87, 2., 2.125, 2.183, 2.238, 2.25, 2.26, 2.31, 2.38, 4.37, 64.}) {
            const double hz = 20100. / (rate * speed);
            // An unfiltered read would bring the second channel back at 21.2 kHz.
            const double image = (1. - 21200. / rate) / speed;
            for (size_t i = 0; i < pass.size(); ++i) {
                pass[i] = static_cast<float>(std::sin(tau * hz * static_cast<double>(i)));
                stop[i] = static_cast<float>(std::sin(tau * image * static_cast<double>(i)));
            }
            file.prepareSampler();
            double error = 0., folded = 0.;
            for (int n = 0; n < 128; ++n) {
                const double frame = 4096.23 + n * speed;
                const double wanted = std::sin(tau * hz * frame);
                error = std::max(error, std::abs(file.pitched(0, frame, speed) - wanted));
                folded = std::max(folded, std::abs(file.pitched(1, frame, speed)));
            }
            CHECK(error < (rate == 48000. ? .026 : .001));
            CHECK(folded < .00004);
            CHECK(file.pitched(1, 2047., 1.) == static_cast<double>(stop[2047]));
        }
    }
}

TEST(random_access_pitched_reads_are_in_phase_and_reject_foldover_on_either_side_of_each_octave) {
    constexpr double tau = 6.283185307179586;
    script::detail::MeasuredAudio file;
    file.audio.channel.resize(2);
    auto& pass = file.audio.channel[0];
    auto& stop = file.audio.channel[1];
    pass.resize(32769);
    stop.resize(pass.size());
    for (double speed : {0.5,  1., 1.5, 1.95,  2.,  2.375, 2.444, 2.5, 2.50001, 4.,    4.99, 5.001,
                         7.21, 8., 10., 10.01, 16., 20.,   20.01, 32., 40.,     40.01, 64.}) {
        const double frequency = 0.375 / std::max(1., speed);
        for (size_t i = 0; i < pass.size(); ++i) {
            pass[i] = static_cast<float>(std::sin(tau * frequency * static_cast<double>(i)));
            stop[i] = static_cast<float>(std::sin(tau * (0.545 / speed) * static_cast<double>(i)));
        }
        file.prepareSampler();
        double maxError = 0.0, maxFold = 0.0;
        for (int n = 0; n < 320; ++n) {
            const double frame = 4096.31 + n * speed;
            const double expected = std::sin(tau * frequency * frame);
            const double actual = file.pitched(0, frame, speed);
            maxError = std::max(maxError, std::abs(actual - expected));
            CHECK(file.pitched(0, frame, -speed) == actual);
            if (speed >= 1.5) maxFold = std::max(maxFold, std::abs(file.pitched(2, frame, speed)));
        }
        CHECK(maxError < 0.003);
        CHECK(maxFold < 0.00005);
    }
    CHECK(file.pitched(0, 32768., 1.) == static_cast<double>(pass.back()));
    CHECK(file.pitched(0, 53., -1.) == static_cast<double>(pass[53]));
    CHECK(file.pitched(0, -0.25, 1.) == 0.);
    CHECK(file.pitched(0, 32769., 64.) == 0.);
    CHECK(file.pitched(-1, 53., 1.) == 0.);
    CHECK(file.pitched(0, 53., std::numeric_limits<double>::infinity()) == 0.);
    CHECK(file.pitched(0, std::numeric_limits<double>::quiet_NaN(), -1.) == 0.);
    CHECK(file.pitched(0, 53., 1000000.) == file.pitched(0, 53., 64.));
    for (auto& channel : file.audio.channel) channel.assign(1, 1.0f);
    file.prepareSampler();
    CHECK(std::isfinite(file.pitched(7, 0.99, 64.)));
}

TEST(a_sampler_finds_hits_above_a_sustained_note_even_in_opposite_channels) {
    const auto d = compileText(R"(#include <supple/script.h>
struct Attacks : Effect {
    static constexpr Info info = {.name = "Attacks", .id = "com.example.attacks"};
    AudioFile s = audioFile("Sample").forSampler();
    void process(Block& io) {
        io[0][0] = s.onsets();
        io[0][1] = s.onsetFrame(-1);
        io[0][2] = s.nearestOnset(8130);
        io[0][3] = s.nearestOnset(0);
        io[0][4] = s.nearestOnset(48000);
        io[0][5] = s.onsetFrame(s.onsets());
        for (int i = 0; i < 4; ++i) {
            io[0][i + 6] = s.onsetFrame(i);
            io[1][i] = s.onsetStrength(i);
        }
    }
};
)");
    CHECK(d != nullptr);
    if (!d) return;
    dsp::AudioData clicks;
    clicks.sampleRate = 48000;
    clicks.channel.resize(2);
    for (int i = 0; i < 12000; ++i) {
        const double x =
            0.3 * std::sin(6.283185307179586 * 103.0 * i / 48000.0) + (i == 2400   ? .4
                                                                       : i == 8160 ? .08
                                                                                   : 0.);
        clicks.channel[0].push_back(static_cast<float>(x));
        clicks.channel[1].push_back(static_cast<float>(-x));
    }
    const auto path = writeWav("clicks.wav", 1, [](int) { return 0.; });
    CHECK(dsp::saveWavFile(path, clicks));
    Engine engine(d);
    CHECK(engine.activate(48000, 64, 2, 2));
    double left[64]{}, right[64]{};
    double* io[] = {left, right};
    engine.process(io, io, 64);
    CHECK(left[0] == 0. && left[2] == -1.);
    engine.setProperty(0, path, true);
    engine.process(io, io, 64);
    std::filesystem::remove(path);
    CHECK(left[0] == 3. && left[1] == -1.);
    CHECK(left[2] == 2. && left[3] == 0. && left[4] == 2.);
    CHECK(left[5] == -1.);
    CHECK(left[6] == 0. && left[7] == 2400. && left[8] == 8160.);
    CHECK(right[1] > right[2] && right[2] > .4 && right[3] == 0.);
}

TEST(a_file_longer_than_a_script_holds_is_described_by_the_part_that_was_read) {
    using Kind = script::detail::FileModel::Kind;
    // A hundred frames a second keep ten minutes small.
    const auto described = [](Kind kind, int seconds) {
        dsp::AudioData a;
        a.sampleRate = 100.0;
        a.channel.assign(2, std::vector<float>(static_cast<size_t>(seconds) * 100, 0.25f));
        const auto path = writeWav("long.wav", 1, [](int) { return 0.; });
        CHECK(dsp::saveWavFile(path, a));
        std::string error;
        const auto contents = ScriptProcessor::loadFile(
            {.kind = static_cast<uint32_t>(kind), .path = path, .sampleRate = 100.0}, error);
        std::filesystem::remove(path);
        CHECK(contents != nullptr);
        return contents ? ScriptProcessor::describeFile(*contents) : error;
    };
    CHECK(described(Kind::Audio, 600) == "2 ch, 600.00 s");
    CHECK(described(Kind::Audio, 3725) == "2 ch, only the first 600 s of 3725.00 s");
    CHECK(described(Kind::Impulse, 20) == "2 ch, 20.00 s");
    CHECK(described(Kind::Impulse, 31) == "2 ch, only the first 20 s of 31.00 s");
}

TEST(an_octave_up_discards_the_source_at_15_khz_before_it_can_fold_to_18_khz) {
    const auto d = compileText(R"(#include <supple/script.h>
struct Head : Effect {
    static constexpr Info info = {.name = "Head", .id = "com.example.head"};
    AudioFile s = audioFile("Sample").forSampler().help("Head source.");
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            io[0][i] = s.read(0, 256 + 2 * i);
            io[1][i] = s.readPitched(1, 256 + 2 * i, 2.0);
        }
    }
};
)");
    CHECK(d != nullptr);
    if (!d) return;
    const auto path = writeWav("fold.wav", 512, [](int i) {
        return std::sin(6.283185307179586 * (15000.0 / 48000.0) * i);
    });
    Engine engine(d);
    CHECK(engine.activate(48000, 64, 2, 2));
    engine.setProperty(0, path, true);
    double left[64]{}, right[64]{};
    double* io[] = {left, right};
    engine.process(io, io, 64);
    std::filesystem::remove(path);
    CHECK(*std::max_element(left, left + 64) > 0.99);
    for (double x : right) CHECK(std::abs(x) < 0.00005);
}

TEST(an_editor_can_hold_a_sample_through_a_same_size_replacement) {
    const auto d = compileText(R"(#include <supple/script.h>
struct View : Effect {
    static constexpr Info info = {.name = "View", .id = "com.example.view"};
    AudioFile source = audioFile("Source");
    Param mark = continuous("Mark", -1, 1, 0);
    Param change = integer("Change", 0, 100, 0);
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            io[0][i] = source.read(0, 73.0);
            io[1][i] = source.revision() * 0.125;
        }
    }
    void draw(Canvas& g) {}
    void pointer(const Pointer& p) {
        mark.edit(source.sample(0, 73));
        change.edit(source.revision());
    }
};
)");
    if (!d) return;
    const auto a = writeWav("first.wav", 129, [](int n) { return n == 73 ? 0.25 : 0.0; });
    const auto b = writeWav("second.wav", 129, [](int n) { return n == 73 ? -0.25 : 0.0; });
    ScriptCopy view(d->code(), d->params(), 48000);
    auto read = [&](double sample, int change) {
        script::Pointer p;
        view.allowEdits(true);
        CHECK(view.run(view.code().pointer(), &p));
        const auto edits = view.takeEdits();
        CHECK(edits.size() == 2);
        for (const auto& e : edits) {
            const auto& param = d->params().at(e.index);
            const double want = std::string_view(param.name) == "Mark" ? sample : change;
            CHECK_NEAR(toPlain(param, e.host), want, 1e-9);
        }
    };
    read(0, 0);
    {
        Engine engine(d);
        CHECK(engine.activate(48000, 64, 2, 2));
        auto refresh = [&] {
            return view.refreshFiles([&](uint32_t id) {
                CHECK(id == d->properties().at(0).id);
                return engine.fileStatus(0).preview;
            });
        };
        auto heard = [&](double sample, int change) {
            double l = 0, r = 0;
            double* out[] = {&l, &r};
            engine.process<double>(nullptr, out, 1);
            CHECK(l == sample);
            CHECK(r == 0.125 * change);
        };
        CHECK(engine.setProperty(0, a, true));
        CHECK(refresh());
        CHECK(!refresh());
        read(0.25, 1);
        heard(0.25, 1);
        CHECK(engine.setProperty(0, b, true));
        heard(-0.25, 2);
        read(0.25, 1);
        CHECK(refresh());
        read(-0.25, 2);
        CHECK(engine.setProperty(0, "", true));
        CHECK(refresh());
        read(0, 3);
        heard(0, 3);
        CHECK(engine.setProperty(0, a, true));
        CHECK(refresh());
        heard(0.25, 4);
        engine.reset();
        heard(0.25, 1);
        engine.deactivate();
    }
    std::filesystem::remove(a);
    std::filesystem::remove(b);
    read(0.25, 4);  // even the loader and its retired objects are gone
}

TEST(a_files_default_and_a_patchs_file_are_factory_files) {
    const auto d = compileText(R"(#include <supple/script.h>
struct Kit : Instrument {
    static constexpr Info info = {.name = "Kit", .id = "com.example.kit", .voices = 4};
    AudioFile sample = audioFile("Sample").withDefault("factory:pad.flac");
    void factoryPatches(Patches& p) { p.add("Keys").file(sample, "factory:keys.flac"); }
    void startVoice(int v) {}
    void releaseVoice(int v) {}
    void process(Block& io) {}
};
)");
    CHECK(d != nullptr);
    if (!d) return;
    CHECK(std::string(d->properties().at(0).def) == "factory:pad.flac");
    CHECK(d->presets().size() == 1);
    if (d->presets().empty()) return;
    const auto& texts = d->presets()[0].texts;
    CHECK(std::find(texts.begin(), texts.end(),
                    std::pair<uint32_t, std::string>{d->properties().at(0).id,
                                                     "factory:keys.flac"}) != texts.end());
}

TEST(a_convolution_reverb_plays_its_room_the_same_compiled_either_way) {
    const auto jit = compileText(exampleScript("reverb.cpp"));
    using Native = supple::script::native_reverb::Reverb;
    using Code = supple::script::detail::NativeCode<Native>;
    const auto native = makeScriptDefinition(std::make_shared<const Code>([](const Native& m) {
        return script::detail::NamedMembers{
            {&m.predelay, "predelay"}, {&m.tone, "tone"}, {&m.mix, "mix"}, {&m.room, "room"}};
    }));
    CHECK(jit != nullptr && native != nullptr);
    if (!jit || !native) return;
    // A quarter second of fading noise: a small room.
    const std::string room = writeWav("room.wav", 12000, [](int n) {
        const uint32_t h = static_cast<uint32_t>(n) * 2654435761u;
        return ((h >> 8) / 8388608.0 - 1.0) * std::exp(-n / 2500.0);
    });
    auto play = [&](const DefinitionPtr& d, bool withRoom) {
        Engine engine(d);
        engine.activate(48000.0, 64, 2, 2);
        if (withRoom) engine.setProperty(0, room, true);
        setPlain(engine, d->params().at(2).id, 100.0);  // all reverb
        std::vector<double> first = render(engine, 4096);
        // A reset clears the room's tail too, and so does a restart.
        engine.reset();
        CHECK(render(engine, 4096) == first);
        engine.deactivate();
        engine.activate(48000.0, 64, 2, 2);
        CHECK(render(engine, 4096) == first);
        return first;
    };
    const auto a = play(jit, true);
    const auto b = play(native, true);
    const auto dry = play(jit, false);
    std::filesystem::remove(room);
    CHECK(a == b);
    double energy = 0.0;
    for (double x : a) energy += x * x;
    CHECK(energy > 1.0);
    for (double x : dry) CHECK(x == 0.0);  // no room: no reverb
}

// Events at given frames, for one block at a time.
struct BlockEvents {
    const std::vector<std::pair<int, EngineEvent>>* all = nullptr;
    int start = 0, frames = 0;
    size_t k = 0;
    bool next(EngineEvent& e) {
        for (; k < all->size(); ++k) {
            const auto& [frame, event] = (*all)[k];
            if (frame < start || frame >= start + frames) continue;
            e = event;
            e.time = static_cast<uint32_t>(frame - start);
            ++k;
            return true;
        }
        return false;
    }
};

TEST(a_piano_hears_each_pedal_depth_and_key_up_at_its_frame_in_all_three_runtimes) {
    const auto ways = threeWays<script::native_restarts::Pedals>(
        "pedals.h", [](const auto&) { return script::detail::NamedMembers{}; });
    for (const auto& [way, d] : ways) {
        CHECK(d != nullptr);
        if (!d) continue;
        const InterpreterAllocates allowed(way);
        for (int block : {11, 64}) {
            Engine engine(d);
            engine.activate(48000, block, 0, 2);
            std::vector<std::pair<int, EngineEvent>> events;
            const auto key = [&](int time, int16_t pitch, bool on) {
                EngineEvent e;
                e.type = EngineEvent::Type::Note;
                e.note = {on ? NoteEvent::Type::On : NoteEvent::Type::Off, pitch, 0, 0, pitch, 1.0};
                events.emplace_back(time, e);
            };
            const auto pedal = [&](int time, int controller, int value) {
                EngineEvent e;
                e.type = EngineEvent::Type::Midi;
                e.midi = MidiMessage::cc(2, controller, value);
                events.emplace_back(time, e);
            };
            key(2, 62, true);
            pedal(7, 64, 42);
            pedal(13, 66, 127);
            pedal(17, 64, 93);
            key(19, 65, true);
            key(23, 62, false);
            pedal(26, 67, 85);
            pedal(28, 65, 127);  // portamento should not lift any of these pedals
            pedal(36, 66, 90);
            pedal(48, 64, 127);
            std::vector<double> l(64), r(64);
            auto play = [&] {
                for (int start = 0; start < 64; start += block) {
                    const int n = std::min(block, 64 - start);
                    BlockEvents b{&events, start, n};
                    double* out[] = {l.data() + start, r.data() + start};
                    engine.process<double>(nullptr, out, n, b);
                }
            };
            play();
            for (int i = 0; i < 64; ++i) {
                const double sustain = (i >= 48 ? 127 : i >= 17 ? 93 : i >= 7 ? 42 : 0) / 256.;
                CHECK(l[i] == sustain + (i >= 2 && i < 23 ? .5 : 0.));
                CHECK(r[i] == (i >= 13 ? .25 : 0.) + (i >= 26 ? 85. / 512. : 0.));
            }
            events.clear();
            CHECK(
                engine.processor().swap(engine.processor().editorCode(), ParamValues(d->params())));
            for (int i = 0; i < 10; ++i) play();
            // The first key had gone up under sostenuto. The second key
            // was pressed after the edge and must not be caught on reload.
            CHECK(l.back() == 127. / 256.);
            CHECK(r.back() == .25 + 85. / 512.);
            pedal(13, 121, 0);
            play();
            CHECK(l[12] == 127. / 256.);
            CHECK(l[13] == 0.);
            CHECK(r[12] == .25 + 85. / 512.);
            CHECK(r[13] == 0.);
            events.clear();
            pedal(1, 64, 96);
            pedal(3, 67, 91);
            play();
            CHECK(l.back() == 96. / 256.);
            engine.reset();
            events.clear();
            play();
            CHECK(l[0] == 0.);
            CHECK(r[0] == 0.);
        }
    }
}

TEST(note_expressions_and_per_note_modulation_reach_the_voice_they_address) {
    const auto d = compileText(R"(#include <supple/script.h>
struct E : Instrument {
    static constexpr Info info = {.name = "E", .id = "com.example.expressive", .voices = 4};
    Param level = decibels("Level", -24, 0, 0).polyModulated();
    Array<double, 4> phase;
    void startVoice(int v) { phase[v] = 0.0; }
    void releaseVoice(int v) { voiceFinished(v); }
    void process(Block& io) {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            const double gain = 0.1 * dbToGain(level.forVoice(v)) * (1.0 + voiceBrightness(v));
            for (int i = 0; i < io.frames; ++i) {
                const double x = sin(twoPi * phase[v]) * gain;
                phase[v] = fmod(phase[v] + voiceHz(v, i) / sampleRate(), 1.0);
                io[0][i] += x * (1.0 - voicePan(v));
                io[1][i] += x * voicePan(v);
            }
        }
    }
};
)");
    if (!d) return;
    CHECK(d->info().noteExpressions == 0x7F);
    CHECK(d->params().at(0).is(pflag::kPolyMod));
    // Keys 60 and 72 together; then, for 72 alone: full brightness, pan
    // right, and its level modulated down by a quarter of its range (6 dB).
    auto event = [](EngineEvent::Type type) {
        EngineEvent e;
        e.type = type;
        return e;
    };
    std::vector<std::pair<int, EngineEvent>> events;
    for (int key : {60, 72}) {
        EngineEvent on = event(EngineEvent::Type::Note);
        on.note.key = static_cast<int16_t>(key);
        on.note.velocity = 1.0;
        events.push_back({0, on});
    }
    auto expression = [&](int frame, NoteExpression::Type which, double value) {
        EngineEvent x = event(EngineEvent::Type::Expression);
        x.address.key = 72;
        x.expression = which;
        x.value = value;
        events.push_back({frame, x});
    };
    expression(4800, NoteExpression::Type::Brightness, 1.0);
    expression(9600, NoteExpression::Type::Pan, 1.0);
    EngineEvent mod = event(EngineEvent::Type::NoteModulation);
    mod.index = 0;
    mod.address.key = 72;
    mod.value = -0.25;
    events.push_back({14400, mod});

    Engine engine(d);
    engine.activate(48000.0, 64, 0, 2);
    const int frames = 19200;
    std::vector<double> left(frames), right(frames);
    for (int start = 0; start < frames; start += 64) {
        double* out[] = {left.data() + start, right.data() + start};
        BlockEvents block{&events, start, 64};
        engine.process<double>(nullptr, out, 64, block);
    }
    auto rms = [](const std::vector<double>& x, int from) {
        double sum = 0.0;
        for (int i = from; i < from + 2400; ++i)
            sum += x[static_cast<size_t>(i)] * x[static_cast<size_t>(i)];
        return std::sqrt(sum / 2400.0);
    };
    const double sine = 0.1 * 0.5 / std::sqrt(2.0);  // one centred voice, per channel
    // Both centred; then 72 twice as loud; then 72 all right; then 72 at -6 dB.
    auto near = [](double got, double want) { CHECK_NEAR(got, want, 0.02 * want); };
    near(rms(left, 2000), sine * std::sqrt(2.0));
    near(rms(left, 7000), sine * std::sqrt(5.0));
    near(rms(left, 12000), sine);
    near(rms(right, 12000), sine * std::sqrt(17.0));
    const double down = std::pow(10.0, -6.0 / 20.0);
    near(rms(right, 16800), sine * std::sqrt(1.0 + 16.0 * down * down));
}

TEST(midi_poly_pressure_follows_the_key_and_channel_in_an_already_playing_chord) {
    const auto d = compileText(R"(#include <supple/script.h>
struct P : Instrument {
    static constexpr Info info = {.name = "P", .id = "com.example.pressure", .voices = 4};
    Param amount = percent("Amount", 0).polyModulated();
    void startVoice(int v) {}
    void releaseVoice(int v) { voiceFinished(v); }
    void process(Block& io) {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            const double id = voiceKey(v) == 60 ? (voiceChannel(v) == 0 ? .1 : .2) : .4;
            for (int i = 0; i < io.frames; ++i) {
                io[0][i] += id * voicePressure(v);
                io[1][i] += id * amount.forVoice(v);
            }
        }
    }
};
)");
    if (!d) return;
    using Type = EngineEvent::Type;
    std::vector<std::pair<int, EngineEvent>> events;
    auto note = [&](int frame, int16_t key, int16_t channel, int32_t id, bool on = true) {
        EngineEvent e;
        e.type = Type::Note;
        e.note = {on ? NoteEvent::Type::On : NoteEvent::Type::Off, key, channel, 0, id, 1.0};
        events.emplace_back(frame, e);
    };
    auto press = [&](int frame, MidiMessage m) {
        EngineEvent e;
        e.type = Type::Midi;
        e.midi = m;
        events.emplace_back(frame, e);
    };
    note(0, 60, 0, 10);
    note(0, 60, 1, 11);
    note(0, 61, 0, 12);
    press(17, MidiMessage::make(0xA0, 0, 60, 127));
    press(26, MidiMessage::make(0xD0, 0, 99));  // Channel aftertouch leaves this expression alone.
    auto otherPort = MidiMessage::make(0xA0, 0, 61, 127);
    otherPort.port = 1;
    press(31, otherPort);
    press(52, MidiMessage::make(0xA0, 1, 60, 63));
    press(103, MidiMessage::make(0xA0, 0, 60, 0));
    // The same note still responds to a native CLAP expression addressed by ID.
    EngineEvent x;
    x.type = Type::Expression;
    x.address.noteId = 11;
    x.expression = NoteExpression::Type::Pressure;
    x.value = .75;
    events.emplace_back(117, x);
    note(134, 60, 1, 11, false);
    note(135, 60, 1, 13);
    press(148, MidiMessage::make(0xA0, 0, 61, 127));
    for (int block : {23, 64, 192}) {
        Engine engine(d);
        engine.setProperty(0, "pressure>amount 100\n");
        engine.activate(48000, block, 0, 2);
        std::vector<double> left(192), right(192);
        for (int start = 0; start < 192; start += block) {
            double* out[] = {left.data() + start, right.data() + start};
            const int n = std::min(block, 192 - start);
            BlockEvents b{&events, start, n};
            engine.process<double>(nullptr, out, n, b);
        }
        double direct = 0, routed = 0;
        for (size_t i = 0; i < left.size(); ++i) {
            double want = i >= 17 && i < 103 ? .1 : 0;
            if (i >= 52 && i < 117) want += .2 * 63 / 127;
            if (i >= 117 && i < 134) want += .2 * .75;
            if (i >= 148) want += .4;
            direct = std::max(direct, std::abs(left[i] - want));
            routed = std::max(routed, std::abs(right[i] - want));
        }
        CHECK_NEAR(direct, 0.0, 1e-9);
        CHECK_NEAR(routed, 0.0, 1e-9);
    }
}

TEST(routes_move_a_parameter_by_their_sources_values_in_its_unit) {
    // Each voice a constant at Level (dB): what the routes do to the level
    // is what comes out.
    const auto d = compileText(R"(#include <supple/script.h>
struct R : Instrument {
    static constexpr Info info = {.name = "R", .id = "com.example.routes", .voices = 4};
    Param level = decibels("Level", -48, 6, -12).polyModulated();
    Param voices = integer("Voices", 1, 4, 4);
    Source half = voiceSource("Half");
    void update() { setVoiceLimit(voices.index()); }
    void startVoice(int v) { half.set(v, 0.5); }
    void releaseVoice(int v) { voiceFinished(v); }
    void process(Block& io) {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            const double x = dbToGain(level.forVoice(v));
            for (int i = 0; i < io.frames; ++i) io[0][i] += x;
        }
    }
};
)");
    if (!d) return;
    const Meaning& m = d->meaning();
    CHECK(m.routes == 0);
    if (m.routes != 0) return;
    CHECK(d->properties().at(0).isHidden());  // the automatic editor's to leave out
    CHECK(m.sources.front().key == "half");
    CHECK(m.sources[1].key == "velocity");  // an instrument's own, after the script's
    CHECK(m.params[0].routable == Routable::Voice);
    auto play = [&](const char* routes, int notes, int limit = 4) {
        Engine engine(d);
        engine.setProperty(0, routes);
        setPlain(engine, d->params().at(1).id, limit);
        engine.activate(48000.0, 64, 0, 2);
        std::vector<std::pair<int, EngineEvent>> events;
        for (int k = 0; k < notes; ++k) {
            EngineEvent on;
            on.type = EngineEvent::Type::Note;
            on.note.key = static_cast<int16_t>(60 + k);
            on.note.velocity = 0.5;
            events.push_back({0, on});
        }
        std::vector<double> left(256), right(256);
        for (int start = 0; start < 256; start += 64) {
            double* out[] = {left.data() + start, right.data() + start};
            BlockEvents block{&events, start, 64};
            engine.process<double>(nullptr, out, 64, block);
        }
        return 20.0 * std::log10(left[200]);
    };
    CHECK_NEAR(play("", 1), -12.0, 1e-9);
    CHECK_NEAR(play("half>level 12.0\n", 1), -6.0, 1e-9);                      // 12 dB at 0.5
    CHECK_NEAR(play("half>level 12.0\nvelocity>level 2.0\n", 1), -5.0, 1e-9);  // they add
    CHECK_NEAR(play("half>level 12.0 velocity\n", 1), -9.0, 1e-9);             // through a via
    CHECK_NEAR(play("half>level 40.0\n", 1), 6.0, 1e-9);                       // kept in range
    // Four notes on two voices: the limit steals the rest.
    CHECK_NEAR(play("", 4), -12.0 + 20.0 * std::log10(4.0), 1e-9);
    CHECK_NEAR(play("", 4, 2), -12.0 + 20.0 * std::log10(2.0), 1e-9);
}

TEST(an_effect_reads_its_global_routes_at_each_frame) {
    const auto d = compileText(R"(#include <supple/script.h>
struct G : Effect {
    static constexpr Info info = {.name = "G", .id = "com.example.global-routes"};
    Param mix = percent("Mix", 100).modulated();
    Source ramp = source("Ramp").unipolar();
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            ramp.set(i / 63.0);
            for (int c = 0; c < io.channels; ++c) io[c][i] = mix.routed(i);
        }
    }
};
)");
    if (!d) return;
    Engine engine(d);
    engine.setProperty(0, "ramp>mix -50.0\n");
    engine.activate(48000.0, 64, 0, 2);
    std::vector<double> left(64, 0.0), right(64, 0.0);
    double* io[] = {left.data(), right.data()};
    engine.process(io, io, 64);
    CHECK_NEAR(left[0], 1.0, 1e-12);
    CHECK_NEAR(left[63], 0.5, 1e-12);
    CHECK_NEAR(left[21], 1.0 - 0.5 * 21.0 / 63.0, 1e-12);
}

TEST(a_script_reports_the_latency_it_sets_in_prepare) {
    std::ifstream in(std::string(SUPPLE_SCRIPT_EXAMPLES) + "/drive.cpp");
    std::stringstream text;
    text << in.rdbuf();
    const auto d = compileText(text.str());
    if (!d) return;
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    // The oversampler's delay, which Info does not give.
    CHECK(engine.latency() > 0 && engine.latency() < 16);
}

TEST(a_script_reports_the_tail_it_sets_as_it_plays) {
    const auto d = compileText(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.tail", .tail = 100};
    Param seconds = continuous("Seconds", 0, 10, 0);
    void update() { setTail(roundToInt(seconds * sampleRate())); }
    void process(Block& io) {
        if (seconds > 9) setTail(-1);
    }
};
)");
    if (!d) return;
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(engine.tail() == 0);
    const uint32_t id = d->params().at(0).id;
    double left[64]{}, right[64]{};
    double* io[] = {left, right};
    setPlain(engine, id, 2.0);
    engine.process<double>(io, io, 64);
    CHECK(engine.tail() == 96000);
    setPlain(engine, id, 9.5);
    engine.process<double>(io, io, 64);
    CHECK(engine.tail() == UINT32_MAX);  // set in process(): forever
}

TEST(a_prepared_tail_survives_reset_and_replacement) {
    const std::string source = R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.tail", .tail = 100};
    void prepare() { setTail(200); }
    void process(Block& io) { if (io[0][0] > 0) setTail(-1); }
};
)";
    const auto d = compileText(source);
    if (!d) return;
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(engine.tail() == 200);
    double left[64]{1.0}, right[64]{};
    double* io[] = {left, right};
    engine.process<double>(io, io, 64);
    CHECK(engine.tail() == UINT32_MAX);
    engine.reset();
    CHECK(engine.processor().tailSamples() == 200);
    left[0] = 0.0;
    engine.process<double>(io, io, 64);
    CHECK(engine.tail() == 200);

    std::string changed = source;
    changed.replace(changed.find("setTail(200)"), 12, "setTail(300)");
    const auto next = compileText(changed);
    if (!next) return;
    ParamValues values(d->params());
    CHECK(engine.processor().swap(next->code(), values));
    left[0] = 0.0;
    engine.process<double>(io, io, 64);
    CHECK(engine.tail() == 300);
    engine.reset();
    CHECK(engine.tail() == 300);
    engine.processor().collect();
}

TEST(a_script_that_says_nothing_of_its_tail_is_never_cut_or_left_to_rest) {
    const auto script = [](const char* tail) {
        return compileText(std::string(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.tail")") +
                           tail + R"(};
    void process(Block& io) {}
};
)");
    };
    const auto rests = [](Engine& engine, int seconds) {
        std::vector<double> left(48000), right(48000);
        double* io[] = {left.data(), right.data()};
        for (int k = 0; k < seconds; ++k) engine.process(io, io, 48000);
        return engine.mayRest();
    };
    const auto silent = script(""), forever = script(", .tail = -1"), none = script(", .tail = 0");
    if (!silent || !forever || !none) return;
    for (const auto& d : {silent, forever}) {
        Engine engine(d);
        engine.activate(48000.0, 48000, 2, 2);
        CHECK(engine.tail() == UINT32_MAX);
        CHECK(!rests(engine, 100));
    }
    // One that gives a tail and no settling is done some time after it.
    Engine engine(none);
    engine.activate(48000.0, 48000, 2, 2);
    CHECK(engine.tail() == 0);
    CHECK(!rests(engine, 9));
    CHECK(rests(engine, 2));
}

// What its lines still hold would come back with a longer time.
TEST(a_script_that_names_no_settling_rests_once_its_lines_are_empty) {
    const auto rests = [](const char* members, const char* prepare, const char* process) {
        const auto d = compileText(std::string(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.lines", .tail = 4800};
)") + members + R"(
    void prepare() { )" + prepare +
                                   R"( }
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) { )" +
                                   process + R"( }
    }
};
)");
        if (!d) return -1;
        Engine engine(d);
        std::vector<double> left(4800), right(4800);
        double* io[] = {left.data(), right.data()};
        int after = 0;
        for (const int again : {0, 1}) {  // and as long once more after a restart
            engine.activate(48000.0, 4800, 2, 2);
            int n = 0;
            while (!engine.mayRest() && n < 400) {
                engine.process(io, io, 4800);
                ++n;
            }
            CHECK(!again || n == after);
            after = n;
            engine.deactivate();
        }
        return after;  // tenths of a second
    };
    const auto near = [](int tenths, int expected) {
        CHECK_MSG(std::abs(tenths - expected) <= 1, "rests after %d, not %d tenths of a second",
                  tenths, expected);
    };
    near(rests("DelayLine line;", "line.prepare(4800);", "line.push(io[0][i]);"), 100);
    // A line's ring is a power of two, and every sample of it can be read.
    near(rests("DelayLine line;", "line.prepare(1000000);", "line.push(io[0][i]);"), 219);
    near(rests("Buffer<double> ring; int at = 0;", "ring.resize(960000);",
               "ring[at] = io[0][i]; at = at + 1 == ring.size() ? 0 : at + 1;"),
         201);
    // A table is no line, nor is scratch.
    near(rests("Buffer<double> table;",
               "table.resize(960000); for (int k = 0; k < table.size(); ++k) table[k] = 1.0;",
               "io[0][i] *= table[i];"),
         100);
}

TEST(the_echo_example_lets_go_of_what_a_longer_time_would_bring_back) {
    const auto d = compileText(exampleScript("echo.cpp"));
    if (!d) return;
    constexpr int kBlock = 480;
    Engine engine(d);
    const auto value = [&](const char* name, double v) {
        for (size_t i = 0; i < d->params().count(); ++i)
            if (std::string(name) == d->params().at(i).name)
                return setPlain(engine, d->params().at(i).id, v);
        CHECK_MSG(false, "no %s", name);
    };
    value("Time", 150.0);
    engine.activate(48000.0, kBlock, 2, 2);
    std::vector<double> left(kBlock), right(kBlock);
    double* io[] = {left.data(), right.data()};
    const auto run = [&](double x) {
        std::fill(left.begin(), left.end(), x);
        std::fill(right.begin(), right.end(), x);
        engine.process(io, io, kBlock);
        return std::fabs(*std::max_element(left.begin(), left.end(), [](double a, double b) {
            return std::fabs(a) < std::fabs(b);
        }));
    };
    for (int k = 0; k < 100; ++k) run(1.0);
    int n = 0;
    for (; n < 100 * 120 && !engine.mayRest(); ++n) run(0.0);
    CHECK(engine.mayRest());
    value("Time", 2000.0);
    value("Mix", 1.0);
    double loudest = 0.0;
    for (int k = 0; k < 300; ++k) loudest = std::max(loudest, run(0.0));
    CHECK_MSG(loudest < 1.01e-6, "%g of what it heard %d hundredths before", loudest, n);
}

TEST(a_script_says_when_it_has_settled_and_is_told_how_long_it_slept) {
    const auto d = compileText(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.settling", .tail = 0};
    Param kind = choice("Kind", {"Soon", "Never"}, 0);
    void update() { setSettling(kind.index() == 0 ? 640 : -1); }
    void process(Block& io) { io[0][0] = io.slept; }
};
)");
    if (!d) return;
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    std::vector<double> left(64), right(64);
    double* io[] = {left.data(), right.data()};
    int64_t clock = 0;
    const auto block = [&](int64_t gap = 0) {
        std::fill(left.begin(), left.end(), 0.0);
        clock += gap;
        engine.setClock(clock, 64);
        engine.process(io, io, 64);
        clock += 64;
        return left[0];
    };
    for (int k = 0; k < 10; ++k) {
        CHECK(!engine.mayRest());
        CHECK(block() == 0.0);
    }
    CHECK(engine.mayRest());
    CHECK(block(12345) == 12345.0);
    CHECK(block() == 0.0);
    setPlain(engine, d->params().at(0).id, 1.0);
    for (int k = 0; k < 1000; ++k) block();
    CHECK(!engine.mayRest());
}

// What the examples teach: a burst, then silence for as long as they say.
TEST(the_examples_are_silent_after_their_tail_and_sound_the_same_after_a_rest) {
    constexpr int kBlock = 256;
    for (const char* file : {"bell.cpp", "brickwall.cpp", "compressor.cpp", "drive.cpp", "echo.cpp",
                             "gain.cpp", "meter.cpp", "spectral.cpp", "tilt.cpp"}) {
        const auto d = compileText(exampleScript(file));
        if (!d) return;
        const bool restsAtAll = std::string(file) != "spectral.cpp";
        // -1: the defaults; from 2 on, each parameter at one of its ends.
        for (double position : {-1.0, 0.0, 0.3, 0.6, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0}) {
            Engine whole(d), rested(d);
            for (Engine* e : {&whole, &rested}) {
                uint32_t ends = static_cast<uint32_t>(std::max(position, 0.0)) * 2654435769u;
                for (size_t i = 0; position >= 0.0 && i < d->params().count(); ++i)
                    if (const ParamDef& p = d->params().at(i);
                        !p.isOutput() && !p.is(pflag::kBypass)) {
                        ends = ends * 1664525u + 1013904223u;
                        const double at = position < 2.0 ? position : ends >> 31;
                        e->store().set(i, fromNormalized(p, at));
                    }
                e->activate(48000.0, kBlock, 2, 2);
            }
            uint32_t seed = 1;
            int64_t clock = 0, from = 0;
            std::vector<double> a[2], b[2];
            for (auto* x : {&a[0], &a[1], &b[0], &b[1]}) x->resize(kBlock);
            const auto run = [&](Engine& e, std::vector<double>* x) {
                double* io[] = {x[0].data(), x[1].data()};
                e.setClock(clock, kBlock);
                e.process(io, io, kBlock);
            };
            // Both play; the second is left out while it may rest. Returns
            // the loudest of the first, after `from`, and of the difference.
            const auto play = [&](bool noise, bool mayRest) {
                double loudest = 0.0, difference = 0.0;
                for (int i = 0; i < kBlock; ++i)
                    for (int c = 0; c < 2; ++c) {
                        seed = seed * 1664525u + 1013904223u;
                        a[c][i] = b[c][i] = noise ? (seed >> 9) / 8388608.0 - 1.0 : 0.0;
                    }
                run(whole, a);
                if (!mayRest || !rested.mayRest()) run(rested, b);
                for (int i = 0; i < kBlock; ++i)
                    for (int c = 0; c < 2; ++c) {
                        if (clock + i >= from) loudest = std::max(loudest, std::fabs(a[c][i]));
                        difference = std::max(difference, std::fabs(a[c][i] - b[c][i]));
                    }
                clock += kBlock;
                return std::pair{loudest, difference};
            };
            for (int k = 0; k < 100; ++k) play(true, false);
            const int64_t tail = whole.tail();
            from = clock + whole.latency() + tail;
            // The echo at its longest repeats for eleven minutes.
            CHECK_MSG(tail < 48000 * 700, "%s at %g: tail %lld", file, position, (long long)tail);
            double left = 0.0;
            while (clock + kBlock <= from) play(false, true);
            for (int k = 0; k < 20; ++k) left = std::max(left, play(false, true).first);
            CHECK_MSG(left < 1.01e-6, "%s at %g: %g after a tail of %lld", file, position, left,
                      (long long)tail);
            const int most = restsAtAll ? 60 : 1;  // seconds
            for (int k = 0; k < 48000 * most / kBlock && !rested.mayRest(); ++k) play(false, true);
            for (int k = 0; k < 48000 / kBlock; ++k) play(false, true);
            CHECK_MSG(rested.mayRest() == restsAtAll, "%s at %g", file, position);
            double off = 0.0;
            for (int k = 0; k < 50; ++k) off = std::max(off, play(true, false).second);
            CHECK_MSG(off < 1e-6, "%s at %g: %g off after a rest", file, position, off);
        }
    }
}

TEST(a_parameter_that_restarts_sets_the_latency_of_the_next_activation) {
    const auto d = compileText(R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.ahead"};
    Param ahead = choice("Lookahead", {"Off", "On"}, 0).restarts();
    void prepare() { setLatency(ahead.index() * 32); }
    void process(Block& io) {}
};
)");
    if (!d) return;
    const ParamDef& p = d->params().at(0);
    CHECK(p.is(pflag::kRestart));
    CHECK(!p.is(pflag::kAutomatable));
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(engine.latency() == 0);
    setPlain(engine, p.id, 1.0);
    engine.deactivate();
    engine.activate(48000.0, 64, 2, 2);
    CHECK(engine.latency() == 32);
}

TEST(a_prepare_that_sets_no_latency_or_tail_returns_to_infos) {
    const auto d = compileText(R"(#include <supple/script.h>
struct L : Effect {
    static constexpr Info info = {.name = "L", .id = "com.example.ahead", .latency = 3, .tail = 5};
    Param ahead = toggle("Lookahead", true).restarts();
    void prepare() {
        if (ahead.on()) {
            setLatency(64);
            setTail(100);
        }
    }
    void process(Block& io) {}
};
)");
    if (!d) return;
    Engine engine(d);
    engine.activate(48000.0, 64, 2, 2);
    CHECK(engine.latency() == 64);
    CHECK(engine.tail() == 100);
    setPlain(engine, d->params().at(0).id, 0.0);
    engine.deactivate();
    engine.activate(48000.0, 64, 2, 2);
    CHECK(engine.latency() == 3);
    CHECK(engine.tail() == 5);
}

TEST(embedded_payloads_are_bounded_and_validate_the_schema) {
    const auto folder = std::filesystem::temp_directory_path() /
                        ("supple-player-payload-" + std::to_string(processId()));
    std::filesystem::remove_all(folder);
    const auto module = folder / "Reader.clap/Contents/MacOS/Reader";
#if defined(__APPLE__)
    const auto storage =
        module.parent_path().parent_path() / "Resources" / scriptc::kExportResource;
#else
    const auto storage = module;
#endif
    std::filesystem::create_directories(storage.parent_path());
    auto write = [&](const std::string& payload) {
        std::ofstream out(storage, std::ios::binary | std::ios::trunc);
#if defined(__APPLE__)
        out << payload;
#else
        out << "player prefix" << scriptc::exportTrailer(payload);
#endif
    };
    write(R"({"schema":"supple.script-export/1.0","name":"reader","source":"test source"})");
    const auto read = embeddedScript(module);
    CHECK(read.has_value());
    if (read) {
        CHECK(read->name == "reader");
        CHECK(read->source == "test source");
    }
    write(R"({"schema":"wrong","name":"reader","source":"test source"})");
    CHECK(!embeddedScript(module));
#if defined(__APPLE__)
    {
        std::ofstream out(storage, std::ios::binary | std::ios::trunc);
        out.seekp(static_cast<std::streamoff>(scriptc::kMaxExportPayload));
        out.put('x');
    }
    CHECK(!embeddedScript(module));
    std::filesystem::remove(storage);
    std::filesystem::create_directory(storage);
    CHECK(!embeddedScript(module));
#endif
    CHECK(std::filesystem::is_regular_file(ownModule()));
    std::filesystem::remove_all(folder);
}

#ifdef SUPPLE_MARRAM_SCRIPT
TEST(marram_synced_factory_patch_is_identical_across_transport_block_splits) {
    std::ifstream in(SUPPLE_MARRAM_SCRIPT);
    std::stringstream text;
    text << in.rdbuf();
    const auto jit = compileText(text.str());
    using Native = supple::script::native_marram::Marram;
    using Code = supple::script::detail::NativeCode<Native>;
    std::string problems;
    const auto members = [](const Native& m) {
        script::detail::NamedMembers named{{&m.lfo1, "lfo1"},     {&m.lfo2, "lfo2"},
                                           {&m.lfo3, "lfo3"},     {&m.macro1, "macro1"},
                                           {&m.macro2, "macro2"}, {&m.macro3, "macro3"},
                                           {&m.macro4, "macro4"}};
        using Knobs = std::initializer_list<std::pair<const script::Param*, const char*>>;
        const auto group = [&](const std::string& key, Knobs knobs) {
            for (const auto& [knob, name] : knobs)
                named.emplace_back(knob, (key + '.' + name).c_str());
        };
        for (int n = 0; n < 2; ++n) {
            const auto& f = m.filterKnobs[n];
            group("filter" + std::to_string(n + 1), {{&f.type, "type"},
                                                     {&f.cutoff, "cutoff"},
                                                     {&f.resonance, "resonance"},
                                                     {&f.slope, "slope"},
                                                     {&f.mode, "mode"},
                                                     {&f.feedback, "feedback"},
                                                     {&f.damping, "damping"},
                                                     {&f.vowel, "vowel"},
                                                     {&f.shift, "shift"},
                                                     {&f.keytrack, "keytrack"},
                                                     {&f.env, "env"},
                                                     {&f.velocity, "velocity"},
                                                     {&f.drive, "drive"}});
        }
        for (int n = 0; n < 3; ++n) {
            const auto& l = m.lfoKnobs[n];
            group("lfo" + std::to_string(n + 1), {{&l.shape, "shape"},
                                                  {&l.sync, "sync"},
                                                  {&l.rate, "rate"},
                                                  {&l.division, "division"},
                                                  {&l.mode, "mode"},
                                                  {&l.phase, "phase"},
                                                  {&l.delay, "delay"}});
        }
        return named;
    };
    const auto native =
        makeScriptDefinition(std::make_shared<const Code>(members), {}, {}, &problems);
    CHECK_MSG(native != nullptr, "%s", problems.c_str());
    if (!jit || !native) return;
    CHECK(native->params().count() == jit->params().count());
    for (size_t i = 0; i < jit->params().count(); ++i)
        CHECK(native->params().at(i).id == jit->params().at(i).id);
    const auto play = [&](const std::shared_ptr<const ScriptDefinition>& d, int partition,
                          bool changes) {
        Engine engine(d);
        bool found = false;
        for (const auto& patch : d->presets()) {
            if (patch.name != "Wobble Bass") continue;
            found = true;
            for (const auto& [id, value] : patch.values) setPlain(engine, id, value);
            for (const auto& [id, value] : patch.texts)
                engine.setProperty(d->properties().indexOf(id), value);
        }
        CHECK(found);
        engine.activate(48000.0, 512, 0, 2);
        constexpr int segmentFrames = 2048;
        constexpr int segments = 7;
        std::vector<double> left(segmentFrames * segments), right(left.size());
        std::vector<std::pair<int, EngineEvent>> notes;
        for (auto [at, key] : {std::pair{100, 48}, std::pair{900, 55}}) {
            EngineEvent event;
            event.type = EngineEvent::Type::Note;
            event.note.key = static_cast<int16_t>(key);
            event.note.velocity = 0.8;
            notes.emplace_back(at, event);
        }
        if (changes) {
            EngineEvent event;
            event.type = EngineEvent::Type::Value;
            event.index = d->params().indexOf(supple::script::detail::keyId("lfo1.division"));
            event.value = toHost(d->params().at(static_cast<size_t>(event.index)), 6);
            notes.emplace_back(6 * segmentFrames + 333, event);
        }
        double beat = 0.125;
        double bpm = 120.0;
        for (int segment = 0; segment < segments; ++segment) {
            bool playing = true;
            if (changes) {
                if (segment == 1) bpm = 180.0;
                if (segment == 2) beat = 4.2;  // seek
                if (segment == 3) beat = 0.1;  // loop
                if (segment == 4) playing = false;
                if (segment == 5) beat = 0.35;  // restart
            }
            for (int at = 0; at < segmentFrames; at += partition) {
                const int n = std::min(partition, segmentFrames - at);
                const int pos = segment * segmentFrames + at;
                double* out[] = {left.data() + pos, right.data() + pos};
                BlockEvents events{&notes, pos, n};
                supple::Transport transport;
                transport.playing = playing;
                transport.hasTempo = transport.hasBeats = true;
                transport.tempo = bpm;
                transport.beats = beat + (playing ? at * bpm / 60.0 / 48000.0 : 0.0);
                engine.process<double>(nullptr, out, n, events, &transport);
            }
            if (playing) beat += segmentFrames * bpm / 60.0 / 48000.0;
        }
        CHECK(engine.processor().instance().status.outOfRange.load() == 0);
        CHECK(engine.processor().instance().status.budgetExceeded.load() == 0);
        CHECK(std::any_of(left.begin(), left.end(), [](double x) { return std::abs(x) > 0.01; }));
        left.insert(left.end(), right.begin(), right.end());
        CHECK(std::all_of(left.begin(), left.end(), [](double x) { return std::isfinite(x); }));
        return left;
    };
    for (bool changes : {false, true}) {
        const auto a = play(native, 128, changes);
        CHECK(a == play(native, 511, changes));
        const auto b = play(jit, 128, changes);
        CHECK(b == play(jit, 511, changes));
        CHECK(a == b);
    }
}
#endif

SUPPLE_TEST_MAIN

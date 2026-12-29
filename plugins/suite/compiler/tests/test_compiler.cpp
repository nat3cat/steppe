// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The compiler end to end: scripts compile, run and compute what C++ would;
// what the subset refuses is refused with the diagnostic that teaches it.
#include <doctest/doctest.h>
#include <clocale>
#include <cstdlib>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// After windows.h, whose types it uses (tools/ci/windows_includes.py).
#include <psapi.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <latch>
#include <limits>
#include <sstream>
#include <thread>
#include <vector>

#include "../src/builtins.h"
#include "compile_checks.h"
#include "dsp/Math.h"
#include "runner.h"
#include "supple/script_files.h"

using namespace supple;
using scripttest::Audio;
using scripttest::compileOk;
using scripttest::firstError;
using scripttest::JitRunner;
using scripttest::kGain;

namespace {

// Only the generated hook is an audio entry point; compilation and test
// buffers are prepared outside it. The interpreter is a test and diagnostic
// backend, not real-time safe: it allocates on its first call.
void callRealtime(script::detail::Hooks::ProcessHook hook, void* instance, void* self, void* block)
#if defined(__clang__) && __has_cpp_attribute(clang::nonblocking)
    [[clang::nonblocking]]
#endif
{
    hook(instance, self, block);
}

void copyRealtime(const scriptc::Program& program, void* dst, const void* src)
#if defined(__clang__) && __has_cpp_attribute(clang::nonblocking)
    [[clang::nonblocking]]
#endif
{
    program.copy(dst, src);
}
}  // namespace

TEST_CASE("optional MIR listings contain a complete module with binary newlines") {
    const auto compiled = compileOk(kGain, {.listing = true});
    const auto listing = compiled.program->listing();
    CHECK(listing.find("module") != std::string_view::npos);
    CHECK(listing.find("endmod") != std::string_view::npos);
    CHECK(listing.find('\r') == std::string_view::npos);
    CHECK(compileOk(kGain).program->listing().empty());
}

TEST_CASE("audio state cannot escape through a mutable result or a reference to the plugin") {
    auto source = [](const std::string& operation) {
        return R"(#include <supple/script.h>
struct Test : Effect {
    static constexpr Info info = {.name = "Test", .id = "com.example.test"};
    Buffer<double> data;
    void prepare() { data.resize(4); }
    void process(Block& io) {}
    )" + operation +
               "\n};";
    };
    CHECK(firstError(source("double& ref() { return data[0]; } void update() { ref() = 1; }")) ==
          "script.function.result_reference");
    CHECK(firstError(
              source("void poke(Test& p) { p.data[0] = 1; } void update() { poke(*this); }")) ==
          "script.unsupported.pointer");
}

TEST_CASE("script reset copies mutable buffers, including writes through aliases, but not tables") {
    const char* source = R"cpp(#include <supple/script.h>
                               struct Reset : Effect {
                                   static constexpr Info info = {.name = "Reset", .id = "com.example.reset"};
                                   Array<double, 32> scratch;
                                   Buffer<double> table, direct, local, range, argument, bulk;
                                   int steps = 0;
                                   void prepare() {
                                       table.resize(4);
                                       scratch[0] = 1;
                                       table[0] = scratch[0];
                                       direct.resize(4);
                                       local.resize(4);
                                       range.resize(4);
                                       argument.resize(4);
                                       bulk.resize(4);
                                   }
                                   void change(double& x) { x += 8; }
                                   void update() {
                                       double& x = local[0];
                                       x += 2;
                                       for (double& y : range) y += 4;
                                       change(argument[0]);
                                       this->direct[0] += 1;
                                       bulk.fill(16 * ++steps);
                                   }
                                   void process(Block& io) {
                                       io[0][0] = table[0] + direct[0] + local[0] + range[0] + argument[0] + bulk[0];
                                   }
                               };
    )cpp";
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        const auto code = compileOk(source, {.interpret = interpret}).program;
        const std::vector<std::string> expected{"direct",   "local", "range",
                                                "argument", "bulk",  "steps"};
        CHECK(code->audioStateMembers() == expected);
        JitRunner run(code), saved(code);
        run.prepare();
        const auto prepared = script::detail::bufferAllocations();
        code->copyAudioState(saved.self(), run.self());
        CHECK(script::detail::bufferAllocations() == prepared + 5);
        auto play = [&] {
            Audio io(2, 1);
            run.update();
            run.process(io);
            return io.data[0][0];
        };
        CHECK(play() == 32);
        CHECK(play() == 63);
        code->copyAudioState(run.self(), saved.self());
        CHECK(play() == 32);
    }
}

TEST_CASE("a reset leaves a ScratchBuffer as it is, in place, and clears a Buffer") {
    // The prepared image keeps both as their size alone (nothing allocated,
    // nothing scanned for a ScratchBuffer); restoring it clears the Buffer
    // and leaves every ScratchBuffer, in an Array or a nested struct, with
    // what the audio code wrote. A copy from a live instance copies both.
    const char* source = R"cpp(#include <supple/script.h>
                               struct Pool {
                                   Array<ScratchBuffer<double>, 2> slots;
                                   int written = 0;
                               };
                               struct Scratch : Effect {
                                   static constexpr Info info = {.name = "Scratch", .id = "com.example.scratch"};
                                   Buffer<double> plain;
                                   ScratchBuffer<double> kept;
                                   Pool pool;
                                   void prepare() {
                                       plain.resize(70000);
                                       kept.resize(70000);
                                       pool.slots[0].resize(70000);
                                       pool.slots[1].resize(3);
                                   }
                                   void process(Block& io) {
                                       io[0][0] = plain[69999] + kept[69999] +
                                                  pool.slots[0][69999] + pool.slots[1][2] +
                                                  pool.written;
                                       plain[69999] = 1;
                                       kept[69999] = 10;
                                       pool.slots[0][69999] = 100;
                                       pool.slots[1][2] = 1000;
                                       pool.written = 10000;
                                   }
                               };
    )cpp";
    namespace D = script::detail;
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        const auto code = compileOk(source, {.interpret = interpret}).program;
        JitRunner run(code), image(code), copy(code);
        run.prepare();
        const auto prepared = D::bufferAllocations();
        {
            D::PristineCopy kept;
            code->copyAudioState(image.self(), run.self());
        }
        CHECK(D::bufferAllocations() == prepared);
        auto play = [&](JitRunner& r) {
            Audio io(2, 1);
            r.process(io);
            return io.data[0][0];
        };
        CHECK(play(run) == 0);
        CHECK(play(run) == 11111);
        // The reset: the Buffer and the plain int are back to prepare()'s,
        // the ScratchBuffers keep what was written, sizes and storage alike.
        code->copyAudioState(run.self(), image.self());
        CHECK(D::bufferAllocations() == prepared);
        CHECK(play(run) == 1110);
        code->copyAudioState(run.self(), image.self());
        // A copy from a live instance is a copy, contents and all.
        code->copyAudioState(copy.self(), run.self());
        CHECK(D::bufferAllocations() == prepared + 4);
        CHECK(play(copy) == 1110);
    }
}

TEST_CASE("a ScratchBuffer copies as a Buffer except from a prepared image") {
    namespace D = script::detail;
    script::ScratchBuffer<double> live, image, other;
    live.resize(5);
    live[4] = 7;
    {
        D::PristineCopy kept;
        image = live;  // its size alone, though it is not all zero
    }
    CHECK(image.size() == 5);
    CHECK(image.begin() == nullptr);
    live = image;  // a reset: in place, contents kept
    CHECK(live.size() == 5);
    CHECK(live[4] == 7);
    other = live;  // an ordinary copy allocates and copies
    CHECK(other.size() == 5);
    CHECK(other[4] == 7);
    CHECK(other.begin() != live.begin());
    script::ScratchBuffer<double> sized;
    sized = image;  // another size: storage of that size, zeros
    CHECK(sized.size() == 5);
    CHECK(sized.begin() != nullptr);
    CHECK(sized[4] == 0);
}

TEST_CASE("ScratchBuffer holds double") {
    CHECK(firstError(R"cpp(#include <supple/script.h>
                           struct S : Effect {
                               static constexpr Info info = {.name = "S", .id = "com.example.s"};
                               ScratchBuffer<float> b;
                               void process(Block& io) { io[0][0] = 0; }
                           };
          )cpp") == "script.type.buffer");
}

// Saved scripts keep compiling when the runtime gains a type: whatever a
// script declares by a type's name is the script's, in every way it can
// declare one.
TEST_CASE("a script's own name wins over every type of the runtime's") {
    const auto& names = scriptc::Builtins::get().typeNames();
    REQUIRE(names.size() > 50);
    for (const char* name : {"StepClock", "Group", "Array", "Param", "Info", "Theme", "VoiceMode"})
        REQUIRE_MESSAGE(names.count(name) == 1, name);
    struct Kind {
        const char* what;
        bool inside;                // declared in the plugin's struct
        const char *declare, *use;  // with every type's name for each N
        double each;
        bool bases = true;  // what plugins and modules derive from, too
    };
    const Kind kinds[] = {
        {"struct", false, "struct N { double v = 2.0; };\n",
         "N xN; N yN{.v = 1.0}; sum += xN.v + yN.v;\n", 3.0, false},
        {"enum", false, "enum class N { A = 3, B };\n",
         "N xN = N::B; if (xN == N::B) sum += static_cast<int>(N::A);\n", 3.0, false},
        {"function", false, "double N(double x) { return x + 1.0; }\n", "sum += N(1.0);\n", 2.0,
         false},
        {"constant", false, "constexpr double N = 0.5;\n",
         "if (N < 1.0) sum += N;\ndouble xN = 1.0; if (xN > N) sum += (N) + 1.0;\n", 2.0, false},
        {"member", true, "int N = 1;\n", "if (N < 2) sum += (N) + 1;\n", 2.0},
        {"member function", true, "int N() { return 1; }\n", "if (N() < 2) sum += (N()) + 1;\n",
         2.0},
        {"local", true, "",
         "{ int N = 1; for (N = 0; N < 2; ++N) sum += 1; if (N < 3 && N > 1) sum -= (N) - 1; }\n",
         1.0},
        {"parameter", true, "int fN(int N) { return N < 2 ? (N) - 3 : N; }\n", "sum += fN(4);\n",
         4.0},
        {"nested struct", true, "struct N { double v = 2.0; };\nN mN;\n", "sum += mN.v;\n", 2.0},
        {"nested enum", true, "enum class N { A = 3, B };\nN mN = N::A;\n",
         "sum += static_cast<int>(mN);\n", 3.0},
    };
    for (const Kind& kind : kinds) {
        INFO(kind.what);
        std::string declared, used;
        int count = 0;
        for (const std::string& name : names) {
            const bool base = name == "Plugin" || name == "Module";
            CHECK(scriptc::Builtins::get().reserved(name) == base);
            if (base && !kind.bases) continue;
            ++count;
            for (const auto& [from, to] : {std::pair{kind.declare, &declared}, {kind.use, &used}})
                for (const char* c = from; *c; ++c)
                    if (*c == 'N')
                        *to += name;
                    else
                        *to += *c;
        }
        const std::string source =
            "#include <supple/script.h>\n" + (kind.inside ? "" : declared) +
            "struct Mine : supple::script::Effect {\n"
            "static constexpr supple::script::Info info = {.name = \"M\", .id = "
            "\"com.example.m\"};\n" +
            (kind.inside ? declared : "") +
            "void process(supple::script::Block& io) {\ndouble sum = 0.0;\n" + used +
            "io[0][0] = sum;\n}\n};\n";
        const auto compiled = scriptc::compile(source);
        INFO(scriptc::toText(compiled.diagnostics));
        CHECK(compiled.program);
        if (!compiled.program) continue;
        JitRunner run(compiled.program);
        Audio audio(1, 1);
        run.process(audio);
        CHECK(audio.data[0][0] == kind.each * count);
    }
    auto plugin = [](const std::string& top, const std::string& members, const char* audio) {
        return "#include <supple/script.h>\n" + top +
               "struct T : Effect {\nstatic constexpr Info info = {.name = \"T\", .id = "
               "\"com.example.t\"};\n" +
               members + "\nvoid process(Block& io) { " + audio + " }\n};\n";
    };
    // A count may have a type's name, and so may a function younger than it.
    CHECK(firstError(plugin("", "static constexpr int Group = 3;\nArray<double, Group> a;", "")) ==
          "");
    CHECK(firstError(plugin("constexpr int StepClock = 3;\n", "Array<double, StepClock> a;", "")) ==
          "");
    CHECK(firstError(plugin("double restoreShared(double x) { return x; }\n", "",
                            "io[0][0] = restoreShared(0.5);")) == "");
    CHECK(firstError(plugin("", "void restoreShared() {}\nvoid prepare() { restoreShared(); }",
                            "restoreShared();")) == "");
    CHECK(firstError(plugin("", "", "restoreShared();")) == "script.rt.allocation");
    // What could play here and not be exported: in C++ a plugin's bases come
    // first, and a function or constant is no type.
    for (const char* own : {"struct Plugin { int x = 0; };\n", "enum class Plugin { A };\n",
                            "double Plugin(double x) { return x; }\n",
                            "constexpr int Plugin = 1;\n", "struct Module { int x = 0; };\n"})
        CHECK_MESSAGE(firstError(plugin(own, "", "")) == "script.name.builtin", own);
    for (const char* own : {"double Block(double x) { return x; }\n", "constexpr int Block = 1;\n",
                            "double Info(double x) { return x; }\n", "constexpr int Info = 1;\n"})
        CHECK_MESSAGE(firstError(plugin(own, "", "")) == "script.name.hidden", own);
    // What the runtime's name means is then out of reach without a prefix.
    CHECK(firstError(R"cpp(#include <supple/script.h>
                           struct Array {
                               double x = 0;
                           };
                           struct S : Effect {
                               static constexpr Info info = {.name = "S", .id = "com.example.s"};
                               Array<double, 4> b;
                               void process(Block& io) { io[0][0] = 0; }
                           };
          )cpp") == "script.unsupported.template");
}

TEST_CASE("compiled buffers release their allocations and copies own independent storage") {
    namespace D = script::detail;
    // Three direct buffers plus 3 x 3 Cells (the nested arrays' spares too),
    // each with three buffer types: 30 backing allocations per prepared instance.
    const std::string members = R"cpp(
        struct Cell {
            double before = 13.0;
            Buffer<double> d;
            Buffer<float> f;
            Buffer<int> n;
            double after = 17.0;
            void prepare(int size) {
                d.resize(size);
                f.resize(size);
                n.resize(size);
            }
            void advance() {
                d[0] += 4.0;
                f[0] += 4.0f;
                n[0] += 4;
            }
            double read() const { return before + d[0] + f[0] + n[0] + after; }
        };
        Buffer<double> d;
        Buffer<float> f;
        Buffer<int> n;
        Array<Array<Cell, 2>, 2> cells;
        Shared<double> reading;
        int size = 2;
        void prepare() {
            d.resize(size);
            f.resize(size);
            n.resize(size);
            for (int i = 0; i <= 2; ++i)
                for (int j = 0; j <= 2; ++j) cells[i][j].prepare(size);
            size += 1;
        }
        void update() {
            double sum = d[0] + f[0] + n[0];
            d[0] += 1.0;
            f[0] += 2.0f;
            n[0] += 3;
            for (int i = 0; i <= 2; ++i) {
                for (int j = 0; j <= 2; ++j) {
                    sum += cells[i][j].read();
                    cells[i][j].advance();
                }
            }
            reading.set(sum);
        }
    )cpp";
    for (bool module : {false, true}) {
        for (bool interpret : {false, true}) {
            CAPTURE(module);
            CAPTURE(interpret);
            const std::string source =
                "#include <supple/script.h>\nstruct Lifetime : " +
                std::string(module ? "Module" : "Effect") + " { static constexpr " +
                (module ? "ModuleInfo" : "Info") +
                " info = {.name = \"Lifetime\", .id = \"com.example.lifetime\"};" + members +
                (module ? "void process(int frames) {}" : "void process(Block& io) {}") + "};";
            const auto compiled = compileOk(source, {.interpret = interpret});
            const auto& program = *compiled.program;
            const auto baseline = D::bufferAllocations();
            constexpr std::size_t count = 30;
            {
                JitRunner original(compiled.program), copy(compiled.program);
                CHECK(D::bufferAllocations() == baseline);
                original.prepare();
                CHECK(D::bufferAllocations() == baseline + count);
                // Resize existing buffers, including the persistent array spares.
                original.prepare();
                CHECK(D::bufferAllocations() == baseline + count);
                original.update();
                // Copy into an empty instance, then one whose capacities differ.
                program.copy(copy.self(), original.self());
                CHECK(D::bufferAllocations() == baseline + count * 2);
                original.prepare();
                program.copy(copy.self(), original.self());
                CHECK(D::bufferAllocations() == baseline + count * 2);
                // Equal-capacity copies (the audio-thread reset path) stay in place.
                copyRealtime(program, copy.self(), original.self());
                copyRealtime(program, original.self(), copy.self());
                CHECK(D::bufferAllocations() == baseline + count * 2);
                const auto read = [&](JitRunner& runner) {
                    runner.update();
                    return reinterpret_cast<script::Shared<double>*>(
                               static_cast<unsigned char*>(runner.self()) +
                               program.shared().at(0).offset)
                        ->get();
                };
                CHECK(read(original) == 384.0);
                CHECK(read(copy) == 384.0);
                // Assigning an empty instance releases an existing copy's storage.
                JitRunner empty(compiled.program);
                program.copy(copy.self(), empty.self());
                CHECK(D::bufferAllocations() == baseline + count);
            }
            CHECK(D::bufferAllocations() == baseline);
        }
    }
}

namespace {
// How many of the pages under [data, data + bytes) are in memory: pages
// nothing has touched yet are not, and the first touch faults.
std::size_t residentPages(const void* data, std::size_t bytes, std::size_t& pages) {
#if defined(_WIN32)
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const std::size_t page = info.dwPageSize;
#else
    const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
#endif
    const auto first = reinterpret_cast<std::uintptr_t>(data) / page * page;
    const auto last = (reinterpret_cast<std::uintptr_t>(data) + bytes + page - 1) / page * page;
    pages = (last - first) / page;
    std::size_t resident = 0;
#if defined(_WIN32)
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION> query(pages);
    for (std::size_t i = 0; i < pages; ++i)
        query[i].VirtualAddress = reinterpret_cast<void*>(first + i * page);
    REQUIRE(QueryWorkingSetEx(GetCurrentProcess(), query.data(),
                              static_cast<DWORD>(query.size() * sizeof(query[0]))));
    for (const auto& q : query) resident += q.VirtualAttributes.Valid ? 1 : 0;
#else
#if defined(__APPLE__)
    std::vector<char> in(pages);
#else
    std::vector<unsigned char> in(pages);
#endif
    REQUIRE(mincore(reinterpret_cast<void*>(first), last - first, in.data()) == 0);
    for (auto v : in) resident += (v & 1) ? 1 : 0;
#endif
    return resident;
}
}  // namespace

TEST_CASE(
    "a buffer's storage is in memory when prepare() returns, so the audio thread never "
    "touches a page first") {
    // Large enough that the allocator maps fresh pages for it, which a zeroing
    // allocation would leave untouched.
    constexpr int kSize = 4 << 20;
    script::Buffer<float> grown;
    grown.resize(kSize);
    REQUIRE(grown.size() == kSize);
    std::size_t pages = 0;
    CHECK(residentPages(grown.begin(), kSize * sizeof(float), pages) == pages);
    // A copy into a buffer of another size allocates too.
    script::Buffer<float> copy;
    copy = grown;
    REQUIRE(copy.size() == kSize);
    CHECK(residentPages(copy.begin(), kSize * sizeof(float), pages) == pages);
    for (float x : copy) REQUIRE(x == 0.0f);
}

TEST_CASE("retired parameter keys must be distinct, unused snake case names") {
    for (const char* keys : {R"("old")", "{1}", R"({""})", R"({"oldGain"})", R"({"a.b"})",
                             R"({"old", "old"})", R"({"gain"})"}) {
        CAPTURE(keys);
        std::string s = kGain;
        s.insert(s.find("};"), std::string(", .retiredKeys = ") + keys);
        CHECK(firstError(s) == "script.plugin.info");
    }
}

TEST_CASE("factory patches are constant checked declarations with physical values") {
    const auto source = [](const std::string& declarations, const std::string& extra = "") {
        std::string s = kGain;
        s.insert(s.find("    void update()"),
                 extra + "    void factoryPatches(Patches& p) { " + declarations + " }\n");
        return s;
    };
    CHECK(firstError(source("p.add(\"A\"); p.add(\"A\");")) == "script.patch.name");
    CHECK(firstError(source("p.add(\"A\").set(gain, 25);")) == "script.patch.range");
    CHECK(firstError(source("p.add(\"A\").set(gain, 1).set(gain, 2);")) ==
          "script.patch.duplicate");
    CHECK(firstError(source("p.add(\"A\").set(unknown, 0);")) == "script.patch.param");
    CHECK(firstError(source("p.add(\"A\").set(p, 30);", "    Param p = percent(\"P\", 100);\n")) ==
          "script.patch.param");
    CHECK(firstError(source("p.add(\"A\").set(peak, 0);",
                            "    Param peak = decibels(\"Peak\", -60, 6, -60).meter();\n")) ==
          "script.patch.param");
    CHECK(firstError(
              source("p.add(\"A\").set(mode, \"wrong\");",
                     "    Param mode = choice(\"Mode\", {\"Low Pass\", \"HighPass\"}, 0);\n")) ==
          "script.patch.choice");
    CHECK(firstError(source("p.add(\"A\").set(gain, gain.value());")) ==
          "script.constant.required");
    CHECK(firstError(source("for (int i = 0; i < 2; ++i) p.add(\"A\");")) ==
          "script.patch.declaration");
    CHECK(firstError(source("p.add(\"A\").set(gain, 1e308 * 1e308);")) == "script.patch.range");
    CHECK(firstError(source("p.set(gain, 1);")) == "script.patch.declaration");
    CHECK(firstError(source(R"(p.add("A").set(gain, 1); p.set(gain, 2);)")) ==
          "script.patch.duplicate");
    const auto split = compileOk(source(R"(p.add("A"); p.set(gain, 1);
                                             p.add("B"); p.set(gain, 2);)"));
    const auto combined = compileOk(source(R"(p.add("A").set(gain, 1);
                                                p.add("B").set(gain, 2);)"));
    REQUIRE(split.program->factoryPatches().size() == 2);
    CHECK(split.program->factoryPatches() == combined.program->factoryPatches());
    auto good = source("p.add(\"Useful\").set(gain, -3).set(mix, 30).set(mode, \"highpass\");",
                       "    Param mix = percent(\"Mix\", 100);\n    Param mode = choice(\"Mode\", "
                       "{\"Low Pass\", \"HighPass\"}, 0);\n");
    good.replace(good.find("decibels(\"Gain\", -24, 24, 0)"),
                 std::string("decibels(\"Gain\", -24, 24, 0)").size(),
                 "decibels(\"Gain\", -24, 24, 0).withKey(\"level\")");
    auto compiled = compileOk(good);
    const auto& patch = compiled.program->factoryPatches().at(0);
    CHECK(patch.name == "Useful");
    REQUIRE(patch.values.size() == 3);
    CHECK(patch.values[0].first == script::detail::keyId("level"));
    CHECK(patch.values[1].second == 30.0);
    CHECK(patch.values[2].second == 1.0);
}

TEST_CASE("a file's default and a factory patch's file are the plugin's factory files") {
    const auto source = [](const std::string& spec, const std::string& declarations) {
        std::string s = kGain;
        s.insert(s.find("    void update()"),
                 "    AudioFile sample = audioFile(\"Sample\")" + spec +
                     ";\n    void factoryPatches(Patches& p) { " + declarations + " }\n");
        return s;
    };
    CHECK(firstError(source(".withDefault(\"/home/me/pad.flac\")", "")) == "script.file.default");
    CHECK(firstError(source(".withDefault(\"factory:\")", "")) == "script.file.default");
    CHECK(firstError(source(".withDefault(\"factory:a/pad.flac\")", "")) == "script.file.default");
    CHECK(firstError(source("", "p.add(\"A\").file(sample, \"/pad.flac\");")) ==
          "script.patch.file");
    CHECK(firstError(source("", "p.add(\"A\").file(gain, \"factory:pad.flac\");")) ==
          "script.patch.file");
    CHECK(firstError(source("",
                            "p.add(\"A\").file(sample, \"factory:a.flac\")"
                            ".file(sample, \"factory:b.flac\");")) == "script.patch.duplicate");
    auto compiled = compileOk(source(".withDefault(\"factory:pad.flac\")",
                                     "p.add(\"Keys\").file(sample, \"factory:keys.flac\");"));
    CHECK(compiled.program->files().at(0).def == "factory:pad.flac");
    const auto& patch = compiled.program->factoryPatches().at(0);
    REQUIRE(patch.files.size() == 1);
    CHECK(patch.files[0].first == script::detail::keyId("sample"));
    CHECK(patch.files[0].second == "factory:keys.flac");
}

TEST_CASE("a choice's options may have keys of their own") {
    const auto source = [](const std::string& slope, const std::string& patch = "") {
        std::string s = kGain;
        s.insert(s.find("    void update()"), "    Param slope = " + slope +
                                                  ";\n    void factoryPatches(Patches& p) { " +
                                                  patch + " }\n");
        return s;
    };
    const std::string slope = "choice(\"Slope\", {\"12 dB/oct\", \"24 dB/oct\"}, 0)";
    auto compiled = compileOk(
        source(slope + ".keys({\"db12\", \"db24\"})", "p.add(\"Steep\").set(slope, \"db24\");"));
    const auto& model = compiled.program->params().back();
    CHECK(model.choiceKeys == std::vector<std::string>{"db12", "db24"});
    CHECK(script::detail::choiceKey(model, 1) == "db24");
    CHECK(script::detail::findChoice(model, "12 dB/oct") == 0u);
    CHECK(script::detail::findChoice(model, "db24") == 1u);
    CHECK_FALSE(script::detail::findChoice(model, "unknown"));
    CHECK(compiled.program->factoryPatches().at(0).values.at(0).second == 1.0);
    // Without .keys(), a key is its label in snake_case.
    CHECK(firstError(source(slope, "p.add(\"Steep\").set(slope, \"p24_db_oct\");")) == "");
    CHECK(firstError(source(slope + ".keys({\"db12\", \"db24\"})",
                            "p.add(\"Steep\").set(slope, \"p24_db_oct\");")) ==
          "script.patch.choice");
    CHECK(firstError(source(slope + ".keys({\"db12\"})")) == "script.param.range");
    CHECK(firstError(source(slope + ".keys({\"db12\", \"db12\"})")) == "script.param.range");
    CHECK(firstError(source(slope + ".keys({\"12db\", \"db24\"})")) == "script.param.range");
    CHECK(firstError(source("decibels(\"Slope\", 0, 1, 0).keys({\"a\"})")) == "script.param.range");
    CHECK(firstError(source(slope + ".keys(\"db12\")")) == "script.param.modifier");
}

TEST_CASE("a parameter applies on conditions that name a toggle or a choice above it") {
    const auto source = [](const std::string& declarations) {
        std::string s = kGain;
        s.insert(s.find("    double g = 1.0;"),
                 "    Param on = toggle(\"On\", true);\n"
                 "    Param shape = choice(\"Shape\", {\"Bell\", \"Low Cut\"}, 0);\n"
                 "    Param peak = decibels(\"Peak\", -60, 0, -60).meter();\n"
                 "    Param level = decibels(\"Level\", -60, 0, -12);\n" +
                     declarations + "\n");
        return s;
    };
    auto good = compileOk(
        source("    Param q = continuous(\"Q\", 0.1, 10, 1).activeWhen(on).activeUnless(shape, "
               "{\"low_cut\"});"));
    const auto& conditions = good.program->params().back().activeWhen;
    REQUIRE(conditions.size() == 2);
    CHECK((conditions[0].param == 1 && conditions[0].values == std::vector<int>{1}));
    CHECK((conditions[1].param == 2 && conditions[1].values == std::vector<int>{0}));
    auto refused = [&](const std::string& modifiers) {
        return firstError(source("    Param q = continuous(\"Q\", 0.1, 10, 1)" + modifiers + ";"));
    };
    CHECK(firstError(
              source(R"(Param x = y.repeat("X", "x", "Side"); Param y = toggle("Y", false);)")) ==
          "script.param.repeat");
    CHECK(firstError(source(R"(Param x = level.repeat("X", "x", "Side", 4);)")) ==
          "script.param.range");
    CHECK(firstError(source(R"(Param x = level.repeat("X", "x", "Side").meter();)")) ==
          "script.param.repeat");
    CHECK(refused(".activeWhen(nothing)") == "script.param.active");
    CHECK(refused(".activeWhen(g)") == "script.param.active");
    CHECK(refused(".activeWhen(gain)") == "script.param.active");  // neither kind
    CHECK(refused(".activeWhen(peak)") == "script.param.active");  // a meter
    CHECK(refused(".activeWhen(q)") == "script.param.active");     // itself
    CHECK(refused(".activeWhen(on, {\"On\"})") == "script.param.active");
    CHECK(refused(".activeWhen(shape)") == "script.param.active");
    CHECK(refused(".activeWhen(shape, {\"Notch\"})") == "script.param.active");
    CHECK(refused(".activeUnless(shape, {\"Bell\", \"Low Cut\"})") == "script.param.active");
    CHECK(refused(".activeWhen(shape, {1})") == "script.param.active");
    CHECK(refused(".activeWhen(on).activeWhen(on).activeWhen(on).activeWhen(on).activeWhen(on)") ==
          "script.param.active");
    // A number's: above or below a value inside its range.
    CHECK(refused(".activeAbove(on, 0)") == "script.param.active");     // not a number
    CHECK(refused(".activeWhen(level)") == "script.param.active");      // not a toggle
    CHECK(refused(".activeAbove(level, 0)") == "script.param.active");  // never above 0
    CHECK(refused(".activeBelow(level, -60)") == "script.param.active");
    CHECK(refused(".activeAbove(level, \"x\")") == "script.param.active");
    CHECK(refused(".activeAbove(level)") == "script.param.active");
    auto ranged =
        compileOk(source("    Param q = continuous(\"Q\", 0.1, 10, 1).activeAbove(level, -30);"));
    CHECK(ranged.program->params().back().activeWhen.at(0).above == -30.0);
    // A condition names a parameter declared above.
    CHECK(firstError(source("    Param q = continuous(\"Q\", 0.1, 10, 1).activeWhen(later);\n"
                            "    Param later = toggle(\"Later\", true);")) ==
          "script.param.active");
}

TEST_CASE("the bundled sampler compiles in either engine without opening user files") {
    const std::string api = "#include <supple/script.h>\n";
    const std::string sampler = "#include <supple/sampler.h>\n";
    const std::string script = R"cpp(
        struct Test : Effect {
            static constexpr Info info = {.name = "Sample", .id = "com.example.sample"};
            Env envelope;
            void process(Block& io) { io[0][0] = wrap01(-0.25); }
        };
    )cpp";
    for (bool interpret : {false, true}) {
        auto compiled = compileOk(api + sampler + script, {.interpret = interpret});
        JitRunner run(compiled.program);
        run.prepare();
        Audio audio(2, 16);
        run.process(audio, 16);
        CHECK(audio.data[0][0] == 0.75);
    }
    CHECK(firstError(api + sampler + sampler + script) == "script.include.duplicate");
    CHECK(firstError(api + "#include <../supple/sampler.h>\n" + script) ==
          "script.unsupported.include");
}

TEST_CASE("concurrent instrument checks build independent working programs") {
    // A cancelled instrument check can still be compiling when the next
    // check starts. Under TSan, exercise initialization against both itself
    // and the machine-code generation that reads MIR's instruction tables.
    std::array<std::shared_ptr<const scriptc::Program>, 3> programs;
    std::array<std::thread, 3> workers;
    std::latch ready{3};
    for (std::size_t i = 0; i < workers.size(); ++i)
        workers[i] = std::thread([&, i] {
            ready.arrive_and_wait();
            programs[i] = scriptc::compile(kGain).program;
        });
    for (auto& worker : workers) worker.join();
    for (std::size_t i = 0; i < programs.size(); ++i) {
        REQUIRE(programs[i]);
        JitRunner run(programs[i]);
        run.prepare();
        const double gain = -3.0 * static_cast<double>(i);
        run.set(0, gain);
        run.update();
        Audio audio(2, 24);
        audio.data[0][3] = .5;
        run.process(audio, 24);
        CHECK(audio.data[0][3] == doctest::Approx(.5 * std::pow(10., gain * .05)));
    }
}

TEST_CASE("a gain script compiles and applies its gain") {
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        scriptc::Options options;
        options.interpret = interpret;
        auto result = compileOk(kGain, options);
        const auto& program = *result.program;
        CHECK(program.info().name == "Gain");
        CHECK(program.info().id == "com.example.gain");
        CHECK(program.kind() == scriptc::PluginKind::Effect);
        REQUIRE(program.params().size() == 1);
        const auto& p = program.params()[0];
        CHECK(p.key == "gain");
        CHECK(p.name == "Gain");
        CHECK(p.unit == scriptc::ParamModel::Unit::Decibels);
        CHECK(p.unitName() == "dB");
        CHECK(p.min == -24.0);
        CHECK(p.max == 24.0);

        JitRunner run(result.program);
        run.prepare();
        run.set(0, -6.0);
        run.update();
        Audio audio(2, 100);
        for (int i = 0; i < 100; ++i)
            audio.data[0][static_cast<size_t>(i)] = audio.data[1][static_cast<size_t>(i)] = 0.5;
        run.process(audio, 32);
        const double expected = 0.5 * std::pow(10.0, -6.0 * 0.05);
        CHECK(audio.data[0][0] == expected);
        CHECK(audio.data[1][99] == expected);
    }
}

TEST_CASE("a file selector follows the binding on this instance") {
    auto source = [](const std::string& selector) {
        return R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    AudioFile a = audioFile("A");
    AudioFile b = audioFile("B").forSampler();
    )" + selector +
               R"(
    void editor(Editor& e) { e.file(pick(1), 0, 0, 100, 40); }
    void draw(Canvas& g) { g.fillRect(0, 0, pick(0).frames(), 2); }
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            const auto& sound = pick(i);
            io[0][i] = sound.sample(0, 0);
            io[1][i] = pick(i).frames();
        }
    }
};
)";
    };
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        const auto code = compileOk(
            source("const AudioFile& pick(int i) const { if (i == 0) return a; return b; }"),
            {.interpret = interpret});
        script::detail::MeasuredAudio x, y;
        x.audio.channel = {{.25f, .75f}};
        y.audio.channel = {{-.5f}};
        JitRunner run(code.program);
        auto member = [&](size_t i) {
            return static_cast<unsigned char*>(run.self()) + code.program->files()[i].offset;
        };
        script::detail::FileBinding::bindAudio(member(0), &x);
        script::detail::FileBinding::bindAudio(member(1), &y);
        run.prepare();
        Audio audio(2, 2);
        run.process(audio);
        CHECK(audio.data[0][0] == .25);
        CHECK(audio.data[1][0] == 2.);
        CHECK(audio.data[0][1] == -.5);
        CHECK(audio.data[1][1] == 1.);
        script::detail::FileBinding::bindAudio(member(1), &x);
        run.process(audio);
        CHECK(audio.data[0][1] == .25);
        CHECK(audio.data[1][1] == 2.);
    }
    for (const char* invalid : {"AudioFile& pick(int i) { return a; }",
                                "const AudioFile& pick(int i) { const auto& x = a; return x; }",
                                "const AudioFile& pick(int i) { return i; }",
                                "const AudioFile& pick(const AudioFile& f) { return f; }"})
        CHECK(firstError(source(invalid)) == "script.function.result_reference");
}

TEST_CASE("a read-only selector returns a parameter belonging to this instance") {
    auto source = [](const std::string& selector) {
        return R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    Param a = decibels("A", -24, 24, 0);
    Param b = a.repeat("B", "b", "Outputs", 4);
    double read(const Param& p) const { return p.value(); }
    )" + selector +
               R"(
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            const auto& selected = pick(i);
            io[0][i] = read(selected) + pick(i).value();
        }
    }
};
)";
    };
    for (const char* selector :
         {"const Param& pick(int i) const { if (i == 0) return a; return b; }",
          R"(const Param& field(int i, const Param& left, const Param& right) const {
                    if (i == 0) return left;
                    return right;
                }
                const Param& pick(int i) const { return field(i, a, b); })"})
        for (bool interpret : {false, true}) {
            CAPTURE(selector);
            CAPTURE(interpret);
            auto code = compileOk(source(selector), {.interpret = interpret});
            JitRunner run(code.program);
            run.prepare();
            run.set(0, -3);
            run.update();
            Audio audio(2, 4);
            run.process(audio, 4);
            CHECK(audio.data[0][0] == -6);
            CHECK(audio.data[0][1] == 8);
        }
    for (const char* invalid :
         {"Param& pick(int i) { return a; }", "const Param& pick(int i) const { return i; }",
          "const Param& pick(int i) const { const auto& p = a; return p; }",
          "const Param& pick(Param& p) const { return p; }",
          "const Param& pick(int i) const { return read(a); }"})
        CHECK(firstError(source(invalid)) == "script.function.result_reference");
    CHECK(firstError(source(R"(
        const Param& field(const Param& p) const { return p; }
        const Param& pick(int i) const { return field({}); })")) == "script.type.reference");
    CHECK(firstError(source(R"(
        const Param& field(const Param& p) const { return p; }
        const Param& pick(int i) const { const T& t = {}; return field(t.a); })")) ==
          "script.type.reference");
    CHECK(firstError(source("const Param& pick(int i) const { if (i == 0) return a; }")) ==
          "script.return.missing_path");
}

TEST_CASE("a local or a result may start from braces") {
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        scriptc::Options options;
        options.interpret = interpret;
        auto result = compileOk(R"(#include <supple/script.h>
struct Pair {
    double a = 0.0, b = 0.0;
};
double zero() { return {}; }
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    void process(Block& io) {
        Array<double, 3> marks = {-1, 0.5, 3};
        const Pair p = {4, -2};
        for (int i = 0; i < io.frames; ++i)
            io[0][i] = marks[0] + marks[1] + marks[2] + p.a + p.b + zero();
    }
};
)",
                                options);
        JitRunner run(result.program);
        run.prepare();
        run.update();
        Audio audio(2, 4);
        run.process(audio, 4);
        CHECK(audio.data[0][3] == 4.5);
    }
}

TEST_CASE("deep nesting is refused before the compiler's walks could exhaust its stack") {
    auto nested = [](const std::string& open, const std::string& middle, const std::string& close,
                     int levels) {
        std::string text;
        for (int i = 0; i < levels; ++i) text += open;
        text += middle;
        for (int i = 0; i < levels; ++i) text += close;
        return text;
    };
    auto plugin = [](const std::string& body) {
        return "#include <supple/script.h>\nstruct T : Effect {\n"
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               body + "\n};\n";
    };
    auto chain = [](const std::string& link, int links) {
        std::string text = "1";
        for (int i = 0; i < links; ++i) text += link;
        return text;
    };
    const std::string process = " void process(Block& io) {}";
    CHECK(firstError(plugin("double x = " + nested("(", "1", ")", 100) + ";" + process)) == "");
    CHECK(firstError(plugin("double x = " + nested("(", "1", ")", 30000) + ";" + process)) ==
          "script.nesting");
    CHECK(firstError(plugin("double x = " + chain(" + 1", 30000) + ";" + process)) ==
          "script.nesting");
    CHECK(firstError(plugin("void process(Block& io) " + nested("{", "", "}", 30000))) ==
          "script.nesting");
    CHECK(firstError(plugin(nested("struct S { ", "int x = 0;", " };", 100) + process)) == "");
    CHECK(firstError(plugin(nested("struct S { ", "int x = 0;", " };", 30000) + process)) ==
          "script.nesting");
}

// Scripts compile in the host's process, so what the comma cannot be is
// refused before code generation meets it.
TEST_CASE("the comma operator gives its right operand's value, never its variable") {
    auto plugin = [](const std::string& body) {
        return "#include <supple/script.h>\nstruct Two { double l = 1, r = 2; };\n"
               "struct T : Effect {\n"
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
               "Param gain = percent(\"Gain\", 50);\n"
               "int calls = 0;\n"
               "void call() { ++calls; }\n"
               "double half(const double& x) { return x * 0.5; }\n"
               "void process(Block& io) { double a = 1, b = 2; " +
               body + " io[0][0] = a + 10 * b + 100 * calls; }\n};\n";
    };
    struct Case {
        const char* body;
        double result;
    };
    for (const Case& c :
         std::initializer_list<Case>{{"for (int i = 0; i < 2; ++i, a += b, b = i) {}", 24},
                                     {"a = 3, b = 4;", 43},
                                     {"a = 5, b = (a, a + 1);", 65},
                                     {"a = (b = 7, b);", 77},
                                     {"b = (a += 1, a, b);", 22},
                                     {"for (a = 0, b = 1; a < 3; ++a) {}", 13},
                                     {"while (++a, a < 3) {}", 23},
                                     {"a = (b, gain);", 20.5},
                                     {"a = half((b, 3.0));", 21.5},
                                     {"a = 4, call();", 124},
                                     {"call(), a = 4;", 124},
                                     {"a = (a > 0 ? (b = 1, 8.0) : 9.0);", 18},
                                     {"b, a;", 21}}) {
        INFO(c.body);
        for (bool interpret : {false, true}) {
            const auto r = compileOk(plugin(c.body), {.interpret = interpret});
            JitRunner run(r.program);
            Audio audio(1, 1);
            run.process(audio);
            CHECK(audio.data[0][0] == c.result);
        }
    }
    CHECK(firstError(plugin("(a, b) = 7.0;")) == "script.type.not_assignable");
    CHECK(firstError(plugin("(a, b) += 7.0;")) == "script.type.not_assignable");
    for (const char* refused :
         {"++(a, b);", "auto& r = (a, b); r = 5;", "double& r = (a, b); r = 5;",
          "Two t; a = (b, t).l;", "Two t; auto& r = (a, t); r.l = 1;", "Two t, u; u = (b, t);",
          "a = (b, call());", "double c = (++a, b) + a;"})
        CHECK_MESSAGE(firstError(plugin(refused)) != "", refused);
}

TEST_CASE("the first scripts' mistakes are refused with a hint") {
    CHECK(firstError("struct X : Effect {};") == "script.include.missing");
    const std::string head = "#include <supple/script.h>\n";
    const std::string info =
        "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n";
    auto plugin = [&](const std::string& body) {
        return head + "struct T : Effect {\n" + info + body + "\n};\n";
    };
    CHECK(firstError(plugin("void process(Block& io) { float buf[16]; }")) ==
          "script.unsupported.c_array");
    CHECK(firstError(plugin("void process(Block& io) { double* p = nullptr; }")) ==
          "script.unsupported.pointer");
    CHECK(firstError(plugin(
              "void process(Block& io) { int n = io.frames; double x = 1.5; int k = x; }")) ==
          "script.type.float_to_int");
    CHECK(firstError(plugin("void process(Block& io) { int a = io.frames / io.channels; }")) ==
          "script.ub.division");
    CHECK(firstError(plugin("double phase; void process(Block& io) {}")) ==
          "script.member.initial");
    CHECK(firstError(plugin("void process(Block& io) { double x; }")) ==
          "script.local.uninitialized");
    CHECK(firstError(plugin("Buffer<float> b; void process(Block& io) { b.resize(10); }")) ==
          "script.rt.allocation");
    CHECK(firstError(plugin("DelayLine d; void process(Block& io) { d.prepare(100); }")) ==
          "script.rt.allocation");
    CHECK(firstError(plugin("void process(Block& io) { double y = sin(1); }")) == "");
    // An Fft is prepared once, at a size it can be, and lives as a member.
    CHECK(firstError(plugin("Fft f; void prepare() { f.prepare(1024); }\n"
                            "void process(Block& io) { f.forward(); "
                            "f.applyWindow(Fft::Window::Blackman); }")) == "");
    for (const char* size : {"1000", "8", "131072", "0", "-16", "3 * 512"}) {
        CAPTURE(size);
        CHECK(firstError(plugin(std::string("Fft f; void prepare() { f.prepare(") + size +
                                "); }\nvoid process(Block& io) {}")) == "script.call.fft_size");
    }
    CHECK(firstError(plugin("Fft f; static constexpr int kSize = 2 * 1024;\n"
                            "void prepare() { f.prepare(kSize); }\n"
                            "void process(Block& io) {}")) == "");
    CHECK(firstError(plugin("Fft f; void process(Block& io) { f.prepare(64); }")) ==
          "script.rt.allocation");
    CHECK(firstError(plugin("void process(Block& io) { Fft f; }")) == "script.local.resource");
    CHECK(firstError(plugin("Fft f; Fft g; void process(Block& io) { g = f; }")) != "");
    CHECK(firstError(plugin("Fft f; void process(Block& io) { f.applyWindow(1); }")) != "");
    CHECK(firstError(plugin("Array<Oversampler, 2> o;\n"
                            "void prepare() { o[0].prepare(1); o[1].prepare(4, "
                            "Oversampler::Phase::Linear); }\n"
                            "void process(Block& io) {}")) == "");
    CHECK(firstError(plugin("void update() { setTail(4800); }\n"
                            "void process(Block& io) { setTail(-1); }")) == "");
    CHECK(firstError(plugin("void process(Block& io) {}\n"
                            "void draw(Canvas& g) { setTail(0); }")) == "script.editor.call");
    CHECK(firstError(plugin("void prepare() { setSettling(48000); }\n"
                            "void process(Block& io) { setSettling(io.slept > 0.0 ? -1 : 0); }")) ==
          "");
    CHECK(firstError(plugin("void process(Block& io) {}\n"
                            "void draw(Canvas& g) { setSettling(0); }")) == "script.editor.call");
    CHECK(firstError(plugin("void process(Block& io) { double y = min(1, 0.5); }")) ==
          "script.call.ambiguous");
    CHECK(firstError(plugin("void process(Block& io) { double y = M_PI; }")) ==
          "script.name.unknown");
    CHECK(firstError(plugin("void processBlock(Block& io) {}")) == "script.plugin.hook_name");
    CHECK(firstError(
              plugin("Random r; void process(Block& io) { double y = r.next() - r.next(); }")) ==
          "script.ub.order");
    // Reading a range and an element in the same expression is safe unless
    // the loop writes to the underlying array, directly or through a call.
    auto rangeUse = [&](const char* type, const char* change) {
        return firstError(
            plugin(std::string("Array<double, 4> a; void bump(double& x) { x += 1.0; }"
                               "double sum() { double s = 0.0; for (") +
                   type + " x : a) { s += x; " + change +
                   " } return s; }"
                   "void process(Block& io) { double y = sum() + a[0]; }"));
    };
    CHECK(rangeUse("const auto&", "").empty());
    CHECK(rangeUse("double&", "").empty());
    CHECK(rangeUse("double&", "x += 1.0;") == "script.ub.order");
    CHECK(rangeUse("double&", "bump(x);") == "script.ub.order");
    CHECK(rangeUse("const auto&", "bump(a[0]);") == "script.ub.order");
    auto audioUse = [&](const char* expr) {
        return firstError(plugin(std::string("double put(Block& b) { b[0][0] = 1.0; return 0.0; }"
                                             "double forward(Block& b) { return put(b); }"
                                             "double get(Block& b) { return b[0][0]; }"
                                             "void process(Block& io) { double y = ") +
                                 expr + "; }"));
    };
    CHECK(audioUse("put(io) + io[0][0]") == "script.ub.order");
    CHECK(audioUse("get(io) + forward(io)") == "script.ub.order");
    CHECK(audioUse("forward(io) + put(io)") == "script.ub.order");
    CHECK(audioUse("get(io) + io[0][0]").empty());
    CHECK(audioUse("put(io) + io.frames").empty());
    CHECK(audioUse("put(io) + io.sidechain(0)[0]").empty());
    for (const char* assignment : {"a[++i] = i;", "a[++i] += i;", "a[i] = i++;"})
        CHECK(firstError(
                  plugin(std::string("void process(Block& io) { Array<int, 4> a; int i = 0; ") +
                         assignment + " }")) == "script.ub.order");
    CHECK(firstError(plugin("void process(Block& io) { Array<int, 4> a; int i = 0; a[i++] = 1; "
                            "a[i] = a[i] + 1; }"))
              .empty());
    CHECK(firstError(plugin(
              "Random r; Random s; void process(Block& io) { double y = r.next() - s.next(); }")) ==
          "");
    CHECK(firstError(plugin(
              "int f(int n) { return n < 1 ? 0 : f(n - 1); } void process(Block& io) { f(3); }")) ==
          "script.call.recursion");
    CHECK(firstError(plugin("int f(int n) { if (n > 0) return 1; } void process(Block& io) {}")) ==
          "script.return.missing_path");
    CHECK(firstError(plugin("Param p = continuous(\"P\", 0, 1, 0, Unit::Furlongs);\n"
                            "void process(Block& io) {}")) == "script.param.unit");
    CHECK(firstError(plugin("Param p = decibels(\"P\", 0, 1, 0).curved(Unit::Hertz);\n"
                            "void process(Block& io) {}")) == "script.param.modifier");
    // Names as C++ looks them up: a member hides a factory of its name, a
    // local's name in its own initializer is that local, and the factories'
    // names are the runtime's.
    CHECK(firstError(plugin("Param ratio = ratio(\"Ratio\", 1, 20, 4);\n"
                            "void process(Block& io) {}")) == "script.name.hidden");
    CHECK(firstError(plugin("Param amount = ratio(\"Ratio\", 1, 20, 4).withKey(\"ratio\");\n"
                            "void process(Block& io) {}")) == "");
    CHECK(firstError(plugin("Param mix = percent(\"Mix\", 50);\n"
                            "void process(Block& io) { double mix = mix * 2.0; }")) ==
          "script.name.self");
    CHECK(firstError(plugin("void process(Block& io) { double sin = sin(0.5); }")) ==
          "script.name.self");
    CHECK(firstError(head + "double percent(double x) { return x * 0.01; }\n" +
                     "struct T : Effect {\n" + info + "void process(Block& io) {}\n};\n") ==
          "script.name.builtin");
    // Files: members of the plugin, declared with their kind, never copied
    // or assigned.
    CHECK(firstError(plugin("AudioFile s = audioFile(\"Sample\").help(\"A sound.\");\n"
                            "Convolver r = impulseResponse(\"Room\");\n"
                            "void process(Block& io) { double x = s.read(0, 1.5) + "
                            "r.process(0, 0.5); }")) == "");
    CHECK(firstError(plugin("AudioFile s;\nvoid process(Block& io) {}")) ==
          "script.file.declaration");
    CHECK(firstError(plugin("Convolver r = audioFile(\"Room\");\nvoid process(Block& io) {}")) ==
          "script.file.kind");
    CHECK(firstError(plugin("AudioFile s = audioFile(\"S\").forSampler(2);\n"
                            "void process(Block& io) {}")) == "script.file.modifier");
    CHECK(firstError(plugin("Convolver s = impulseResponse(\"S\").forSampler();\n"
                            "void process(Block& io) {}")) == "script.file.modifier");
    CHECK(firstError(plugin("AudioFile s = audioFile(\"S\").smoothed(5);\n"
                            "void process(Block& io) {}")) == "script.file.modifier");
    CHECK(firstError(plugin("AudioFile s = audioFile(\"S\");\n"
                            "void process(Block& io) { auto t = s; }")) == "script.local.file");
    CHECK(firstError(plugin("AudioFile s = audioFile(\"S\");\nAudioFile t = audioFile(\"T\");\n"
                            "void process(Block& io) { s = t; }")) == "script.file.read_only");
    CHECK(firstError(plugin("Array<AudioFile, 2> kit;\nvoid process(Block& io) {}")) ==
          "script.file.array");
    CHECK(firstError(plugin("AudioFile a = audioFile(\"S\");\n"
                            "AudioFile b = audioFile(\"T\").withKey(\"a\");\n"
                            "void process(Block& io) {}")) == "script.file.key");
    CHECK(firstError(head + "struct V { AudioFile s = audioFile(\"S\"); };\nstruct T : Effect {\n" +
                     info + "void process(Block& io) {}\n};\n") == "script.file.location");
    // Identities every plugin format and the framework accept.
    auto withInfo = [&](const std::string& fields) {
        return head + "struct T : Effect {\nstatic constexpr Info info = {.name = \"T\", " +
               fields + "};\nvoid process(Block& io) {}\n};\n";
    };
    CHECK(firstError(withInfo(".id = \"com.example.tilt_eq\"")) == "script.plugin.id");
    CHECK(firstError(withInfo(".id = \"com..tilt\"")) == "script.plugin.id");
    CHECK(firstError(withInfo(".id = \"com.example.tilt-eq\"")) == "");
    CHECK(firstError(withInfo(".id = \"com.example.t\", .version = \"1.2\"")) ==
          "script.plugin.info");
    CHECK(firstError(withInfo(".id = \"com.example.t\", .version = \"1.2.10\"")) == "");
    // CLAP features after the main category, which the kind gives.
    CHECK(firstError(withInfo(".id = \"com.example.t\", .features = {\"reverb\", \"stereo\"}")) ==
          "");
    CHECK(firstError(
              withInfo(R"(.id = "com.example.t", .features = {"example:harp", "stereo"})")) == "");
    CHECK(firstError(withInfo(R"(.id = "com.example.t", .features = {"org.example:strings"})")) ==
          "");
    for (const char* tag : {"a:", ":t", "a..b:t", "a:b:c", ".a:b", "a.:b", "a:B"}) {
        CAPTURE(tag);
        CHECK(firstError(withInfo(std::string(".id = \"com.example.t\", .features = {\"") + tag +
                                  "\"}")) == "script.plugin.info");
    }
    CHECK(firstError(withInfo(".id = \"com.example.t\", .features = {\"Reverb\"}")) ==
          "script.plugin.info");
    CHECK(firstError(withInfo(".id = \"com.example.t\", .features = {\"audio-effect\"}")) ==
          "script.plugin.info");
    CHECK(firstError(withInfo(".id = \"com.example.t\", .features = \"reverb\"")) ==
          "script.plugin.info");
    CHECK(firstError(withInfo(".id = \"com.example.t\", .tail = 1, .features = {\"reverb\"}")) ==
          "script.type.designator_order");
    // Instruments: notes reach voices through the voice hooks, which only an
    // instrument has; scripts send no notes, so no note effects.
    auto instrument = [&](const std::string& body) {
        return head + "struct T : Instrument {\n" + info + body + "\n};\n";
    };
    CHECK(firstError(instrument("void process(Block& io) {}")) == "script.plugin.voices");
    CHECK(firstError(instrument("void startVoice(int v) {}\nvoid process(Block& io) {}")) ==
          "script.plugin.voices");
    CHECK(firstError(instrument("void startVoice(double v) {}\nvoid releaseVoice(int v) {}\n"
                                "void process(Block& io) {}")) == "script.plugin.hook");
    CHECK(firstError(plugin("void releaseVoice(int v) {}\nvoid process(Block& io) {}")) ==
          "script.plugin.hook");
    CHECK(
        firstError(plugin("void pedalChange(int cc, int value) {}\nvoid process(Block& io) {}")) ==
        "script.plugin.hook");
    CHECK(firstError(instrument(
              "void startVoice(int v) {}\nvoid releaseVoice(int v) {}\n"
              "void pedalChange(int cc, double value) {}\nvoid process(Block& io) {}")) ==
          "script.plugin.hook");
    CHECK(firstError(plugin("void process(Block& io) { int k = voiceKey(0); }")) ==
          "script.plugin.instrument");
    CHECK(firstError(head + "struct T : NoteEffect {\n" + info + "};\n") == "script.plugin.kind");
    // Per note: expressions and modulation, an instrument's only.
    CHECK(firstError(
              instrument("Param cutoff = frequency(\"Cutoff\", 20, 20000, 1000).polyModulated();\n"
                         "void startVoice(int v) {}\nvoid releaseVoice(int v) {}\n"
                         "void process(Block& io) { double f = cutoff.forVoice(0) * "
                         "(1.0 + voiceBrightness(0)) * voiceVolume(0); }")) == "");
    CHECK(
        firstError(plugin("Param cutoff = frequency(\"Cutoff\", 20, 20000, 1000).polyModulated();\n"
                          "void process(Block& io) {}")) == "script.param.poly");
    CHECK(firstError(plugin("void process(Block& io) { double p = voicePressure(0); }")) ==
          "script.plugin.instrument");
}

TEST_CASE("sources are members of the plugin, and factory patches route them by key") {
    const std::string head = "#include <supple/script.h>\n";
    const std::string hooks =
        "void startVoice(int v) {}\nvoid releaseVoice(int v) {}\n"
        "void process(Block& io) {}\n";
    auto instrument = [&](const std::string& body) {
        return head + "struct T : Instrument {\n" +
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               "Param cutoff = frequency(\"Cutoff\", 20, 20000, 1000).polyModulated();\n" + body +
               "\n" + hooks + "};\n";
    };
    auto effect = [&](const std::string& body) {
        return head + "struct T : Effect {\n" +
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               "Param mix = percent(\"Mix\", 50).modulated();\n" + body +
               "\nvoid process(Block& io) {}\n};\n";
    };
    CHECK(firstError(
              instrument("Source lfo = voiceSource(\"LFO\");\n"
                         "void factoryPatches(Patches& p) { p.add(\"A\").route(\"lfo>cutoff\", "
                         "2).route(\"velocity>cutoff\", 1, \"modwheel\"); }")) == "");
    CHECK(firstError(effect("Source macro = source(\"Macro\").unipolar();")) == "");
    CHECK(firstError(effect("Source lfo = voiceSource(\"LFO\");")) == "script.source.voice");
    CHECK(firstError(instrument("Source velocity = voiceSource(\"Velocity\");")) ==
          "script.source.key");
    CHECK(firstError(instrument("Source a = source(\"A\").withKey(\"x\");\n"
                                "Source b = source(\"B\").withKey(\"x\");")) ==
          "script.source.key");
    CHECK(firstError(instrument("Array<Source, 2> lfos;")) == "script.source.array");
    CHECK(firstError(instrument("Source lfo;")) == "script.source.declaration");
    CHECK(firstError(instrument("Source lfo = voiceSource(\"LFO\").smoothed(2);")) ==
          "script.source.modifier");
    CHECK(firstError(instrument("Source lfo = voiceSource(\"LFO\");\n"
                                "void f() { auto copy = lfo; }")) == "script.local.source");
    CHECK(firstError(instrument("Param fine = cents(\"Fine\", -100, 100, 0).routeRange(5, 1);")) ==
          "script.param.modifier");
    CHECK(firstError(
              instrument("void factoryPatches(Patches& p) { p.add(\"A\").route(\"nothing>cutoff\", "
                         "2); }")) == "script.patch.route");
    CHECK(firstError(effect("Source m = source(\"M\");\n"
                            "void factoryPatches(Patches& p) { p.add(\"A\").route(\"m>gain\", 2); "
                            "}")) == "script.patch.route");
    // An effect has no sources of its own.
    CHECK(
        firstError(effect("void factoryPatches(Patches& p) { p.add(\"A\").route(\"modwheel>mix\", "
                          "2); }")) == "script.patch.route");
}

TEST_CASE("editor code reads parameters and Shared members, and keeps the rest apart") {
    const std::string head = "#include <supple/script.h>\n";
    auto plugin = [&](const std::string& body) {
        return head + "struct T : Effect {\n" +
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               "Param gain = decibels(\"Gain\", -24, 24, 0);\n" +
               "Param out = decibels(\"Out\", -60, 0, 0).meter();\n" + body + "\n};\n";
    };
    const std::string process = "void process(Block& io) {}\n";
    // What editor code may do: read parameters and Shared members, keep
    // members of its own, format text, place controls.
    CHECK(firstError(
              plugin("Shared<double> level;\nSharedArray<float, 8> scope;\n" + process +
                     "void draw(Canvas& g) {\n"
                     "  const char* text = format(\"%.1f dB\", level.get() + gain + scope[1]);\n"
                     "  g.fillText(text, 10, 20);\n"
                     "  g.fillStyle(Theme::accent);\n"
                     "  g.textAlign(TextAlign::Center);\n"
                     "  g.fillText(gain.text(), 10, 40);\n"
                     "  const double at = g.dialArc(50, 50, 20, gain.normalized(), 0.5);\n"
                     "  g.label(\"Gain\", 50 + cos(at) * 30, 50 + sin(at) * 30, TextAlign::Left);\n"
                     "}")) == "");
    CHECK(firstError(plugin("double zoom = 1.0;\nAudioFile s = audioFile(\"S\");\n" + process +
                            "void editor(Editor& e) {\n"
                            "  e.size(300, 200);\n"
                            "  e.knob(gain, 10, 10, 80, 90);\n"
                            "  e.readout(out, 100, 10, 120, 30);\n"
                            "  e.file(s, 10, 110, 200, 40);\n"
                            "  zoom = 2.0;\n"
                            "}\n"
                            "void draw(Canvas& g) { g.scale(zoom, zoom); }")) == "");
    // A member both sides use, and one only prepare() fills.
    CHECK(firstError(plugin("double peak = 0.0;\nvoid process(Block& io) { peak = 1.0; }\n"
                            "void draw(Canvas& g) { g.fillRect(0, 0, peak, 1); }")) ==
          "script.editor.member");
    CHECK(firstError(plugin("double table = 0.0;\nvoid prepare() { table = 2.0; }\n" + process +
                            "void draw(Canvas& g) { g.fillRect(0, 0, table, 1); }")) ==
          "script.editor.member");
    // The editor may read the loader's immutable audio. Processing a
    // convolution would modify audio history and still belongs to the DSP.
    CHECK(firstError(plugin("AudioFile s = audioFile(\"S\");\n"
                            "void process(Block& io) { io[0][0] = s.read(0, 0.5); }\n"
                            "void draw(Canvas& g) { double n = s.frames(); }\n"
                            "void pointer(Pointer& p) { gain.edit(s.peak(0, 0, 100)); }")) == "");
    CHECK(firstError(plugin("Convolver s = impulseResponse(\"S\");\n" + process +
                            "void draw(Canvas& g) { double n = s.length(); }")) ==
          "script.editor.file");
    // What editor code may not change.
    CHECK(firstError(plugin("Shared<double> level;\n" + process +
                            "void draw(Canvas& g) { level.set(0.0); }")) ==
          "script.editor.shared_write");
    CHECK(firstError(plugin("SharedArray<float, 4> s;\n" + process +
                            "void draw(Canvas& g) { s[0] = 1; }")) == "script.editor.shared_write");
    CHECK(firstError(plugin(process + "void draw(Canvas& g) { out.set(1.0); }")) ==
          "script.editor.param_write");
    // Each side's built-ins.
    CHECK(firstError(plugin("void process(Block& io) { const char* t = format(\"%d\", 1); }")) ==
          "script.editor.call");
    CHECK(firstError(plugin("DelayLine d;\n" + process +
                            "void draw(Canvas& g) { d.prepare(10); }")) == "script.editor.call");
    // Text is made where it is drawn: no member holds it, in an Array either.
    CHECK(firstError(plugin("Array<const char*, 2> names = {\"A\", \"B\"};\n" + process)) ==
          "script.text.member");
    CHECK(firstError(plugin("struct Row { Array<Array<const char*, 2>, 2> words; };\nRow row;\n" +
                            process)) == "script.text.member");
    // format()'s pattern is checked as it is written.
    CHECK(firstError(plugin(process +
                            "void draw(Canvas& g) { g.fillText(format(\"%s\", 1.0), 0, 0); }")) ==
          "script.format.conversion");
    CHECK(
        firstError(plugin(
            process + "void draw(Canvas& g) { g.fillText(format(\"%d and %d\", 1.0), 0, 0); }")) ==
        "script.format.count");
    // trace() is the audio code's, under a name written out.
    CHECK(firstError(plugin("void process(Block& io) { trace(\"x\", 1.0); trace(\"y\", 2.0, 3); "
                            "}")) == "");
    CHECK(firstError(plugin("void process(Block& io) { const char* name = \"x\"; "
                            "trace(name, 1.0); }")) == "script.trace.name");
    CHECK(firstError(plugin("void process(Block& io) { trace(\"" + std::string(48, 'a') +
                            "\", 1.0); }")) == "script.trace.name");
    CHECK(firstError(plugin(process + "void draw(Canvas& g) { trace(\"x\", 1.0); }")) ==
          "script.editor.call");
    // As many names as a trace keeps (a name given twice is one), not more.
    std::string names;
    for (int k = 0; k < 16; ++k) names += "trace(\"n" + std::to_string(k) + "\", 1.0); ";
    CHECK(firstError(plugin("void process(Block& io) { " + names + "trace(\"n0\", 2.0); }")) == "");
    CHECK(firstError(plugin("void process(Block& io) { " + names + "trace(\"n16\", 2.0); }")) ==
          "script.trace.names");
    // Shared state belongs to the plugin struct, starts at zero, holds numbers.
    CHECK(firstError(plugin(process + "void draw(Canvas& g) { Shared<double> x; }")) ==
          "script.shared.where");
    CHECK(firstError(plugin("Shared<double> level = 1;\n" + process)) == "script.shared.initial");
    CHECK(firstError(plugin("Shared<Biquad> f;\n" + process)) == "script.shared.type");
    CHECK(firstError(head + "struct V { Shared<double> x; };\nstruct T : Effect {\n" +
                     "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
                     process + "};\n") == "script.shared.where");
    // The hooks, as the runtime calls them.
    CHECK(firstError(plugin(process + "void draw() {}")) == "script.plugin.hook");
    CHECK(firstError(plugin(process + "void paint(Canvas& g) {}")) == "script.plugin.hook_name");
    // pointer() edits parameters, as a user would; nothing else in the
    // editor does, and it needs a draw() to act on.
    const std::string draw = "void draw(Canvas& g) {}\n";
    CHECK(firstError(plugin("bool held = false;\n" + process + draw +
                            "void pointer(const Pointer& p) {\n"
                            "  if (p.action() == PointerAction::Drag && held)\n"
                            "    move(xToHz(p.x(), 20, 20000, 0, 100));\n"
                            "  if (p.doubleClick()) gain.reset();\n"
                            "  held = p.within(1, 2, 3) || p.over(0, 0, 4, 4);\n"
                            "}\n"
                            "void move(double hz) { gain.editNormalized(hz / 20000); }")) == "");
    CHECK(firstError(plugin(process + "void draw(Canvas& g) { gain.edit(0); }")) ==
          "script.editor.edit");
    CHECK(firstError(plugin(process + "void draw(Canvas& g) { nudge(); }\n"
                                      "void nudge() { gain.reset(); }")) == "script.editor.edit");
    CHECK(firstError(plugin("void process(Block& io) { gain.edit(0); }\n" + draw)) ==
          "script.editor.call");
    // An instrument's pointer() plays it, as its keyboard does; nothing else does.
    auto synth = [&](const std::string& body) {
        return head + "struct T : Instrument {\n" +
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               "void startVoice(int v) {}\nvoid releaseVoice(int v) {}\n" + process + draw + body +
               "\n};\n";
    };
    CHECK(firstError(synth("void pointer(const Pointer& p) {\n"
                           "  if (p.action() == PointerAction::Press) playNote(36, 0.8, true);\n"
                           "}")) == "");
    CHECK(firstError(synth("void editor(Editor& e) { playNote(36, 1, true); }")) ==
          "script.editor.edit");
    CHECK(firstError(head + "struct T : Instrument {\n" +
                     "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
                     "void startVoice(int v) { playNote(36, 1, true); }\n"
                     "void releaseVoice(int v) {}\n" +
                     process + "};\n") == "script.editor.call");
    CHECK(firstError(plugin(process + draw +
                            "void pointer(const Pointer& p) { playNote(36, 1, true); }")) ==
          "script.plugin.instrument");
    CHECK(firstError(plugin(process + "void pointer(const Pointer& p) {}")) ==
          "script.editor.pointer");
    CHECK(firstError(plugin(process + draw + "int pointer(const Pointer& p) { return 0; }")) ==
          "script.plugin.hook");
    CHECK(firstError(plugin(process + draw + "void onMouseDown(const Pointer& p) {}")) ==
          "script.plugin.hook_name");
}

TEST_CASE("noteNames() names an instrument's keys from its parameters") {
    const std::string head = R"(#include <supple/script.h>

int above(int key) { return key + 1; }

struct T : Instrument {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    Param low = integer("Low", 0, 127, 36);
    void startVoice(int v) {}
    void releaseVoice(int v) {}
    void process(Block& io) {}
)";
    const auto script = [&](const std::string& body) { return head + body + "\n};\n"; };
    auto r = compileOk(script(R"(    void noteNames(NoteNames& names) {
        names.add(low.index(), "Kick");
        names.add(above(low.index()), low.index() > 40 ? "High" : "Low");
        names.add(low.index(), "Again");
        names.add(128, "Outside");
        names.add(-1, "Outside");
    })"));
    scripttest::JitRunner run(r.program);
    auto names = run.noteNames();
    CHECK(names.name[36] == "Kick");  // the first of its two
    CHECK(names.name[37] == "Low");
    CHECK(std::count(names.name.begin(), names.name.end(), "") == 126);
    run.set(0, 60);
    names = run.noteNames();
    CHECK(names.name[36] == "");
    CHECK(names.name[60] == "Kick");
    CHECK(names.name[61] == "High");

    const std::string named = "void noteNames(NoteNames& names) ";
    CHECK(firstError(script("void noteNames(const NoteNames& names) {}")) == "script.plugin.hook");
    CHECK(firstError(script(named + "{ low.edit(3); }")) == "script.editor.edit");
    CHECK(firstError(script("AudioFile s = audioFile(\"S\");\n"
                            "int key() { return s.frames(); }\n" +
                            named + "{ names.add(key(), \"Hit\"); }")) == "script.editor.file");
    CHECK(firstError(script(R"(AudioFile s = audioFile("S");
        const AudioFile& pick() const { return s; }
        void noteNames(NoteNames& names) { names.add(pick().frames(), "Sample"); })")) ==
          "script.editor.file");
    CHECK(firstError(script(named + "{ noteNames(names); }")) == "script.call.hook");
    CHECK(firstError("#include <supple/script.h>\nstruct T : Effect {\n"
                     "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
                     named + "{}\nvoid process(Block& io) {}\n};\n") == "script.plugin.hook");

    // A script from before the hook may have a function of that name.
    auto own = compileOk(script(R"(    int noteNames(int key) { return key; }
    void prepare() { noteNames(3); })"));
    CHECK(!own.program->noteNames());
}

TEST_CASE("continuous() takes a unit, for the units without a factory") {
    const std::string source = R"(#include <supple/script.h>

struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    Param tempo = continuous("Tempo", 40, 240, 120, Unit::Bpm);
    Param plain = continuous("Amount", 0, 1, 0.5);
    Param across = continuous("Width", 1, 60, 18, Unit::Meters);
    void process(Block& io) {}
};
)";
    auto r = compileOk(source);
    REQUIRE(r.program->params().size() == 3);
    CHECK(r.program->params()[0].unit == scriptc::ParamModel::Unit::Bpm);
    CHECK(r.program->params()[0].unitName() == "bpm");
    CHECK(r.program->params()[1].unit == scriptc::ParamModel::Unit::None);
    CHECK(r.program->params()[1].unitName() == "");
    CHECK(r.program->params()[2].unit == scriptc::ParamModel::Unit::Meters);
    CHECK(r.program->params()[2].unitName() == "m");
}

TEST_CASE("an instrument takes its notes through voice hooks") {
    const std::string source = R"(#include <supple/script.h>

struct Synth : Instrument {
    static constexpr Info info = {.name = "Synth", .id = "com.example.synth", .voices = 4};
    Param glide = milliseconds("Glide", 0, 500, 0);

    struct Voice {
        Oscillator osc;
        Adsr env;
    };
    Array<Voice, 4> voice;

    void update() {
        setVoiceMode(glide > 0 ? VoiceMode::Legato : VoiceMode::Poly);
        setGlide(glide);
    }
    void startVoice(int v, bool retrigger) {
        if (retrigger) voice[v].env.gate(true);
    }
    void releaseVoice(int v) { voice[v].env.gate(false); }
    void stopVoice(int v) { voice[v].env.kill(); }
    void pedalChange(int number, int value) { if (number == 67) setGlide(value); }
    void process(Block& io) {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            for (int i = 0; i < io.frames; ++i) {
                voice[v].osc.setFrequency(voiceHz(v, i));
                const double tone = voice[v].osc.next();
                const double x = tone * voice[v].env.next() * voiceVelocity(v);
                for (int c = 0; c < io.channels; ++c) io[c][i] += x;
            }
            if (!voice[v].env.active()) voiceFinished(v);
        }
    }
};
)";
    auto r = compileOk(source);
    CHECK(r.program->kind() == scriptc::PluginKind::Instrument);
    CHECK(r.program->info().voices == 4);
    CHECK(r.program->startVoiceRetrigger() != nullptr);
    CHECK(r.program->startVoice() == nullptr);
    CHECK(r.program->releaseVoice() != nullptr);
    CHECK(r.program->stopVoice() != nullptr);
    CHECK(r.program->pedalChange() != nullptr);
}

TEST_CASE("every whole script in the guides compiles") {
    // A guide's ```cpp blocks that are scripts (they include the runtime):
    // what an agent copies first must be right.
    int scripts = 0;
    for (const auto& entry : std::filesystem::directory_iterator(SUPPLE_SKILL_GUIDES)) {
        if (entry.path().extension() != ".md") continue;
        const auto guide = entry.path().filename().string();
        std::ifstream in(entry.path());
        REQUIRE_MESSAGE(in, guide);
        std::stringstream all;
        all << in.rdbuf();
        const std::string text = all.str();
        for (size_t at = text.find("```cpp\n"); at != std::string::npos;
             at = text.find("```cpp\n", at + 1)) {
            const size_t begin = at + 7, end = text.find("```", begin);
            REQUIRE(end != std::string::npos);
            const std::string block = text.substr(begin, end - begin);
            if (block.find("#include <supple/script.h>") == std::string::npos) continue;
            ++scripts;
            auto r = scriptc::compile(block);
            INFO(guide << ":\n" << block);
            CHECK_MESSAGE(r.program != nullptr, scriptc::toText(r.diagnostics));
        }
    }
    CHECK(scripts >= 6);
}

TEST_CASE("invalid constant division reports an error without executing it") {
    for (const char* op : {"/", "%"}) {
        const std::string source =
            "#include <supple/script.h>\n"
            "struct T : Effect {\n"
            "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
            "void process(Block& io) { int x = (-2147483647 - 1) " +
            std::string(op) + " -1; }\n};\n";
        CHECK(firstError(source) == "script.ub.division");
    }
}

TEST_CASE("literals must have the same spelling and type as C++") {
    auto script = [](const std::string& expression) {
        return "#include <supple/script.h>\n"
               "struct T : Effect {\n"
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
               "void process(Block& io) { double x = " +
               expression + "; }\n};\n";
    };
    for (const char* literal : {"1e", "1e+", "1.2.3", "1'e3", "1.0'f", "0x'1"}) {
        INFO(literal);
        CHECK(firstError(script(literal)) == "script.lex.number");
    }
    for (const char* literal : {"0x1u", "0x1L", "0x1ULL"}) {
        INFO(literal);
        CHECK(firstError(script(literal)) == "script.lex.int_suffix");
    }
    for (const char* literal : {"1'000", "1.25e+2", "1.0e1'0", "0xA'B", "0b10'01"}) {
        INFO(literal);
        CHECK(firstError(script(literal)).empty());
    }
    CHECK(firstError(script("1; // comment \\\n io[0][0] = 2")) == "script.lex.continuation");
    CHECK(firstError(script("1; const char* text = \"\\012\"")) == "script.lex.escape");
}

TEST_CASE("floating literals retain direct rounding and underflow behavior") {
    const auto result = compileOk(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    void process(Block& io) {
        io[0][0] = 1e-400;
        io[0][1] = 1e-50f;
        io[0][2] = 1e-45f;
        io[0][3] = 5e-324;
        io[0][4] = 1.0000000596046447753906250000000000000000000000000000000001f;
    }
};)");
    JitRunner runner(result.program);
    Audio audio(1, 5);
    runner.process(audio);
    CHECK(audio.data[0] ==
          std::vector<double>{0, 0, static_cast<double>(std::numeric_limits<float>::denorm_min()),
                              std::numeric_limits<double>::denorm_min(),
                              static_cast<double>(std::nextafter(1.0f, 2.0f))});
    for (const char* literal : {"1e400", "1e50f"})
        CHECK(firstError("#include <supple/script.h>\nstruct T : Effect { double x = " +
                         std::string(literal) + "; void process(Block& io) {} };") ==
              "script.lex.range");
}

TEST_CASE("numeric literals ignore the host decimal separator") {
    const std::string original = std::setlocale(LC_NUMERIC, nullptr);
    struct Restore {
        const std::string& locale;
        ~Restore() { std::setlocale(LC_NUMERIC, locale.c_str()); }
    } restore{original};
    bool available = false;
    for (const char* locale :
         {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8", "de-DE", "German_Germany.1252"})
        if (std::setlocale(LC_NUMERIC, locale)) {
            available = true;
            break;
        }
    if (!available) {
        // CI installs one and sets this, so the check cannot pass there unexercised.
        CHECK_MESSAGE(!std::getenv("SUPPLE_REQUIRE_COMMA_LOCALE"),
                      "no comma-decimal locale is installed");
        MESSAGE("No comma-decimal locale installed; locale-specific check skipped");
        return;
    }
    const auto result = compileOk(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    void process(Block& io) {
        io[0][0] = 1.25;
        io[0][1] = 1.25f;
    }
};)");
    JitRunner runner(result.program);
    Audio audio(1, 2);
    runner.process(audio);
    CHECK(audio.data[0] == std::vector<double>{1.25, 1.25});
}

TEST_CASE("sidechain views return zero outside their bounds") {
    const std::string source = R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t", .sidechain = true};
    void process(Block& io) {
        auto key = io.sidechain(0);
        io[-1][0] = 42;
        io[0][0] = key[-1];
        io[0][1] = key[io.frames];
        io[0][2] = key[0];
        io[-1][0] = 42;
        io[0][3] = io.sidechain(-1)[0];
    }
};
)";
    for (bool interpret : {false, true}) {
        scriptc::Options options;
        options.interpret = interpret;
        auto result = compileOk(source, options);
        for (bool connected : {false, true}) {
            JitRunner run(result.program);
            Audio key(2, 4);
            key.data[0][0] = 0.5;
            run.key = connected ? &key : nullptr;
            Audio audio(2, 4);
            run.process(audio);
            CHECK(audio.data[0] == std::vector<double>{0, 0, connected ? 0.5 : 0.0, 0});
        }
    }
}

TEST_CASE("invalid metadata always has an actionable hint") {
    auto plugin = [](const std::string& declaration) {
        return "#include <supple/script.h>\n"
               "struct T : Effect {\n"
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               declaration + "\nvoid process(Block& io) {}\n};\n";
    };
    for (const std::string factory :
         {"decibels(\"\", -12, 12, 0)", "decibels(\"P\", 1, 0, 0)", "decibels(\"P\", -12, 12, 20)",
          "frequency(\"P\", 0, 1000, 500)",
          "continuous(\"P\", 0, 1, 0).curved(Curve::Pow, 1.0 / 0.0)",
          "continuous(\"P\", 0, 1, 0).smoothed(0.0 / 0.0)", "integer(\"P\", 0, 1e20, 0)",
          "choice(\"P\", {\"A\", \"A\"}, 0)", "choice(\"P\", {\"A\", \"B\"}, 0).offAtMin()",
          "decibels(\"P\", -12, 12, 0).meter().smoothed(20)",
          "decibels(\"P\", -12, 12, 0).meter().modulated()"}) {
        INFO(factory);
        CHECK(firstError(plugin("Param p = " + factory + ";")) == "script.param.range");
    }
    for (const std::string modifier : {"meter(1)", "help(\"a\", \"b\")", "withId(1, 2)",
                                       "smoothed()", "curved(Curve::Pow, 2, 3)"}) {
        INFO(modifier);
        CHECK(firstError(plugin("Param p = decibels(\"P\", -12, 12, 0)." + modifier + ";")) ==
              "script.param.modifier");
    }
    CHECK(firstError(plugin("AudioFile s = audioFile(\"S\").withKey(\"a.b\");")) ==
          "script.file.key");
}

TEST_CASE("a mutable reference cannot default to a temporary") {
    CHECK(firstError(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    double read(int& value = 1) { return value; }
    void process(Block& io) {}
};
)") == "script.type.reference");
}

TEST_CASE("array size does not make its subscript a constant expression") {
    CHECK(firstError(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    void process(Block& io) {
        Array<Array<int, 2>, 2> a;
        constexpr int width = a[0].size();
    }
};
)") == "script.constant.required");
}

TEST_CASE("the local storage limit covers a function's complete frame") {
    auto plugin = [](const std::string& body) {
        return "#include <supple/script.h>\n"
               "struct T : Effect {\n"
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
               "void process(Block& io) { " +
               body + " }\n};\n";
    };
    CHECK(firstError(plugin("Array<double, 8000> a;")).empty());
    CHECK(firstError(plugin("Array<double, 8000> a; Array<double, 8000> b;")) ==
          "script.local.size");
    CHECK(firstError(plugin("Array<double, 8000> a; auto b = a;")) == "script.local.size");
}

TEST_CASE("what a C++ compiler would refuse is refused, so a source export builds") {
    const std::string head =
        "#include <supple/script.h>\n"
        "constexpr int kOne = 1;\n";
    const std::string plugin =
        "struct T : Effect {\n"
        "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n";
    CHECK(firstError(head + plugin + "void process(Block& io) noexcept {}\n};\n").empty());
    CHECK(firstError(head + plugin + "void process(Block& io) noexcept(unknownName) {}\n};\n") ==
          "script.unsupported.noexcept");
    CHECK(firstError(head + "double later();\n").size() > 0);  // separate declarations: refused
    CHECK(firstError(head +
                     "double earlier() { return later(); }\n"
                     "double later() { return 1.0; }\n" +
                     plugin + "void process(Block& io) { io[0][0] = earlier(); }\n};\n") ==
          "script.name.order");
    CHECK(firstError(head + plugin +
                     "void process(Block& io) { io[0][0] = kTwo; }\n};\n"
                     "constexpr double kTwo = 2.0;\n") == "script.name.order");
    // Types and constants alike. A struct's own members are visible to its
    // bodies and initializers wherever they stand, and to nothing above them
    // otherwise.
    CHECK(firstError(head + plugin + "Voice v;\nvoid process(Block& io) {}\n};\n" +
                     "struct Voice { double x = 0; };\n") == "script.name.order");
    CHECK(firstError(head + plugin + "void process(Block& io) { Voice v; io[0][0] = v.x; }\n};\n" +
                     "struct Voice { double x = 0; };\n") == "script.name.order");
    CHECK(firstError(head + plugin + "Mode m = Mode::A;\nvoid process(Block& io) {}\n};\n" +
                     "enum class Mode { A };\n") == "script.name.order");
    CHECK(firstError(head + plugin + "Voice v;\nstruct Voice { double x = 0; };\n" +
                     "void process(Block& io) {}\n};\n") == "script.name.order");
    CHECK(firstError(head + plugin + "Array<int, kSize> a;\nstatic constexpr int kSize = 4;\n" +
                     "void process(Block& io) {}\n};\n") == "script.name.order");
    CHECK(firstError(head + plugin +
                     "int n = kSize;\nvoid process(Block& io) { Voice v; io[0][0] = " +
                     "v.x + kSize; }\nstatic constexpr int kSize = 4;\n" +
                     "struct Voice { double x = 0; };\n};\n")
              .empty());
    // A parameter or a loop's variable shares its scope with the braces.
    CHECK(firstError(head + plugin +
                     "void f(int n) { int n = 1; }\nvoid process(Block& io) {}\n};\n") ==
          "script.name.duplicate");
    CHECK(firstError(head + plugin + "void f(int n) { { int n = 1; } }\n" +
                     "void process(Block& io) {}\n};\n")
              .empty());
    for (const char* loop : {"for (int i = 0; i < 3; ++i) { double i = 1; }",
                             "Array<int, 3> a; for (auto i : a) { double i = 1; }"})
        CHECK(firstError(head + plugin + "void process(Block& io) { " + loop + " }\n};\n") ==
              "script.name.duplicate");
    CHECK(firstError(head + "constexpr int bad = 2147483647 + kOne;\n" + plugin +
                     "void process(Block& io) {}\n};\n") == "script.constant.overflow");
    CHECK(firstError(head + "constexpr int fine = 2147483646 + kOne;\n" + plugin +
                     "void process(Block& io) {}\n};\n")
              .empty());
}

TEST_CASE("a function returns on every path that can reach its end") {
    auto check = [](const std::string& body) {
        return firstError(
            "#include <supple/script.h>\nstruct T : Effect {\n"
            "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
            "double f(int k) const { double y = 3; " +
            body + " }\nvoid process(Block& io) { io[0][0] = f(io.frames); }\n};\n");
    };
    for (const char* complete : {
             "return y;",
             "if (k) return 1; else return 2;",
             "switch (k) { case 0: return 1; default: return y; }",
             "switch (k) { case 0: y = 1; case 1: return y; break; default: return 2; }",
             "switch (k) { case 0: { y = 1; break; } default: return y; } return 0;",
             "switch (k) { case 0: while (k < 3) { ++y; break; } return y; default: return 1; }",
             "for (;;) { if (k > 3) return y; y += k; }",
             "while (true) { switch (k) { case 0: break; default: return y; } }",
             "do { return y; } while (k > 0);",
             "do { if (k) continue; return y; } while (true);",
             "{ return y; } y = 2;",
         })
        CHECK_MESSAGE(check(complete) == "", complete);
    for (const char* missing : {
             "",
             "if (k) return 1;",
             "switch (k) { case 0: return 1; case 1: return 2; }",
             "switch (k) { case 0: { y = 1; break; } default: return y; }",
             "switch (k) { case 0: if (k) break; return 1; default: return y; }",
             "switch (k) { default: return y; case 0: y = 1; }",
             "for (;;) { if (k > 3) break; return y; }",
             "for (int i = 0; i < k; ++i) return y;",
             "while (k > 0) return y;",
             "do { if (k) continue; return y; } while (k > 0);",
         })
        CHECK_MESSAGE(check(missing) == "script.return.missing_path", missing);
}

TEST_CASE("constants are settled once, in the scope they are written in") {
    auto plugin = [](const std::string& top, const std::string& members) {
        return "#include <supple/script.h>\n" + top +
               "struct T : Effect {\n"
               "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n" +
               members + "\nvoid process(Block& io) {}\n};\n";
    };
    CHECK(firstError(plugin("", "static constexpr int kA = kA + 1;")) == "script.constant.cycle");
    CHECK(firstError(plugin("enum class E { A = static_cast<int>(E::B), B };\n", "")) ==
          "script.constant.cycle");
    CHECK(firstError(plugin("enum class E { A, B = static_cast<int>(E::A) + 4 };\n", "")) == "");
    CHECK(firstError(plugin("enum class E { A = 2147483647 };\n", "")) == "");
    CHECK(firstError(plugin("enum class E { A = 2147483647, B };\n", "")) == "script.enum.range");
    CHECK(firstError(plugin("enum class E { A = 1.5 };\n", "")) == "script.constant.required");
    CHECK(firstError(plugin("struct S { static constexpr int kA = 2; static constexpr int kB = "
                            "kA * 2; };\n",
                            "Array<double, S::kB> a;")) == "");
}

TEST_CASE("wide strings and a prepare() or process() called by hand are refused by name") {
    auto plugin = [](const std::string& name, const std::string& members) {
        return "#include <supple/script.h>\nstruct T : Effect {\n"
               "static constexpr Info info = {.name = " +
               name + ", .id = \"com.example.t\"};\n" + members +
               "\nvoid prepare() {}\nvoid update() {}\nvoid process(Block& io) {}\n};\n";
    };
    for (const char* name : {"L\"T\"", "u\"T\"", "U\"T\"", "u8\"T\""})
        CHECK_MESSAGE(firstError(plugin(name, "")) == "script.lex.wide_string", name);
    CHECK(firstError(plugin("\"T\"", "void f() { prepare(); }")) == "script.call.hook");
    CHECK(firstError(plugin("\"T\"", "void f(Block& io) { process(io); }")) == "script.call.hook");
    CHECK(firstError(plugin("\"T\"", "void f() { update(); }")) == "");
}

TEST_CASE("the frames along a chain of calls are limited together") {
    // Each function holds 60 KiB; a chain of n of them needs n times that.
    auto chain = [](int n) {
        std::string text =
            "#include <supple/script.h>\n"
            "struct T : Effect {\n"
            "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
            "double f0() { Array<double, 7500> a; a[0] = 1.0; return a[0]; }\n";
        for (int i = 1; i < n; ++i)
            text += "double f" + std::to_string(i) + "() { Array<double, 7500> a; a[0] = f" +
                    std::to_string(i - 1) + "(); return a[0]; }\n";
        return text + "void process(Block& io) { io[0][0] = f" + std::to_string(n - 1) +
               "(); }\n};\n";
    };
    CHECK(firstError(chain(4)).empty());
    CHECK(firstError(chain(5)) == "script.stack");
}

TEST_CASE("calls spend the loop budget, so a tree of calls without loops stops") {
    // f16 calls f15 twice, ... down to f0: 65536 calls of f0 in all.
    std::string source =
        "#include <supple/script.h>\n"
        "struct T : Effect {\n"
        "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
        "double count = 0;\n"
        "void f0() { count += 1; }\n";
    for (int i = 1; i <= 16; ++i)
        source += "void f" + std::to_string(i) + "() { f" + std::to_string(i - 1) + "(); f" +
                  std::to_string(i - 1) + "(); }\n";
    source += "void process(Block& io) { f16(); io[0][0] = count; }\n};\n";
    auto result = compileOk(source);
    JitRunner run(result.program);
    Audio audio(2, 1);
    script::detail::CurrentScope current(&run.instance);
    run.instance.budget = 10000;
    run.blocks(audio, 1, [&](script::Block& block) {
        callRealtime(result.program->process(), &run.instance, run.self(), &block);
    });
    CHECK(run.instance.status.budgetExceeded.load() == 1);
    CHECK(audio.data[0][0] == 0.0);
}

TEST_CASE("loop budgets stop all back edges and unwind script calls") {
    for (const std::string loop :
         {"while (true) { continue; }", "for (;;) { continue; }", "do { continue; } while (true);",
          "Array<int, 8> a; for (int x : a) { continue; }"}) {
        const std::string source =
            "#include <supple/script.h>\n"
            "struct T : Effect {\n"
            "static constexpr Info info = {.name = \"T\", .id = \"com.example.t\"};\n"
            "double work() { " +
            loop +
            " return 1.0; }\n"
            "void process(Block& io) { io[0][0] = work(); io[0][1] = 2.0; }\n};\n";
        for (bool interpret : {false, true}) {
            INFO(loop << ", interpret=" << interpret);
            scriptc::Options options;
            options.interpret = interpret;
            auto result = compileOk(source, options);
            JitRunner run(result.program);
            Audio audio(2, 2);
            script::detail::CurrentScope current(&run.instance);
            run.instance.budget = 3;
            run.blocks(audio, 2, [&](script::Block& block) {
                if (interpret)
                    result.program->process()(&run.instance, run.self(), &block);
                else
                    callRealtime(result.program->process(), &run.instance, run.self(), &block);
            });
            CHECK(run.instance.status.budgetExceeded.load() == 1);
            CHECK(run.instance.status.budgetLine.load() == 4);
            CHECK(run.instance.budget < 0);
            CHECK(audio.data[0] == std::vector<double>{0, 0});
        }
    }
}

TEST_CASE("NaN comparisons and bounded sidechain reads run in a JIT audio hook") {
    auto result = compileOk(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    void process(Block& io) {
        double x = sqrt(-1.0);
        io[0][0] = x != 0.0;
        io[0][1] = x < 0.0;
        io[0][2] = x == x;
        io[0][3] = bool(x);
        auto key = io.sidechain(0);
        io[0][4] = key[-1];
    }
};
)");
    JitRunner run(result.program);
    Audio audio(2, 5);
    script::detail::CurrentScope current(&run.instance);
    run.instance.budget = 100;
    run.blocks(audio, 5, [&](script::Block& block) {
        callRealtime(result.program->process(), &run.instance, run.self(), &block);
    });
    CHECK(audio.data[0] == std::vector<double>{1, 0, 0, 1, 0});
}

TEST_CASE("a value squared where registers spill compiles (MIR's allocator, patched)") {
    // MIR 1.0.0 asserted on an instruction naming one spilled register as its
    // result and both operands (e = e * e after coalescing), aborting the host.
    compileOk(R"(#include <supple/script.h>
struct Sec { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };
void poles(Sec& s, double wn, double zeta) {
    const double e = exp(-zeta * wn);
    s.a2 = e * e;
    if (zeta < 1.0)
        s.a1 = -2.0 * e * cos(wn * sqrt(1.0 - zeta * zeta));
    else
        s.a1 = -2.0 * e * cosh(wn * sqrt(zeta * zeta - 1.0));
}
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    Param zeta = continuous("Zeta", 0.1, 4, 0.7);
    Sec s;
    void update() { poles(s, 0.3, zeta); }
    void process(Block& io) {}
};
)");
}

TEST_CASE("float equality where registers run past xmm7 compiles and runs (MIR, patched)") {
    // MIR 1.0.0's pattern for a float == or != left out the REX prefix its
    // xmm8-15 operands need, so its size estimate fell a byte short: a debug
    // build asserted, aborting the host, and a release build could choose a
    // short jump that does not reach.
    auto result = compileOk(R"(#include <supple/script.h>
struct T : Effect {
    static constexpr Info info = {.name = "T", .id = "com.example.t"};
    void process(Block& io) {
        Array<float, 12> f;
        for (int k = 0; k < 12; ++k) f[k] = static_cast<float>(io[0][k]);
        float a = f[0], b = f[1], c = f[2], d = f[3], e = f[4], g = f[5];
        float h = f[6], i = f[7], j = f[8], l = f[9], m = f[10], n = f[11];
        float nan = static_cast<float>(sqrt(-1.0));
        int same = 0, differ = 0;
        if (a == b) same += 1;
        if (c != d) differ += 1;
        if (e == g) same += 1;
        if (h != i) differ += 1;
        if (j == l) same += 1;
        if (m != n) differ += 1;
        if (nan == nan) same += 100;
        if (nan != nan) differ += 10;
        io[0][0] = same;
        io[0][1] = differ;
        io[0][2] = a + b + c + d + e + g + h + i + j + l + m + n;
    }
};
)");
    JitRunner run(result.program);
    Audio audio(1, 12);
    audio.data[0] = {1, 1, 2, 3, 4, 4, 5, 5, 6, 6, 7, 8};
    script::detail::CurrentScope current(&run.instance);
    run.instance.budget = 1000;
    run.blocks(audio, 12, [&](script::Block& block) {
        callRealtime(result.program->process(), &run.instance, run.self(), &block);
    });
    CHECK(audio.data[0][0] == 3);   // a == b, e == g, j == l; NaN equals nothing
    CHECK(audio.data[0][1] == 12);  // c != d, m != n, and NaN differs from itself
    CHECK(audio.data[0][2] == 52);
}

// A delay line in the plainest form, whose clear() zeroes the whole ring.
struct PlainDelay {
    explicit PlainDelay(int longest) {
        std::size_t size = 4;
        while (size < static_cast<std::size_t>(longest) + 4) size <<= 1;
        ring.assign(size, 0.0);
    }
    double at(std::size_t back) const { return ring[(newest - back) % ring.size()]; }
    double capacity() const { return static_cast<double>(ring.size() - 4); }
    void push(double x) { ring[++newest % ring.size()] = x; }
    void clear() { std::fill(ring.begin(), ring.end(), 0.0); }
    double read(double delay) const {
        delay = std::clamp(delay, 0.0, capacity());
        const auto whole = static_cast<std::size_t>(delay);
        // Before the newest sample there is none yet: it stands for its neighbour.
        const double newer = whole == 0 ? at(0) : at(whole - 1);
        return dsp::hermite(newer, at(whole), at(whole + 1), at(whole + 2),
                            delay - std::floor(delay));
    }
    std::vector<double> ring;
    std::size_t newest = std::size_t{1} << 32;  // never wraps below zero
};

// DelayLine's clear() is O(1): it reads what it held before as zero instead
// of zeroing the ring. Every read, around the edge of what was pushed since,
// must equal a line whose ring was zeroed, to the bit.
TEST_CASE("a cleared DelayLine reads exactly as a zeroed one") {
    for (const int longest : {0, 5, 100, 1000}) {
        CAPTURE(longest);
        script::DelayLine line;
        PlainDelay reference(longest);
        line.prepare(longest);
        std::uint32_t seed = 12345;
        auto next = [&] {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<double>(seed >> 8) / double(1 << 24) * 2.0 - 1.0;
        };
        const double most = reference.capacity();
        auto agree = [&](int pushed) {
            std::vector<double> delays = {0.0, 0.25, 0.5,  0.999,      1.0,        1.5,
                                          2.0, 2.75, most, most - 0.5, most + 3.0, -1.0};
            for (int k = -3; k <= 3; ++k)
                for (double f : {0.0, 0.3, 0.7}) delays.push_back(pushed + k + f);
            for (double d : delays) {
                if (d > most + 3.0) continue;
                CAPTURE(d);
                const double a = line.read(d), b = reference.read(d);
                CHECK(std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b));
            }
        };
        for (int round = 0; round < 3; ++round) {
            const int fill = round == 0 ? 7 : longest + 40;
            for (int i = 0; i < fill; ++i) {
                const double x = next();
                line.push(x);
                reference.push(x);
                agree(i + 1 + (round == 0 ? 0 : 1 << 20));
            }
            line.clear();
            reference.clear();
            for (int i = 0; i < longest + 12; ++i) {
                const double x = next();
                line.push(x);
                reference.push(x);
                agree(i + 1);
            }
        }
    }
}

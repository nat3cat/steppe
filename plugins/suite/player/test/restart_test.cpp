// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Every stock script, stopped and started again: whatever it played before and
// whatever rate it ran at, it then plays what a new instance does. As the
// player runs it, compiled to machine code, and in the interpreter;
// clap-reset-check asks the same of the plug-ins, which are the scripts
// compiled as C++.
//
//   player-restart-tests <script.cpp>...
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "Processor.h"
#include "core/Engine.h"
#include "dsp/AudioFile.h"
#include "supple/base/rt.h"
#include "supple/script_compiler.h"
#include "supple/script_program.h"

using namespace supple;
using Engine = BasicEngine<suite::ScriptProcessor>;

namespace {

constexpr int kBlock = 256;

// Keys struck and let go, with the pedal still down and the wheel still bent
// as the render ends.
struct Playing {
    bool instrument = false;
    int block = 0, at = 0;
    bool next(EngineEvent& e) {
        const auto note = [&](int key, NoteEvent::Type type) {
            e = EngineEvent{};
            e.type = EngineEvent::Type::Note;
            e.note.key = static_cast<int16_t>(key);
            e.note.type = type;
            e.note.velocity = 0.8;
            return true;
        };
        const auto midi = [&](uint8_t status, uint8_t one, uint8_t two) {
            e = EngineEvent{};
            e.type = EngineEvent::Type::Midi;
            e.midi.data[0] = status;
            e.midi.data[1] = one;
            e.midi.data[2] = two;
            return true;
        };
        if (!instrument) return false;
        const int k = at++;
        if (block == 0 && k < 2) return note(k ? 38 : 60, NoteEvent::Type::On);
        if (block == 3 && k < 2) return note(k ? 38 : 60, NoteEvent::Type::Off);
        if (block == 4 && k < 1) return note(64, NoteEvent::Type::On);
        if (block == 5 && k < 2) return k ? midi(0xE0, 0, 96) : midi(0xB0, 64, 127);
        if (block == 6 && k < 1) return note(64, NoteEvent::Type::Off);
        return false;
    }
};

// A second of a fading tone, for the samplers: their own sounds are the
// plug-ins', not the scripts'.
std::string writeTone() {
    dsp::AudioData a;
    a.sampleRate = 48000.0;
    a.channel.assign(1, std::vector<float>(48000));
    for (size_t n = 0; n < 48000; ++n)
        a.channel[0][n] = static_cast<float>(std::sin(0.05 * static_cast<double>(n)) *
                                             std::exp(-static_cast<double>(n % 6000) / 3000.0));
    const auto folder = std::filesystem::temp_directory_path() / "supple-player-restart";
    std::filesystem::create_directories(folder);
    const std::string path = (folder / (std::to_string(std::random_device{}()) + ".wav")).string();
    return dsp::saveWavFile(path, a) ? path : std::string();
}

std::unique_ptr<Engine> made(const DefinitionPtr& script, const std::string& tone) {
    auto engine = std::make_unique<Engine>(script);
    const auto& definition = static_cast<const suite::ScriptDefinition&>(*script);
    for (const auto& file : definition.code()->files())
        engine->setProperty(static_cast<size_t>(script->properties().indexOf(file.id)), tone);
    return engine;
}

std::vector<double> play(Engine& engine, double rate) {
    const bool effect = engine.definition()->info().audioInput();
    engine.activate(rate, kBlock, effect ? 2 : 0, 2);
    std::vector<double> out;
    uint32_t seed = 1;
    for (int b = 0; b < 8; ++b) {
        std::vector<double> l(kBlock), r(kBlock);
        for (int i = 0; effect && i < kBlock; ++i) {
            seed = seed * 1664525u + 1013904223u;
            l[static_cast<size_t>(i)] = 0.5 * ((seed >> 9) / 8388608.0 - 1.0);
            r[static_cast<size_t>(i)] = 0.7 * l[static_cast<size_t>(i)];
        }
        double* io[] = {l.data(), r.data()};
        Playing notes{!effect, b};
        engine.process(effect ? io : nullptr, io, kBlock, notes);
        out.insert(out.end(), l.begin(), l.end());
        out.insert(out.end(), r.begin(), r.end());
    }
    engine.deactivate();
    return out;
}

bool check(const char* file, bool interpret, const std::string& tone) {
    std::ifstream in(file);
    std::stringstream text;
    text << in.rdbuf();
    auto compiled = scriptc::compile(text.str(), {.interpret = interpret});
    if (!compiled.program) {
        std::printf("FAILED %s: %s\n", file, scriptc::toText(compiled.diagnostics).c_str());
        return false;
    }
    const auto script = suite::makeScriptDefinition(std::move(compiled.program));
    if (!script) {
        std::printf("FAILED %s: not a plug-in\n", file);
        return false;
    }
    // The interpreter is a diagnostic, and allocates in process().
    std::optional<rt::ScopedRtsanDisabler> allocates;
    if (interpret) allocates.emplace();
    const auto fresh = [&](double rate) { return play(*made(script, tone), rate); };
    const std::vector<double> at48 = fresh(48000.0), at44 = fresh(44100.0);
    bool ok = std::any_of(at48.begin(), at48.end(), [](double x) { return x != 0.0; });
    if (!ok) std::printf("FAILED %s: silent\n", file);
    const auto engine = made(script, tone);
    int activation = 0;
    for (double rate : {48000.0, 48000.0, 48000.0, 44100.0, 44100.0, 48000.0}) {
        ++activation;
        const std::vector<double>& want = rate == 48000.0 ? at48 : at44;
        const std::vector<double> got = play(*engine, rate);
        const auto at = std::mismatch(got.begin(), got.end(), want.begin()).first - got.begin();
        if (got == want) continue;
        ok = false;
        std::printf("FAILED %s: activation %d, at %g Hz, differs from a new instance's at %d\n",
                    file, activation, rate, static_cast<int>(at));
    }
    if (ok)
        std::printf("ok %s, %s\n", script->info().name.c_str(),
                    interpret ? "interpreted" : "machine code");
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string tone = writeTone();
    int failed = argc < 2 || tone.empty();
    for (int k = 1; k < argc; ++k)
        for (bool interpret : {false, true}) failed += !check(argv[k], interpret, tone);
    std::error_code ignored;
    std::filesystem::remove(tone, ignored);
    return failed ? 1 : 0;
}

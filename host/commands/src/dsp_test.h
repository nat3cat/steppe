// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What dsp.test takes and gives (dsp_test_command.cpp describes each field), and the test itself:
// the same in the engine and the sandbox, on the sandbox's offline renderer.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "supple/commands/dsp.h"
#include "supple/json/json.h"
#include "test_signals.h"

namespace supple::dsp_commands::test {

struct AutomationEvent {
    std::string param;
    double atS = 0.0;
    json::Value value;
};
struct SidechainArgs {
    Signal signal = Signal::Sine;
    double levelDb = -6.0, frequencyHz = 100.0;
    std::optional<double> startS, lengthS;
};
struct Note {
    int key = 60;
    double velocity = 0.8, startS = 0.0, lengthS = 0.0;
};
struct TestArgs {
    std::optional<std::string> plugin, script, audioFile, sidechainFile;
    std::optional<json::Value> patch;
    std::optional<std::vector<Signal>> signals;
    std::optional<std::vector<AutomationEvent>> automation;
    std::optional<SidechainArgs> sidechain;
    std::optional<std::vector<Note>> notes;
    double levelDb = -12.0;
    double frequencyHz = 1000.0;
    double seconds = 1.0;
    std::optional<double> sampleRate;
    bool save = false;
    int tracePoints = 100;
};
struct ResponsePoint {
    double hz = 0.0, db = 0.0;
};
struct AutomationResult {
    double maxStep = 0.0, baselineMaxStep = 0.0, excessStep = 0.0;
};
struct SidechainResult {
    double rmsDbfs = -200.0, referenceRmsDbfs = -200.0;
    json::Value gainChangeDb;  // null when either measurement is below -120 dBFS
};
// One name a script traced: per interval, the last value given and the least
// and greatest, null where it gave none.
struct TraceResult {
    std::string name;
    json::Value last, low, high;
    std::int64_t nonFinite = 0;
};
struct SignalResult {
    std::string signal;
    double peakDbfs = -200.0, rmsDbfs = -200.0, dc = 0.0;
    std::int64_t clipped = 0, denormals = 0;
    std::optional<double> gainDb, thdPercent;
    std::optional<std::vector<ResponsePoint>> response;
    std::optional<double> pitchHz, releaseMs;
    std::optional<std::string> path;
    std::optional<AutomationResult> automation;
    std::optional<SidechainResult> sidechain;
    std::optional<json::Value> meters;  // read-only parameters by key, physical
    std::optional<double> traceIntervalS;
    std::optional<std::vector<TraceResult>> traces;
};
struct TestResult {
    std::string plugin;
    double sampleRate = 0.0;
    std::int64_t latency = 0;
    std::vector<SignalResult> signals;
    double cpuPercent = 0.0;
    std::vector<std::string> problems;
    std::vector<std::string> log;
};

Result<TestResult> runTest(const Host& host, const TestArgs& args);

}  // namespace supple::dsp_commands::test

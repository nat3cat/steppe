// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What the plug-in checkers share: finding the plug-ins a command line names,
// something for them to play, and a render of it through the real host library,
// block by block.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "supple/host/instance.h"
#include "supple/host/scan.h"

namespace supple::tool {

inline constexpr double kSampleRate = 48000.0;

// --- a check's report --------------------------------------------------------

// Prints "ok" or "FAIL" and `what`, and counts the failures.
void check(bool ok, const std::string& what);

// For `<tool> <plugin.clap> [plugin-id]`: tests each plug-in of the file, or
// the one named. Returns the exit code: 0 passed, 1 failed, 2 not run.
int checkPlugins(const std::string& tool, const std::vector<std::string>& arguments,
                 const std::function<void(const host::PluginInfo&)>& test);

// The plug-in of that id; says why and returns nothing when there is none.
std::optional<host::PluginInfo> findPlugin(const std::string& path, const std::string& id);

// --- what it plays -----------------------------------------------------------

struct Timed {
    std::int64_t frame = 0;
    host::Event event;
};
// By frame; events of one frame stay in their order.
void sortEvents(std::vector<Timed>& events);

host::Event note(bool on, int key, int id, double velocity = 0.8);
// Whether only notes make it sound: an instrument, or no audio input.
bool wantsNotes(const host::PluginInfo& info, const host::Instance& instance);
// Overlapping notes at seeded places.
std::vector<Timed> scatteredNotes(std::int64_t frames, int count);

// The parameters a host may set, or the automatable ones among them.
std::vector<host::ParamInfo> writableParams(host::Instance& instance, bool automatable);
// A value in the parameter's range, on a step where it has steps.
double randomValue(const host::ParamInfo& param, std::mt19937& rng);
// The parameters jumping to seeded values at seeded frames.
std::vector<Timed> automation(const std::vector<host::ParamInfo>& params, std::int64_t frames,
                              int count);

// A 220 Hz tone under seeded noise. The last quarter is 40 dB down, for a gate
// or an expander to act on, and right is not left, so a stereo tool does not
// see mono.
struct Stimulus {
    std::vector<float> left, right;
    explicit Stimulus(std::int64_t frames, double sampleRate = kSampleRate);
    std::int64_t frames() const { return static_cast<std::int64_t>(left.size()); }
};

// --- a render ----------------------------------------------------------------

// What came out: the main output's channels, then those of the extra outputs.
struct Capture {
    std::vector<std::vector<float>> channels;
    bool ok = false;  // every call processed

    double peak() const;
    std::int64_t nonFinite() const;
    // The first frame where the two differ in any bit; -1 when they do not.
    std::int64_t firstDifference(const Capture& other) const;
};

// Plays the stimulus through an active instance, in blocks cycling through
// `blocks`, each event at its frame (`events` are sorted). `timed` hears how
// long each process() took, in milliseconds. An active sidechain receives
// the stimulus with left and right swapped.
Capture render(host::Instance& instance, const Stimulus& stimulus, const std::vector<Timed>& events,
               const std::vector<std::uint32_t>& blocks,
               const std::function<void(double)>& timed = {});

}  // namespace supple::tool

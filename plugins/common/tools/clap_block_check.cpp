// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// clap-block-check <plugin.clap> [plugin-id]
//
// The engine's real-time output is bit-identical to its offline render only
// for plugins whose output does not depend on the host's block size
// (docs/specs/engine.md, docs/specs/effects.md §1.7): the device decides the
// block, and the engine splits blocks at its own boundaries too. A plugin
// that works out something once per process() call (an LFO stepped per
// block, a smoother advanced per call, coefficients from the block's length)
// breaks that.
//
// This renders two seconds of a stimulus with every writable, automatable
// parameter jumping to seeded random values at seeded frames, delivered as
// sample-accurate events, once in blocks of 4096 and once in blocks cycling
// through 1, 7, 64, 513, 2 and 1000 frames, and requires the two outputs to be
// bit-identical. An instrument (or anything with no audio input) is given
// notes as well. Every stock plugin registers this as plugin.<id>.blocks.
// Exit 0 = every plugin in the file passed.
#include <cstdio>

#include "clap_tool.h"

using namespace supple;

namespace {

constexpr std::int64_t kFrames = 96000;  // two seconds
constexpr std::uint32_t kLongest = 4096;

void testPlugin(const host::PluginInfo& info) {
    auto a = host::Instance::create(info, {});
    auto b = host::Instance::create(info, {});
    if (!a || !b || !(*a)->activate(tool::kSampleRate, 1, kLongest).ok() ||
        !(*b)->activate(tool::kSampleRate, 1, kLongest).ok()) {
        tool::check(false, "create and activate");
        return;
    }
    const tool::Stimulus stimulus(kFrames);
    const auto params = tool::writableParams(**a, true);
    auto events = tool::automation(params, kFrames, 400);
    if (tool::wantsNotes(info, **a)) {
        const auto notes = tool::scatteredNotes(kFrames, 24);
        events.insert(events.end(), notes.begin(), notes.end());
        tool::sortEvents(events);
    }
    const auto whole = tool::render(**a, stimulus, events, {kLongest});
    const auto split = tool::render(**b, stimulus, events, {1, 7, 64, 513, 2, 1000});

    char detail[256];
    std::snprintf(detail, sizeof(detail), "%zu parameters, %zu events, peak %.9g", params.size(),
                  events.size(), whole.peak());
    const std::string what =
        std::string("output is independent of the host's block size under automation: ") + detail;
    const auto differing = whole.firstDifference(split);
    std::string problem;
    if (!whole.ok || !split.ok)
        problem = "a render reported a processing error";
    else if (whole.nonFinite() || split.nonFinite())
        problem = "the output is not finite";
    else if (whole.peak() <= 0.0)
        problem = "the render is silent, so the comparison proves nothing";
    else if (differing >= 0)
        problem = "the renders differ from sample " + std::to_string(differing);
    tool::check(problem.empty(), problem.empty() ? what : what + "; " + problem);
}

}  // namespace

int main(int argc, char** argv) {
    return tool::checkPlugins("clap-block-check", {argv + 1, argv + argc}, testPlugin);
}

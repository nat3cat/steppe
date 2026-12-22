// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// buffer.render: one note of a signal as data
// (docs/specs/music-buffers.md#render-a-note-into-a-buffer).
#include "buffer.h"

#include <cmath>
#include <utility>

namespace supple::music::detail {
namespace {
constexpr const char* kRenderExample =
    "use buffer.render(signal, seconds [, {key='A4', velocity=1, pressure=0, offset=0, "
    "gate=seconds}])";

// The voice reachable from `root`, without leaving it in the plan: a
// capture is data, and the score keeps the voices its events play.
// Rendering the same signal again charges no further expansion, but its
// lowering counts as work once the lowered nodes pass the expansion limit.
Voice captureVoice(lua_State* L, int root) {
    auto& b = builder(L);
    if (const auto it = b.compiled.find(root); it != b.compiled.end())
        return b.plan.voices[static_cast<std::size_t>(it->second)];
    return std::move(b.lower(L, root).voice);
}
}  // namespace

// buffer.render(signal, seconds [, options]): one note of `signal` from its
// onset, sample for sample what the player computes for a scored note at
// frame 0, before the end taper, gain, pan, master and effects. Returns one
// buffer, or left and right buffers for a stereo signal, at the score's rate.
int renderBuffer(lua_State* L) {
    arity(L, 2, 3, kRenderExample);
    auto& b = builder(L);
    const double rate = b.plan.score.sampleRate;
    const double seconds = range(L, 2, 0, 86400, "seconds must be greater than 0");
    const auto frames = time::samplesAt(seconds, rate);
    if (frames < 1) argumentError(L, 2, "seconds must cover at least one sample");
    if (frames > kMaxFrames)
        return bufferError(L, "music.limit", "a rendered buffer holds at most 12000000 frames",
                           "render a shorter note, or render sections and join them");
    if (!lua_isnoneornil(L, 3) && !lua_istable(L, 3))
        argumentError(L, 3, "expected an options table, e.g. {key='C4', velocity=.8}");
    const bool named = options(L, 3, {"key", "velocity", "pressure", "offset", "gate"},
                               "render options are key, velocity, pressure, offset and gate");
    const auto supplied = [&](int slot) { return named && !lua_isnoneornil(L, slot); };
    const double semitones = supplied(3) ? tunedPitch(L, 3) : 69.;
    const int key = static_cast<int>(std::round(semitones));
    Event event{0, 0, key, 1, 0, 1, line(L), {}, 0, frames};
    event.cents = (semitones - key) * 100;
    if (supplied(4)) event.velocity = range(L, 4, 0, 1, "velocity must be 0..1");
    if (supplied(5)) event.pressure = range(L, 5, 0, 1, "pressure must be 0..1");
    if (supplied(6)) event.offset = range(L, 6, 0, 86400, "offset must be 0..86400 seconds");
    std::int64_t gate = frames;
    if (supplied(7))
        gate = time::samplesAt(range(L, 7, 0, 86400, "gate must be 0..86400 seconds"), rate);
    const int root = signal(L, 1);
    const Voice voice = captureVoice(L, root);
    if (!supplied(3) && !voice.keys.all())
        return bufferError(L, "music.key", "this voice is mapped by key",
                           "give the key to render, e.g. {key='C4'}");
    if (!voice.keys.test(static_cast<std::size_t>(key)))
        return bufferError(L, "music.key",
                           "MIDI key " + std::to_string(key) + " is not in this voice's by_key map",
                           "choose one of the mapped keys or give by_key a fallback");
    if (event.offset != 0 && !voice.usesOffset)
        return bufferError(L, "music.offset", "the voice does not use offset",
                           "try sample(offset + t)");
    const bool stereo = voice.nodes.back().op == Op::Stereo;
    // Delays are checked before anything is allocated for them.
    const auto layout = delayLayout(b.plan, voice);
    if (!layout.empty())
        if (auto ok = checkDelayLayout(layout); !ok)
            return bufferError(L, ok.error().code.c_str(), ok.error().message,
                               ok.error().hint.c_str());
    const double result = (stereo ? 2. : 1.) * static_cast<double>(frames) * sizeof(double);
    admitBuffer(L, static_cast<double>(frames) * static_cast<double>(voice.work),
                result + static_cast<double>(noteScratchBytes(b.plan, voice)));

    std::shared_ptr<BufferData> left, right;
    Status status;
    bool exhausted = false;
    try {
        left = newBuffer(L, static_cast<std::size_t>(frames), rate);
        if (stereo) right = newBuffer(L, static_cast<std::size_t>(frames), rate);
        status = captureNote(b.plan, event, voice, gate, left->values.data(),
                             right ? right->values.data() : nullptr, b.cancelled);
    } catch (const std::bad_alloc&) {
        exhausted = true;
    }
    if (exhausted)
        return bufferError(L, "music.memory", "out of memory while rendering a signal",
                           "render a shorter note");
    if (!status) {
        const auto& e = status.error();
        auto message = e.message;
        if (e.loc && e.loc->line != event.line)
            message += " (signal made on line " + std::to_string(e.loc->line) + ")";
        return bufferError(L, e.code.c_str(), message, e.hint.c_str());
    }
    pushBuffer(L, std::move(left), "buffer.render");
    if (!stereo) return 1;
    pushBuffer(L, std::move(right), "buffer.render");
    return 2;
}

}  // namespace supple::music::detail

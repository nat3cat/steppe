// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugin_module.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "plan_process.h"

namespace supple::engine::detail {

void PluginModule::process(const rack::HostContext& ctx) SUPPLE_RT {
    rack::Instance& in = *ctx.instance;
    script::Output& outL = in.outputMember(0);
    script::Output& outR = in.outputMember(1);
    outL.setChannels(1);
    outR.setChannels(1);
    auto clearOutput = [&] {
        for (int i = 0; i < ctx.frames; ++i) {
            outL[0][i] = 0.0;
            outR[0][i] = 0.0;
        }
    };
    if (!binding || binding->stage < 0 || !plan || !node || failed) {
        clearOutput();
        return;
    }
    Stage& st = node->rackStages[static_cast<std::size_t>(binding->stage)];
    Stereo& io = binding->io;
    const script::Input& l = in.inputMember(0);
    const script::Input& r = in.inputMember(1);
    const script::Input& pitch = in.inputMember(2);
    const script::Input& gate = in.inputMember(3);
    const script::Input& velocity = in.inputMember(4);
    // Audio: each input's channels summed; R is L while nothing is connected.
    for (int i = 0; i < ctx.frames; ++i) {
        double a = 0, b = 0;
        for (int c = 0; c < l.channels(); ++c) a += l[c][i];
        if (r.connected())
            for (int c = 0; c < r.channels(); ++c) b += r[c][i];
        else
            b = a;
        io.l[static_cast<std::size_t>(i)] = static_cast<float>(a);
        io.r[static_cast<std::size_t>(i)] = static_cast<float>(b);
    }
    const auto frames = static_cast<std::uint32_t>(ctx.frames);
    auto writeOutput = [&] {
        for (int i = 0; i < ctx.frames; ++i) {
            outL[0][i] = static_cast<double>(io.l[static_cast<std::size_t>(i)]);
            outR[0][i] = static_cast<double>(io.r[static_cast<std::size_t>(i)]);
        }
    };
    // What the plug-in heard from us is gone (it faulted, or the render
    // failed): nothing is held, and whatever plug-in comes next hears it all.
    const auto forget = [&] {
        voices_ = {};
        sentCount_ = 0;
        heard_ = nullptr;
        heardResets_ = 0;
    };
    const auto quarantined = [&] {
        return st.instance && st.instance->processFault() != host::Instance::ProcessFault::None;
    };
    // The module and its hosted plug-in have separate ownership handoffs.
    // While the plug-in is unavailable, keep our gate/modulation history:
    // runStage's compensated bypass has delivered none of those events.
    if (!st.instance || (self && st.instance->owner() != self) || !st.instance->processing() ||
        quarantined()) {
        if (quarantined()) {
            forget();
        } else {
            // Observe edges without treating them as delivered. A fall/rise
            // during absence must release the old key and start the new one on
            // return, even when the gate is high at both ends of the handoff.
            for (int c = 0; c < rack::kChannels; ++c) {
                Voice& v = voices_[static_cast<std::size_t>(c)];
                if (c >= gate.channels()) {
                    v.pending |= v.high;
                    v.high = false;
                    continue;
                }
                for (int i = 0; i < ctx.frames; ++i) {
                    const double g = gate[c][i];
                    if ((!v.high && g >= .5) || (v.high && g < .25)) {
                        v.high = !v.high;
                        v.pending = true;
                    }
                }
            }
        }
        st.blockEvents.clear();
        runModuleStage(*plan, st, io, frames, *transport, pos + ctx.offset, self,
                       &node->midiSortScratch);
        writeOutput();
        return;
    }
    // A plug-in replaced or reset (a seek) has forgotten our notes and
    // modulation: held gates play again, modulation is sent again. (A
    // bypassed stage still takes its events.)
    const std::uint32_t resets = st.instance ? st.instance->resets() : 0;
    const bool knob = in.param(kPerVoiceParam) >= 0.5;
    const bool onGrid = ((ctx.position % rack::kGrid) + rack::kGrid) % rack::kGrid == 0;
    if (st.instance != heard_ || resets != heardResets_) {
        voices_ = {};
        sentCount_ = 0;
        heard_ = st.instance;
        heardResets_ = resets;
        perVoice_ = knob;  // the plug-in holds nothing of ours: any mode is safe
    }
    // A per_voice switch waits for a grid point with no key held: a held
    // note keeps the addressing it was struck with (its pressure, tuning and
    // amounts by note id, or by key and the global amount), and the global
    // pass below sends or withdraws the per-note parameters' global amounts
    // at that same grid point, before the next strike can double or miss one.
    if (onGrid && knob != perVoice_) {
        bool held = false;
        for (const Voice& v : voices_) held |= v.key >= 0;
        if (!held) perVoice_ = knob;
    }
    const bool perVoice = perVoice_;
    // Notes: a voice's gate rising plays its pitch; falling (below 0.25) ends it.
    // Per voice (music-racks.md#play-a-voice-note-by-note), each note has its own id and hears its
    // tuning, pressure and per-note amounts: at each grid point first, for
    // the notes then sounding, then at each note-on, from that frame.
    st.blockEvents.clear();
    const script::Input& pressure = in.inputMember(5);
    const int voices = std::min(gate.channels(), rack::kChannels);
    if (onGrid)
        for (int c = 0; c < voices; ++c) {
            Voice& v = voices_[static_cast<std::size_t>(c)];
            if (v.key >= 0 && !v.pending) sendVoice(v, c, 0, 0, perVoice, in, pitch, pressure, st);
        }
    for (int c = 0; c < voices; ++c) {
        Voice& v = voices_[static_cast<std::size_t>(c)];
        for (int i = 0; i < ctx.frames; ++i) {
            const double g = gate[c][i];
            const bool rise = !v.high && g >= 0.5, fall = v.high && g < 0.25;
            if (!rise && !fall && !v.pending) continue;
            if (st.blockEvents.size() + 2 > st.blockEvents.capacity()) break;
            v.high = rise || (v.high && !fall);
            v.pending = false;
            if (v.key >= 0) {
                host::Event off;
                off.kind = host::Event::Kind::NoteOff;
                off.time = static_cast<std::uint32_t>(i);
                off.key = static_cast<std::int16_t>(v.key);
                off.noteId = v.noteId;
                off.velocity = 0;
                st.blockEvents.push_back(off);
                v.key = -1;
            }
            // A new note starts neutral: no tuning, pressure or amounts.
            v.noteId = -1;
            v.tuning = v.pressure = 0;
            v.pressed = false;
            v.amountCount = 0;
            if (v.high) {
                host::Event on;
                on.kind = host::Event::Kind::NoteOn;
                on.time = static_cast<std::uint32_t>(i);
                on.key = static_cast<std::int16_t>(rack::host::noteKey(pitch[c][i]));
                on.velocity = std::clamp(velocity[c][i], 0.0, 1.0);
                if (perVoice) {
                    on.noteId = nextNoteId_;
                    nextNoteId_ = (nextNoteId_ + 1) % kPluginNoteIds;
                }
                st.blockEvents.push_back(on);
                v.key = on.key;
                v.noteId = on.noteId;
                sendVoice(v, c, on.time, i, perVoice, in, pitch, pressure, st);
            }
        }
    }
    // A gate cable gone: its notes end.
    for (int c = voices; c < rack::kChannels; ++c) {
        Voice& v = voices_[static_cast<std::size_t>(c)];
        v.high = false;
        if (v.key < 0 || st.blockEvents.size() + 1 > st.blockEvents.capacity()) continue;
        host::Event off;
        off.kind = host::Event::Kind::NoteOff;
        off.key = static_cast<std::int16_t>(v.key);
        off.noteId = v.noteId;
        off.velocity = 0;
        st.blockEvents.push_back(off);
        v.key = -1;
        v.noteId = -1;
        v.pending = false;
    }
    // Modulation: each parameter's cables summed at each point of the rack's
    // grid (where a call starts on one: the same frames whatever the host's
    // block size), as CLAP param_mod; a parameter whose cables went goes back
    // to 0.
    // Per voice, a parameter each voice takes for itself is not sent for
    // the plug-in as well.
    std::array<Sent, kPluginMods> now{};
    int count = 0;
    for (int k = 0; onGrid && k < binding->modCount; ++k) {
        const PluginMod& m = binding->mods[static_cast<std::size_t>(k)];
        if (perVoice && m.perNote) continue;
        const double amount = in.paramMember(m.slot).at(0, 0) * m.scale;
        int j = 0;
        while (j < count && now[static_cast<std::size_t>(j)].param != m.param) ++j;
        if (j == count) now[static_cast<std::size_t>(count++)] = {m.param, 0.0};
        now[static_cast<std::size_t>(j)].amount += amount;
    }
    auto modEvent = [&](std::uint32_t param, double amount) {
        if (st.blockEvents.size() >= st.blockEvents.capacity()) return false;
        host::Event e;
        e.kind = host::Event::Kind::ParamMod;
        e.time = 0;
        e.paramId = param;
        e.value = amount;
        st.blockEvents.push_back(e);
        return true;
    };
    for (int k = 0; onGrid && k < sentCount_;) {
        const Sent& old = sent_[static_cast<std::size_t>(k)];
        bool kept = false;
        for (int j = 0; j < count; ++j) kept |= now[static_cast<std::size_t>(j)].param == old.param;
        if (kept || !modEvent(old.param, 0.0)) {
            ++k;
            continue;
        }
        sent_[static_cast<std::size_t>(k)] = sent_[static_cast<std::size_t>(--sentCount_)];
    }
    for (int j = 0; j < count; ++j) {
        const Sent& want = now[static_cast<std::size_t>(j)];
        int k = 0;
        while (k < sentCount_ && sent_[static_cast<std::size_t>(k)].param != want.param) ++k;
        if (k < sentCount_ && sent_[static_cast<std::size_t>(k)].amount == want.amount) continue;
        if (!modEvent(want.param, want.amount)) continue;
        if (k == sentCount_) {
            if (sentCount_ == kPluginMods) continue;
            ++sentCount_;
        }
        sent_[static_cast<std::size_t>(k)] = want;
    }
    if (!runModuleStage(*plan, st, io, frames, *transport, pos + ctx.offset, self,
                        &node->midiSortScratch)) {
        failed = true;
        forget();
        clearOutput();
        return;
    }
    // Faulted in this block. A late block's events reach the plug-in with its
    // next; one fed invalid audio was reset (resets() moves: the next block
    // starts over). A skipped block delivered nothing: each modulation amount
    // is sent again (and still ended once its cables go).
    if (quarantined())
        forget();
    else if (!st.processed && !st.blockEvents.empty()) {
        constexpr double unsent = std::numeric_limits<double>::quiet_NaN();
        for (int k = 0; k < sentCount_; ++k) sent_[static_cast<std::size_t>(k)].amount = unsent;
        for (Voice& v : voices_) {
            v.tuning = unsent;
            if (v.pressed) v.pressure = unsent;
            for (int k = 0; k < v.amountCount; ++k)
                v.amounts[static_cast<std::size_t>(k)].amount = unsent;
        }
    }
    writeOutput();
}

void PluginModule::sendVoice(Voice& v, int c, std::uint32_t time, int frame, bool perVoice,
                             const rack::Instance& in, const script::Input& pitch,
                             const script::Input& pressure, Stage& st) SUPPLE_RT {
    // Room kept for every voice's note-off and note-on: an expression or an
    // amount never crowds out a note.
    const std::size_t room = 2 * static_cast<std::size_t>(rack::kChannels) + 1;
    auto push = [&](host::Event::Kind kind, std::uint32_t id, double value) {
        if (st.blockEvents.size() + room > st.blockEvents.capacity()) return false;
        host::Event e;
        e.kind = kind;
        e.time = time;
        e.port = 0;
        e.channel = 0;
        e.key = static_cast<std::int16_t>(v.key);
        e.noteId = perVoice ? v.noteId : -1;
        e.paramId = id;
        e.value = value;
        st.blockEvents.push_back(e);
        return true;
    };
    using Kind = host::Event::Kind;
    // Unconnected, the voice is pressed by nothing: a note never pressed is
    // sent nothing, one whose cable went is sent 0 once.
    const double targetPressure =
        pressure.connected() ? std::clamp(pressure[c][frame], 0.0, 1.0) : 0.0;
    if (targetPressure != v.pressure &&
        push(Kind::NoteExpression, CLAP_NOTE_EXPRESSION_PRESSURE, targetPressure)) {
        v.pressure = targetPressure;
        v.pressed = true;
    }
    if (!perVoice || v.noteId < 0) return;
    // The pitch past the key it struck, in semitones (CLAP's tuning range).
    const double tuning = std::clamp(60.0 + 12.0 * pitch[c][frame] - v.key, -120.0, 120.0);
    if (tuning != v.tuning && push(Kind::NoteExpression, CLAP_NOTE_EXPRESSION_TUNING, tuning))
        v.tuning = tuning;
    if (!binding) return;
    // Each per-note parameter: the sum of its cables' channel c.
    std::array<Voice::Amount, kPluginMods> now{};
    int count = 0;
    for (int k = 0; k < binding->modCount; ++k) {
        const PluginMod& m = binding->mods[static_cast<std::size_t>(k)];
        if (!m.perNote) continue;
        const double amount = in.paramMember(m.slot).at(frame, c) * m.scale;
        int j = 0;
        while (j < count && now[static_cast<std::size_t>(j)].param != m.param) ++j;
        if (j == count) now[static_cast<std::size_t>(count++)] = {m.param, 0.0};
        now[static_cast<std::size_t>(j)].amount += amount;
    }
    // A parameter whose cables went goes back to 0 for this voice.
    for (int k = 0; k < v.amountCount;) {
        const Voice::Amount& old = v.amounts[static_cast<std::size_t>(k)];
        bool kept = false;
        for (int j = 0; j < count; ++j) kept |= now[static_cast<std::size_t>(j)].param == old.param;
        if (kept || !push(Kind::ParamMod, old.param, 0.0)) {
            ++k;
            continue;
        }
        v.amounts[static_cast<std::size_t>(k)] =
            v.amounts[static_cast<std::size_t>(--v.amountCount)];
    }
    for (int j = 0; j < count; ++j) {
        const Voice::Amount& want = now[static_cast<std::size_t>(j)];
        int k = 0;
        while (k < v.amountCount && v.amounts[static_cast<std::size_t>(k)].param != want.param) ++k;
        // A new note starts at 0: nothing to send for a 0.
        const double heard =
            k < v.amountCount ? v.amounts[static_cast<std::size_t>(k)].amount : 0.0;
        if (heard == want.amount) continue;
        if (k == v.amountCount && v.amountCount == kPluginMods) continue;
        if (!push(Kind::ParamMod, want.param, want.amount)) continue;
        if (k == v.amountCount) ++v.amountCount;
        v.amounts[static_cast<std::size_t>(k)] = want;
    }
}

}  // namespace supple::engine::detail

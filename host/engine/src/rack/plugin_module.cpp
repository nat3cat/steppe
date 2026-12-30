// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/plugin_module.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "playback/plan_process.h"
#include "playback/plan_stage_run.h"

namespace supple::engine::detail {

namespace {

// Room kept for every voice's note-off and note-on: an expression or an amount never crowds out a
// note.
constexpr std::size_t kNoteRoom = 2 * std::size_t{rack::kChannels} + 1;
static_assert(kPluginCables + 2 * std::size_t{rack::kChannels} + kNoteRoom <
                  std::size_t{host::Instance::kBridgeBlockEvents},
              "every cable's amount crosses a bridge at one grid point, with every voice's notes, "
              "tuning and pressure");

// Whether `more` events still fit, with `kept` after them. What a bridge carries bounds every
// plug-in alike, so that one sounds the same in its own process.
bool fits(const std::vector<host::Event>& events, std::size_t more, std::size_t kept) SUPPLE_RT {
    const std::size_t most =
        std::min<std::size_t>(events.capacity(), host::Instance::kBridgeBlockEvents);
    return events.size() + more + kept <= most;
}

bool quarantined(const Stage& stage) SUPPLE_RT {
    return stage.instance && stage.instance->processFault() != host::Instance::ProcessFault::None;
}

// A pair of inputs, each one's channels summed; R is L while nothing is connected to it.
void readPair(const script::Input& left, const script::Input& right, Stereo& to,
              int frames) SUPPLE_RT {
    for (int i = 0; i < frames; ++i) {
        double l = 0, r = 0;
        for (int c = 0; c < left.channels(); ++c) l += left[c][i];
        if (right.connected())
            for (int c = 0; c < right.channels(); ++c) r += right[c][i];
        else
            r = l;
        to.l[static_cast<std::size_t>(i)] = static_cast<float>(l);
        to.r[static_cast<std::size_t>(i)] = static_cast<float>(r);
    }
}

// An input's channels, each apart, silent past what its cable carries.
void readEach(const script::Input& from, std::vector<std::vector<float>>& to,
              int frames) SUPPLE_RT {
    for (std::size_t k = 0; k < to.size(); ++k) {
        const int c = static_cast<int>(k);
        const bool there = from.connected() && c < from.channels();
        for (int i = 0; i < frames; ++i)
            to[k][static_cast<std::size_t>(i)] = there ? static_cast<float>(from[c][i]) : 0.0f;
    }
}

}  // namespace

// --- what was sent -------------------------------------------------------------------------

ModMemory::ModMemory(std::shared_ptr<const ModTargets> targets)
    : targets_(std::move(targets)), voices_(targets_->voices ? rack::kChannels : 0) {
    const std::size_t count = targets_->ids.size();
    sent_.assign(count * at(voices_ + 1), kUntold);
    wanted_.assign(count, {});
    listed_.assign(count, 0);
    active_.reserve(count);
}

void ModMemory::want(int target, double amount) SUPPLE_RT {
    Wanted& w = wanted_[at(target)];
    w.amount += amount;
    w.asked = true;
    if (!std::exchange(listed_[at(target)], char{1})) active_.push_back(target);
}

void ModMemory::resend(int whose) SUPPLE_RT {
    if (whose > voices_) return;
    double* const sent = sent_.data() + at(whose) * size();
    for (const int k : active_)
        if (!untold(sent[at(k)])) sent[at(k)] = kUnsent;
}

void ModMemory::clear(int whose) SUPPLE_RT {
    if (whose > voices_) return;
    double* const sent = sent_.data() + at(whose) * size();
    for (const int k : active_) sent[at(k)] = kUntold;
}

void ModMemory::carry(ModMemory& before) SUPPLE_RT {
    if (!before.targets_) return;
    const auto& ids = targets_->ids;
    for (const int k : before.active_) {
        const std::uint32_t id = before.targets_->ids[at(k)];
        const auto now = std::lower_bound(ids.begin(), ids.end(), id);
        if (now == ids.end() || *now != id) continue;
        const auto to = static_cast<std::size_t>(now - ids.begin());
        for (int whose = 0; whose <= std::min(voices_, before.voices_); ++whose)
            sent_[at(whose) * size() + to] = before.sent_[at(whose) * before.size() + at(k)];
        listed_[to] = 1;
        active_.push_back(static_cast<int>(to));
    }
}

void ModMemory::settle() SUPPLE_RT {
    std::size_t kept = 0;
    for (const int k : active_) {
        bool told = false;
        for (int whose = 0; whose <= voices_ && !told; ++whose)
            told = !untold(sent_[at(whose) * size() + at(k)]);
        if (told)
            active_[kept++] = k;
        else
            listed_[at(k)] = 0;
    }
    active_.resize(kept);
}

// --- the module ----------------------------------------------------------------------------

void PluginModule::giveTargets(const host::Instance& plugin, PluginBinding& to) {
    ModTargets now;
    for (const auto& info : plugin.params()) {
        now.ids.push_back(info.id);
        now.voices |= (info.flags & CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID) != 0;
    }
    std::sort(now.ids.begin(), now.ids.end());
    now.ids.erase(std::unique(now.ids.begin(), now.ids.end()), now.ids.end());
    if (!targets_ || *targets_ != now)
        targets_ = std::make_shared<const ModTargets>(std::move(now));
    to.targets = targets_;
    // A plan that never plays takes its memory with it, so the audio thread says what it has.
    if (held_.load(std::memory_order_acquire) != targets_.get())
        to.memory = std::make_unique<ModMemory>(targets_);
}

// The module outlives its plans. What it has told the plug-in goes into the memory of the first one
// whose cables it has none for yet, and that plan frees the old.
void PluginModule::takeMemory() SUPPLE_RT {
    PluginBinding& b = *binding;
    if (b.targets && b.targets != memory_.targets() && b.memory &&
        b.memory->targets() == b.targets) {
        b.memory->carry(memory_);
        std::swap(memory_, *b.memory);
        held_.store(memory_.targets().get(), std::memory_order_release);
    }
    if (std::exchange(memoryFor_, plan->generation) != plan->generation) memory_.settle();
    modulated_ = !b.order.empty() && b.targets == memory_.targets();
}

void PluginModule::process(const rack::HostContext& ctx) SUPPLE_RT {
    rack::Instance& in = *ctx.instance;
    for (int k = 0; k <= kMoreOutput; ++k) in.outputMember(k).setChannels(1);
    if (!binding || binding->stage < 0 || !plan || !node || failed) {
        writeSilence(ctx);
        return;
    }
    const Block b{.ctx = ctx,
                  .stage = node->rackStages[static_cast<std::size_t>(binding->stage)],
                  .left = in.inputMember(0),
                  .right = in.inputMember(1),
                  .pitch = in.inputMember(2),
                  .gate = in.inputMember(3),
                  .velocity = in.inputMember(4),
                  .pressure = in.inputMember(5),
                  .more = in.inputMember(kMoreInput),
                  .keyLeft = in.inputMember(kKeyLeft),
                  .keyRight = in.inputMember(kKeyRight),
                  .moreKey = in.inputMember(kMoreKey),
                  .onGrid = ((ctx.position % rack::kGrid) + rack::kGrid) % rack::kGrid == 0};
    readAudio(b);
    takeMemory();
    b.stage.blockEvents.clear();
    if (!available(b.stage)) {
        // The stage's compensated bypass delivers no events, so the gates are
        // only watched; a faulted plug-in has forgotten what it heard.
        if (quarantined(b.stage))
            forget();
        else
            watchGates(b);
        run(b);
        writeAudio(b);
        return;
    }
    const bool fresh = b.stage.instance != heard_ || b.stage.instance->resets() != heardResets_ ||
                       b.stage.instance->activations() != heardActivations_;
    if (fresh) startOver(b);
    if (b.onGrid) adoptAddressing(b);
    playGates(b);
    if (b.onGrid) sendModulation(b);
    if (b.onGrid || fresh) moveLanes(b);
    if (!run(b)) {
        failed = true;
        forget();
        writeSilence(ctx);
        return;
    }
    settle(b.stage);
    writeAudio(b);
}

void PluginModule::readAudio(const Block& b) SUPPLE_RT {
    readPair(b.left, b.right, binding->io, b.ctx.frames);
    readEach(b.more, binding->more, b.ctx.frames);
    if (!b.stage.keyed) return;
    readPair(b.keyLeft, b.keyRight, b.stage.key, b.ctx.frames);
    readEach(b.moreKey, b.stage.keyMore, b.ctx.frames);
    finishKey(b.stage, static_cast<std::uint32_t>(b.ctx.frames));
}

void PluginModule::writeAudio(const Block& b) SUPPLE_RT {
    const auto frames = static_cast<std::uint32_t>(b.ctx.frames);
    for (std::size_t c = 0; c < binding->steps.size(); ++c)
        binding->steps[c].run(
            c < 2 ? (c == 0 ? binding->io.l : binding->io.r).data() : binding->more[c - 2].data(),
            frames);
    script::Output& l = b.ctx.instance->outputMember(0);
    script::Output& r = b.ctx.instance->outputMember(1);
    script::Output& more = b.ctx.instance->outputMember(kMoreOutput);
    const auto further = static_cast<int>(b.stage.auxOutPin.size());
    more.setChannels(std::max(1, further));
    for (int i = 0; i < b.ctx.frames; ++i) {
        const auto at = static_cast<std::size_t>(i);
        l[0][i] = static_cast<double>(binding->io.l[at]);
        r[0][i] = static_cast<double>(binding->io.r[at]);
        if (further == 0) more[0][i] = 0.0;
        for (int c = 0; c < further; ++c)
            more[c][i] = static_cast<double>(binding->more[static_cast<std::size_t>(c)][at]);
    }
}

void PluginModule::writeSilence(const rack::HostContext& ctx) SUPPLE_RT {
    for (int k = 0; k <= kMoreOutput; ++k)
        for (int i = 0; i < ctx.frames; ++i) ctx.instance->outputMember(k)[0][i] = 0.0;
}

// The module and its plug-in change hands apart: the module may run where the
// plug-in does not yet, or no longer.
bool PluginModule::available(const Stage& stage) const SUPPLE_RT {
    return stage.instance && (!self || stage.instance->owner() == self) &&
           stage.instance->processing() && !quarantined(stage);
}

// Notes each gate that moved while the plug-in could not hear it. A fall and
// rise in its absence must end the old key and play the new one on its
// return, though the gate is high before and after.
void PluginModule::watchGates(const Block& b) SUPPLE_RT {
    for (int c = 0; c < rack::kChannels; ++c) {
        Voice& v = voices_[static_cast<std::size_t>(c)];
        if (c >= b.gate.channels()) {
            v.pending |= v.high;
            v.high = false;
            continue;
        }
        for (int i = 0; i < b.ctx.frames; ++i) {
            const double g = b.gate[c][i];
            if ((!v.high && g >= .5) || (v.high && g < .25)) {
                v.high = !v.high;
                v.pending = true;
            }
        }
    }
}

// A plug-in replaced, activated anew or reset (a seek) has forgotten our notes and modulation:
// held gates play again and modulation is sent again. (A bypassed stage still
// takes its events.) It holds nothing of ours, so any addressing is safe.
void PluginModule::startOver(const Block& b) SUPPLE_RT {
    forget();
    heard_ = b.stage.instance;
    heardResets_ = heard_->resets();
    heardActivations_ = heard_->activations();
    perVoice_ = b.ctx.instance->param(kPerVoiceParam) >= 0.5;
}

// The per_voice knob waits for a grid point with no key held: a held note
// keeps the addressing it was struck with, and sendModulation sends or
// withdraws the per-note parameters' amounts for the whole plug-in at that
// same point, before the next strike can double or miss one.
void PluginModule::adoptAddressing(const Block& b) SUPPLE_RT {
    const bool held =
        std::any_of(voices_.begin(), voices_.end(), [](const Voice& v) { return v.key >= 0; });
    if (!held) perVoice_ = b.ctx.instance->param(kPerVoiceParam) >= 0.5;
}

// Notes: a voice's gate rising plays its pitch; falling (below 0.25) ends it.
// The notes already sounding hear their tuning, pressure and amounts first, at
// each grid point; a new one hears its own from the frame it starts.
void PluginModule::playGates(const Block& b) SUPPLE_RT {
    const auto& events = b.stage.blockEvents;
    const int voices = std::min(b.gate.channels(), rack::kChannels);
    if (b.onGrid) {
        const int first = std::exchange(firstVoice_, 0);
        for (int k = 0; k < voices; ++k) {
            const int c = (first + k) % voices;
            Voice& v = voices_[static_cast<std::size_t>(c)];
            if (v.key >= 0 && !v.pending && !sendVoice(v, c, 0, b) && firstVoice_ == 0)
                firstVoice_ = c;
        }
    }
    for (int c = 0; c < voices; ++c) {
        Voice& v = voices_[static_cast<std::size_t>(c)];
        for (int i = 0; i < b.ctx.frames; ++i) {
            const double g = b.gate[c][i];
            const bool rise = !v.high && g >= 0.5, fall = v.high && g < 0.25;
            if (!rise && !fall && !v.pending) continue;
            if (events.size() + 2 > events.capacity()) break;
            v.high = rise || (v.high && !fall);
            v.pending = false;
            if (v.key >= 0) release(v, i, b.stage);
            if (v.high) strike(v, c, i, b);
        }
    }
    // A gate cable gone: its notes end.
    for (int c = voices; c < rack::kChannels; ++c) {
        Voice& v = voices_[static_cast<std::size_t>(c)];
        v.high = false;
        if (v.key < 0 || events.size() + 1 > events.capacity()) continue;
        release(v, 0, b.stage);
        v.pending = false;
    }
}

void PluginModule::release(Voice& v, int frame, Stage& stage) SUPPLE_RT {
    host::Event off;
    off.kind = host::Event::Kind::NoteOff;
    off.time = static_cast<std::uint32_t>(frame);
    off.key = static_cast<std::int16_t>(v.key);
    off.noteId = v.noteId;
    off.velocity = 0;
    stage.blockEvents.push_back(off);
    v.key = -1;
    v.noteId = -1;
}

void PluginModule::strike(Voice& v, int c, int frame, const Block& b) SUPPLE_RT {
    host::Event on;
    on.kind = host::Event::Kind::NoteOn;
    on.time = static_cast<std::uint32_t>(frame);
    on.key = static_cast<std::int16_t>(rack::host::noteKey(b.pitch[c][frame]));
    on.velocity = std::clamp(b.velocity[c][frame], 0.0, 1.0);
    if (perVoice_) {
        on.noteId = nextNoteId_;
        nextNoteId_ = (nextNoteId_ + 1) % kPluginNoteIds;
    }
    b.stage.blockEvents.push_back(on);
    // A new note starts neutral: no tuning, pressure or amounts.
    v = {.high = true, .key = on.key, .noteId = on.noteId};
    memory_.clear(1 + c);
    sendVoice(v, c, frame, b);
}

// Voice c's pressure (by key when not per voice) and, per voice, its tuning
// and per-note amounts, each sent when it changed from what the voice last
// heard, read at `frame`. A full block keeps what it could not send for the
// next grid point; false then.
bool PluginModule::sendVoice(Voice& v, int c, int frame, const Block& b) SUPPLE_RT {
    auto& events = b.stage.blockEvents;
    // Notes come first, and what moves the whole plug-in.
    const std::size_t kept = kNoteRoom + binding->order.size() - (perVoice_ ? binding->perNote : 0);
    bool all = true;
    auto push = [&](host::Event::Kind kind, std::uint32_t id, double value) {
        if (!fits(events, 0, kept)) return all = false;
        host::Event e;
        e.kind = kind;
        e.time = static_cast<std::uint32_t>(frame);
        e.port = 0;
        e.channel = 0;
        e.key = static_cast<std::int16_t>(v.key);
        e.noteId = perVoice_ ? v.noteId : -1;
        e.paramId = id;
        e.value = value;
        events.push_back(e);
        return true;
    };
    using Kind = host::Event::Kind;
    // Unconnected, the voice is pressed by nothing: a note never pressed is
    // sent nothing, one whose cable went is sent 0 once.
    const double pressure =
        b.pressure.connected() ? std::clamp(b.pressure[c][frame], 0.0, 1.0) : 0.0;
    if (pressure != v.pressure &&
        push(Kind::NoteExpression, CLAP_NOTE_EXPRESSION_PRESSURE, pressure)) {
        v.pressure = pressure;
        v.pressed = true;
    }
    if (!perVoice_ || v.noteId < 0) return all;
    // The pitch past the key it struck, in semitones (CLAP's tuning range).
    const double tuning = std::clamp(60.0 + 12.0 * b.pitch[c][frame] - v.key, -120.0, 120.0);
    if (tuning != v.tuning && push(Kind::NoteExpression, CLAP_NOTE_EXPRESSION_TUNING, tuning))
        v.tuning = tuning;
    // A new note starts at 0: nothing to send for a 0.
    want(b, true, frame, c);
    memory_.update(1 + c, binding->order, 0.0, [&](std::uint32_t param, double amount) {
        return push(Kind::ParamMod, param, amount);
    });
    return all;
}

// The amounts the cables into the plug-in's parameters ask for, at `frame` of
// channel `c`: the parameters each voice takes for itself, or the rest.
void PluginModule::want(const Block& b, bool perNote, int frame, int c) SUPPLE_RT {
    if (!modulated_ || (perNote && binding->perNote == 0)) return;
    for (std::size_t k = 0; k < binding->mods.size(); ++k) {
        const PluginMod& m = binding->mods[k];
        if (!m.envelope && (perVoice_ && m.perNote) == perNote)
            memory_.want(m.target, b.ctx.own(static_cast<int>(k), frame, c) * m.scale);
    }
}

// The plug-in's own modulation, at the block's start.
void PluginModule::sendModulation(const Block& b) SUPPLE_RT {
    want(b, false, 0, 0);
    memory_.update(ModMemory::kPlugin, binding->order, ModMemory::kUnsent,
                   [&](std::uint32_t param, double amount) {
                       auto& events = b.stage.blockEvents;
                       if (!fits(events, 1, 0)) return false;
                       host::Event e;
                       e.kind = host::Event::Kind::ParamMod;
                       e.time = 0;
                       e.paramId = param;
                       e.value = amount;
                       events.push_back(e);
                       return true;
                   });
}

// What the cables add to the envelopes that carry them, for the lanes to send (automateStage). A
// plug-in new to the module hears its first value with the amount in it, on the grid or not.
void PluginModule::moveLanes(const Block& b) SUPPLE_RT {
    const auto& mods = binding->mods;
    auto& lanes = b.stage.lanes;
    for (const PluginMod& m : mods)
        if (m.lane >= 0) lanes[static_cast<std::size_t>(m.lane)].modSum = 0.0;
    for (std::size_t k = 0; k < mods.size(); ++k)
        if (const PluginMod& m = mods[k]; m.lane >= 0)
            lanes[static_cast<std::size_t>(m.lane)].modSum +=
                b.ctx.own(static_cast<int>(k), 0, 0) * m.scale;
    for (const PluginMod& m : mods)
        if (m.lane >= 0) {
            const ParamLane& lane = lanes[static_cast<std::size_t>(m.lane)];
            if (lane.modRange > 0)
                plan->modOffsets[static_cast<std::size_t>(lane.telemetry)].store(
                    lane.modSum / lane.modRange, std::memory_order_relaxed);
        }
}

bool PluginModule::run(const Block& b) SUPPLE_RT {
    return runModuleStage(
        *plan, b.stage, binding->audio(), static_cast<std::uint32_t>(b.ctx.offset),
        static_cast<std::uint32_t>(b.ctx.frames), *transport,
        plan->songAt(pos, transport->playing, node->live), self, &node->midiSortScratch);
}

// What came of the block's events. A late block's reach the plug-in with its
// next; one fed invalid audio was reset (resets() moves: the next block starts
// over). A skipped block delivered nothing, so each value is sent again.
void PluginModule::settle(const Stage& stage) SUPPLE_RT {
    if (quarantined(stage)) {
        forget();
    } else if (!stage.processed && !stage.blockEvents.empty()) {
        memory_.resend(ModMemory::kPlugin);
        for (int c = 0; c < rack::kChannels; ++c) {
            Voice& v = voices_[static_cast<std::size_t>(c)];
            v.tuning = ModMemory::kUnsent;
            if (v.pressed) v.pressure = ModMemory::kUnsent;
            memory_.resend(1 + c);
        }
    }
}

// Nothing the plug-in heard from us holds: the next one hears it all.
void PluginModule::forget() SUPPLE_RT {
    voices_ = {};
    for (int whose = 0; whose <= rack::kChannels; ++whose) memory_.clear(whose);
    heard_ = nullptr;
    heardResets_ = 0;
}

}  // namespace supple::engine::detail

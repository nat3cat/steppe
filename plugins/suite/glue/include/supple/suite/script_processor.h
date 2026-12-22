// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The DSP of a plugin made from a script (script_definition.h), run through
// the framework's engine: the player's, and a source export's.
//
//   - update(): each Param member gets its parameter's plain value (what the
//     script reads), marked changed when it moved, and the script's update()
//     runs. process(): a smoothed() parameter's per-frame values come from
//     the framework's glide (Block::smoothed), then the script's process().
//     Meters (meter()) go to the host through setOutput().
//   - reset() returns the struct to what prepare() left: a copy taken
//     after prepare(), copied back without allocating. The copy holds what
//     audio code can change (Code::copyAudioState: the whole struct, or a
//     stock build's audio-state members), and keeps a Buffer still all zero
//     or a DelayLine still empty as its size alone (detail::PristineCopy),
//     which a reset clears in place.
//     A later prepare() starts from a new struct's: what playing left is
//     gone, and a script's prepare() need not clear it.
//   - Each hook runs with a budget of loop iterations (code the player
//     compiled counts them; C++ does not). A script that spends it is
//     stopped where it was, and stays silent until its next prepare or
//     replacement; its status says where (Instance::status).
//   - What prepare() sizes (Buffers, DelayLines, Oversamplers, Stfts,
//     Ffts) may hold Instance::kMemoryLimit together. Past it a resource is left as
//     it was and the script is stopped, silent through resets until it is
//     prepared again (Status::memoryRefused).
//   - A new compile of the same script, with the same parameters, replaces
//     the running one without the host noticing (swap()): prepared on the
//     main thread (refused if its prepare() reports another latency or is
//     refused memory), taken
//     at the start of a block, crossfaded over 10 ms. The
//     one it replaced goes back to the main thread to be freed (collect()).
//     What the old code observes while it fades out (an index out of range,
//     its budget spent) is set aside, not the new code's; old code its
//     budget stopped is silent, so the new code fades in from silence.
//   - Files (AudioFile, Convolver members) are file properties: the
//     framework loads each off the audio thread with loadFile() -- the
//     audio, and an impulse response's convolution too -- and hands it to
//     file(), which points the member at it. A replacement takes the files
//     over, and the code it replaces lets go of them (its convolutions go
//     silent for the crossfade), so a reverb's tail carries on.
//   - An instrument's note expressions (CLAP's: volume, pan, tuning ...)
//     and per-note modulation of its polyModulated() parameters go to the
//     voices whose notes they address, and start neutral with each note.
//   - Shared and SharedArray members go to the script's editor whenever
//     telemetry is due (while an editor is open or the layer watches),
//     through the generation's SharedChannel (script_shared.h).
//     editorCode() and editorChannel() are what an editor opened now shows:
//     the newest code offered, and its channel.
//   - An instrument's notes go to the framework's voice manager
//     (dsp/Voices.h), which calls the script's voice hooks -- startVoice,
//     releaseVoice, stopVoice -- and which Instrument's methods read and
//     drive (detail::VoiceBank). Its output arrives silent. A replacement
//     picks up the voices sounding: each starts again in the new code, and
//     a released one is released again. setVoiceLimit() plays fewer of the
//     voices, which CLAP's voice-info reports.
//   - Routes (script_definition.h's): the routes property, read into a
//     fixed table on the audio thread as it arrives, without allocating.
//     Param::routed() and forVoice() ask it (detail::RouteHost) for a
//     parameter's routes, from the values the sources have then: the
//     script's Source members, in the generation whose hook is running, and
//     an instrument's own -- its notes' velocity, key, pressure and slide, a
//     random value drawn for each note from a sequence that starts again at
//     every reset, and the controllers last received on any channel.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/Notes.h"
#include "core/ParamValues.h"
#include "core/ProcessorBase.h"
#include "core/Ring.h"
#include "dsp/Voices.h"
#include "supple/script_files.h"
#include "supple/script_runtime.h"
#include "supple/suite/script_crossfade.h"
#include "supple/suite/script_definition.h"
#include "supple/suite/script_generation.h"
#include "supple/suite/script_notes.h"
#include "supple/suite/script_routes.h"

namespace supple::suite {

class ScriptProcessor : public ProcessorBase<ScriptProcessor> {
  public:
    // Script::offline() reports it.
    static constexpr bool kOfflineMode = true;

    explicit ScriptProcessor(const DefinitionPtr& definition)
        : definition_(std::static_pointer_cast<const ScriptDefinition>(definition)),
          table_(&definition_->params()),
          current_(std::make_unique<Generation>(definition_->code(), *table_,
                                                definition_->properties(), &instance_)),
          files_(definition_->properties().count(), nullptr),
          notes_(*table_) {
        const D::InfoModel& info = definition_->code()->info();
        latency_ = std::max(0, info.latency);
        tail_ = info.tail < 0 ? UINT32_MAX : static_cast<uint32_t>(info.tail);
        instrument_ = definition_->code()->kind() == D::PluginKind::Instrument;
        voiceCount_ = std::clamp(info.voices > 0 ? info.voices : kDefaultVoices, 1, kMaxVoices);
        if (instrument_) instance_.voices = &bank_;
        setUpRoutes();
        editorCode_ = definition_->code();
        editorChannel_ = current_->channel();
    }
    ~ScriptProcessor() {
        delete incoming_.exchange(nullptr, std::memory_order_acq_rel);
        collect();
    }

    // --- the framework's ---------------------------------------------------------

    void prepare(const ProcessSetup& setup, const ParamValues& v) {
        instance_.status.clear();
        budgetSeen_ = 0;
        instance_.sampleRate = setup.sampleRate;
        instance_.maxBlockSize = setup.maxBlockSize;
        instance_.channels = setup.channels;
        instance_.offline = setup.offline;
        // Info's again, unless this prepare() says otherwise.
        instance_.latency = -1;
        instance_.tail = D::Instance::kInfoTail;
        offlineNow_.store(setup.offline, std::memory_order_relaxed);
        // A replacement offered before this prepare is prepared again for it.
        if (Generation* waiting = incoming_.exchange(nullptr, std::memory_order_acq_rel))
            current_.reset(waiting);
        fading_.reset();
        if (instrument_) {
            voices_.prepare(setup.sampleRate);
            voices_.setCount(voiceCount_, *this);
        }
        current_->renew(*table_, definition_->properties(), &instance_);
        load(*current_, v, true);
        bindFiles(*current_);
        notes_.rest();
        running_ = current_.get();
        current_->prepare(&instance_);
        applyVoiceLimit();
        stopped_ = refusedMemory();
        crossfade_.prepare(setup, definition_->info().auxOutputs.size());
    }

    void update(const ParamValues& v) {
        if (fading_ && !fadingStopped_) runFading([&] { run(*fading_, v); });
        run(*current_, v);
        checkBudget();
        applyVoiceMode();
        applyVoiceLimit();
    }

    void reset() {
        instance_.status.clear();
        budgetSeen_ = 0;
        if (instrument_) voices_.reset(*this);
        notes_.rest();
        current_->reset();  // which restores the files prepare() saw
        instance_.tail = current_->preparedTail;
        bindFiles(*current_);
        for (D::FileContents* f : files_)
            if (f) f->reset();
        if (fading_) retire(std::move(fading_));
        stopped_ = refusedMemory();
    }

    // Files: what loadFile() made of a file property's file, at the start of
    // a block (null: none, a missing one, one that failed).
    using FileContents = D::FileContents;
    void file(uint32_t id, D::FileContents* contents) {
        const int i = definition_->properties().indexOf(id);
        if (i < 0) return;
        files_[static_cast<size_t>(i)] = contents;
        current_->bindFile(static_cast<size_t>(i), contents);
        if (fading_) fading_->bindFile(static_cast<size_t>(i), nullptr);  // may be freed soon
    }
    // On the framework's loading thread: the file's audio, resampled to the
    // session's rate (an impulse response's first 20 seconds, a sample's
    // first 10 minutes), its levels for peak() and rms(), and an impulse
    // response's convolution, prepared for the session's channels.
    static std::unique_ptr<D::FileContents> loadFile(const FileRequest& r, std::string& error) {
        const bool impulse = r.kind == static_cast<uint32_t>(D::FileModel::Kind::Impulse);
        auto contents = std::make_unique<D::FileContents>();
        auto& audio = contents->audio;
        if (!dsp::loadAudioFile(r.path, audio, &error, impulse ? 20.0 : 600.0)) return nullptr;
        if (!audio.frames() || !audio.channels()) {
            error = "the file holds no audio";
            return nullptr;
        }
        if (audio.sampleRate != r.sampleRate) audio = D::resampleFile(audio, r.sampleRate);
        contents->measure();
        if (impulse) {
            const dsp::AudioData& ir = contents->audio;
            contents->length = static_cast<int>(ir.frames());
            contents->convolution = std::make_unique<dsp::Convolution>();
            contents->convolution->prepare(ir.data().data(), ir.channels(), ir.frames(),
                                           std::max(1, r.channels));
        }
        return contents;
    }
    static std::string describeFile(const D::FileContents& c) {
        char line[64];
        std::snprintf(line, sizeof(line), "%d ch, %.2f s", c.audio.channels(), c.audio.seconds());
        return line;
    }

    // An instrument's notes and controllers (pitch bend, the sustain pedal,
    // and those the routes' sources follow).
    void note(const NoteEvent& e) {
        if (instrument_) voices_.note(e, *this);
    }
    void midi(const MidiMessage& m) {
        if (!instrument_) return;
        voices_.midi(m, *this);
        notes_.receive(m);
        // MIDI poly pressure addresses all sounding notes on this port,
        // channel and key, including notes that started with a CLAP ID.
        if (m.isPolyPressure() && m.data[1] < 128 && m.data[2] < 128)
            noteExpression({NoteExpression::Type::Pressure,
                            {-1, m.port, static_cast<int16_t>(m.channel()), m.data[1]},
                            m.pressure()});
    }

    // Properties: the routes, into the table the audio thread reads.
    void property(uint32_t id, std::string_view value) {
        if (id == kRoutesProperty && definition_->meaning().routes >= 0)
            routeTable_.load(value, definition_->meaning());
    }

    // CLAP voice-info: the voices the mode and the limit let play.
    int voiceCount() const { return instrument_ ? voices_.voiceCount() : 0; }
    // To the voices whose notes they address.
    void noteExpression(const NoteExpression& x) {
        if (!instrument_) return;
        for (int v = 0; v < voiceCount_; ++v)
            if (voices_[v].active && x.address.matches(voices_[v].note))
                notes_.setExpression(v, x.type, x.value);
    }
    void noteModulation(const NoteModulation& m) {
        const int param = table_->indexOf(m.id);
        if (!instrument_ || !notes_.modulates(param)) return;
        for (int v = 0; v < voiceCount_; ++v)
            if (voices_[v].active && m.address.matches(voices_[v].note))
                notes_.setModulation(param, v, m.amount);
    }

    void process(Block& block) {
        // A trace counts the frames processed since it began, whatever
        // returns early below.
        struct Advance {
            D::TraceLog* log;
            int frames;
            ~Advance() {
                if (log) log->at += frames;
            }
        } advance{instance_.trace.load(std::memory_order_acquire), block.frames};
        if (block.offline != instance_.offline) {
            instance_.offline = block.offline;
            offlineNow_.store(block.offline, std::memory_order_relaxed);
        }
        // Keep an offered replacement on the main-thread side until the
        // current fade can be retired. Otherwise adopt() would overwrite
        // the generation retire() retained when its queue was full.
        if (!fading_ || retired_.writable())
            if (Generation* next = incoming_.exchange(nullptr, std::memory_order_acq_rel))
                adopt(next);
        if (stopped_) {
            silence(block);
            return;
        }
        if (instrument_) silence(block);  // the voices add into it
        endFrame_ = std::max(block.frames - 1, 0);
        if (fading_) {
            Block old = crossfade_.old(block);
            if (!fadingStopped_) {
                fadingNow_ = true;  // its voices end with it, not in the voice manager
                runFading([&] { runProcess(*fading_, old); });
                fadingNow_ = false;
            }
            if (fadingStopped_) silence(old);
            runProcess(*current_, block);
            crossfade_.mix(old, block);
            if (crossfade_.over()) retire(std::move(fading_));
        } else {
            runProcess(*current_, block);
        }
        checkBudget();
        if (stopped_) silence(block);
        report(*current_);
        if (instrument_) voices_.advance(block.frames);
        endFrame_ = 0;
    }

    // Whenever telemetry is due: the Shared members to the editor.
    void telemetryTaken() { current_->publish(); }

    // setLatency()'s, from prepare(), or Info's.
    int latencySamples() const { return instance_.latency >= 0 ? instance_.latency : latency_; }
    // setTail()'s, from any hook but the editor's, or Info's.
    uint32_t tailSamples() const {
        const int set = instance_.tail;
        if (set == D::Instance::kInfoTail) return tail_;
        return set < 0 ? UINT32_MAX : static_cast<uint32_t>(set);
    }

    // --- the layer's (main thread) ---------------------------------------------------

    // The script's runtime record: its sample rate and block size, and its status.
    const D::Instance& instance() const { return instance_; }
    // Where trace() records from the next block on (null: nowhere). Main
    // thread, while the plugin is inactive; `log` outlives its use here.
    void trace(D::TraceLog* log) { instance_.trace.store(log, std::memory_order_release); }

    // What an editor opened now shows: the newest code (the one playing, or
    // one swap() offered), and the channel its Shared members arrive by.
    const std::shared_ptr<const D::Code>& editorCode() const { return editorCode_; }
    const std::shared_ptr<SharedChannel>& editorChannel() const { return editorChannel_; }

    // Offers a new build of the script, with the same parameters, to
    // replace the running one at the start of a block. Main thread, after
    // the first prepare. False, offering nothing, when its prepare() reports
    // another latency than the host was told: that needs a restart.
    bool swap(std::shared_ptr<const D::Code> code, const ParamValues& values) {
        swapRefusedMemory_ = false;
        auto next =
            std::make_unique<Generation>(code, *table_, definition_->properties(), &instance_);
        load(*next, values, true);
        // Prepared here while the audio thread runs the current code, so
        // against a record of its own -- the same rate and sizes, and voices
        // that only count -- that its hooks' budget and setLatency() write;
        // the real one from the swap on. What it asks of the voices waits
        // for the swap.
        D::Instance own;
        own.sampleRate = instance_.sampleRate;
        own.maxBlockSize = instance_.maxBlockSize;
        own.channels = instance_.channels;
        own.offline = offlineNow_.load(std::memory_order_relaxed);
        PreparingBank preparing(voiceCount_, next->preparedVoices);
        if (instrument_) own.voices = &preparing;
        next->bindInstance(&own);
        next->prepare(&own);
        next->bindInstance(&instance_);
        if (own.status.memoryRefused.load(std::memory_order_relaxed)) {
            swapRefusedMemory_ = true;
            return false;
        }
        const int latency = own.latency >= 0 ? own.latency : std::max(0, code->info().latency);
        if (latency != latencySamples()) return false;
        editorCode_ = code;
        editorChannel_ = next->channel();
        delete incoming_.exchange(next.release(), std::memory_order_acq_rel);
        return true;
    }

    // Whether the last swap() was refused because the new code's prepare()
    // asked for more memory than a script may hold (no restart helps).
    bool swapRefusedMemory() const { return swapRefusedMemory_; }

    // Frees what the audio thread let go of.
    void collect() {
        Generation* done = nullptr;
        while (retired_.pop(done)) delete done;
    }

    // --- the voice manager's (dsp/Voices.h): the script's voice hooks -------------

    void voiceStart(int v, bool retrigger) {
        notes_.begin(v);
        startVoice(v, retrigger);
    }
    void startVoice(int v, bool retrigger) {
        const D::Code& code = current_->program();
        if (auto hook = code.startVoiceRetrigger())
            callVoice([&] { hook(&instance_, current_->self(), v, retrigger ? 1 : 0); });
        else if (auto start = code.startVoice(); start && retrigger)
            callVoice([&] { start(&instance_, current_->self(), v); });
    }
    void voiceRelease(int v) {
        if (auto hook = current_->program().releaseVoice())
            callVoice([&] { hook(&instance_, current_->self(), v); });
    }
    void voiceStop(int v) {
        if (auto hook = current_->program().stopVoice())
            callVoice([&] { hook(&instance_, current_->self(), v); });
    }
    void voiceEnded(const NoteEvent& n) { noteEnded(n, endFrame_); }

  private:
    // Every value into a generation's Param members.
    void load(Generation& g, const ParamValues& v, bool all) {
        const bool initial = all || v.initial();
        for (size_t i = 0; i < g.paramCount(); ++i) {
            S::Param* p = g.param(i);
            if (!p) continue;
            const auto& def = table_->at(i);
            if (def.isOutput()) continue;
            // Generation members already use ParamValues table order.
            D::ParamBinding::setValue(*p, v.atIndex(i), initial || v.changed(def.id));
        }
    }

    void run(Generation& g, const ParamValues& v) {
        load(g, v, false);
        running_ = &g;
        D::CurrentScope scope(&instance_);
        instance_.budget = kBudgetPerHook;
        if (auto hook = g.program().update()) hook(&instance_, g.self());
        for (size_t i = 0; i < g.paramCount(); ++i)
            if (S::Param* p = g.param(i)) D::ParamBinding::setValue(*p, p->value(), false);
    }

    void runProcess(Generation& g, Block& block) {
        S::Block io;
        io.channels = block.channels;
        io.frames = block.frames;
        io.data_ = block.data;
        io.sidechainConnected = block.sidechainConnected;
        io.sidechain_ = block.sidechain;
        io.sidechainChannels_ = block.sidechain ? block.channels : 0;
        io.aux_ = block.auxData;
        io.outputs_ = block.auxOutputs;
        spare_ = 0.0;
        io.spare_ = &spare_;
        if (block.transport) {
            io.transport.playing = block.transport->playing;
            io.transport.tempo = block.tempo();
            io.transport.beats = block.transport->beats;
            io.transport.barStart = block.transport->barStart;
            io.transport.timeSigNumerator = block.transport->timeSigNumerator;
            io.transport.timeSigDenominator = block.transport->timeSigDenominator;
        }
        // The engine lays out glides in the table's smoothed order.
        const auto& smoothed = table_->smoothed();
        for (size_t k = 0; k < smoothed.size(); ++k)
            if (S::Param* p = g.param(smoothed[k]))
                D::ParamBinding::setGlide(*p, block.glides[k], block.frames);
        {
            running_ = &g;
            D::CurrentScope scope(&instance_);
            instance_.budget = kBudgetPerFrame * std::max(block.frames, 1);
            if (auto hook = g.program().process()) hook(&instance_, g.self(), &io);
            running_ = current_.get();
        }
        for (uint16_t i : smoothed)
            if (S::Param* p = g.param(i)) D::ParamBinding::setGlide(*p, nullptr, 0);
    }

    // A hook of the generation fading out. What it observes is not the new
    // code's, so the status goes back to what it was; budget it spends
    // stops it for the rest of the fade, not the plugin.
    template <class Hook>
    void runFading(Hook&& hook) {
        D::Status& s = instance_.status;
        constexpr auto relaxed = std::memory_order_relaxed;
        const uint32_t range = s.outOfRange.load(relaxed),
                       rangeLine = s.outOfRangeLine.load(relaxed),
                       budget = s.budgetExceeded.load(relaxed),
                       budgetLine = s.budgetLine.load(relaxed);
        const int tail = instance_.tail;  // nor is the tail it would set
        hook();
        instance_.tail = tail;
        if (s.budgetExceeded.load(relaxed) != budget) fadingStopped_ = true;
        s.outOfRange.store(range, relaxed);
        s.outOfRangeLine.store(rangeLine, relaxed);
        s.budgetExceeded.store(budget, relaxed);
        s.budgetLine.store(budgetLine, relaxed);
    }

    void adopt(Generation* next) {
        // Old code its budget stopped stays silent through the fade.
        const bool stopped = stopped_;
        instance_.status.clear();
        instance_.status.memoryRefused.store(false, std::memory_order_relaxed);
        budgetSeen_ = 0;
        // Preserve what the replacement set while preparing on its own record.
        instance_.tail = next->preparedTail;
        // Its values are the running one's; it starts from them, snapped.
        for (size_t i = 0; i < next->paramCount() && i < current_->paramCount(); ++i)
            if (S::Param* p = next->param(i); p && current_->param(i))
                D::ParamBinding::setValue(*p, current_->param(i)->value(), true);
        {
            running_ = next;
            D::CurrentScope scope(&instance_);
            instance_.budget = kBudgetPerHook;
            if (auto hook = next->program().update()) hook(&instance_, next->self());
        }
        if (fading_) retire(std::move(fading_));
        fading_ = std::move(current_);
        fadingStopped_ = stopped;
        current_.reset(next);
        if (instrument_) {
            const Generation::VoiceSettings& v = current_->preparedVoices;
            if (v.mode >= 0) pendingMode_ = v.mode;
            if (!std::isnan(v.glideMs)) voices_.setGlide(v.glideMs);
            if (!std::isnan(v.bendRange)) voices_.setBendRange(v.bendRange);
            if (v.limit > 0) pendingLimit_ = v.limit;
        }
        // The files are the new code's now; the old lets go of them.
        bindFiles(*current_);
        if (fading_)
            for (size_t i = 0; i < files_.size(); ++i) fading_->bindFile(i, nullptr);
        crossfade_.start();
        stopped_ = false;
        running_ = current_.get();
        checkBudget();
        // The voices sounding carry on in the new code: each starts again,
        // and a released one is released again.
        if (instrument_)
            for (int v = 0; v < voiceCount_; ++v)
                if (voices_[v].active) {
                    startVoice(v, true);  // the same note: its expressions stay
                    if (!voices_[v].held) voiceRelease(v);
                }
    }

    void bindFiles(Generation& g) {
        for (size_t i = 0; i < files_.size(); ++i) g.bindFile(i, files_[i]);
    }

    // A voice hook: the script runs inside its instance, on a budget.
    template <class Call>
    void callVoice(Call&& call) {
        if (stopped_) return;
        {
            running_ = current_.get();
            D::CurrentScope scope(&instance_);
            instance_.budget = kBudgetPerHook;
            call();
        }
        checkBudget();
    }

    // A mode set in update() takes effect once it returns: the change
    // releases voices, through the script's hooks.
    void applyVoiceMode() {
        if (pendingMode_ < 0) return;
        const auto mode = static_cast<Voices::Mode>(pendingMode_);
        pendingMode_ = -1;
        voices_.setMode(mode, *this);
    }
    // And a limit: lowering it stops the voices above it.
    void applyVoiceLimit() {
        if (pendingLimit_ < 0 || !instrument_) return;
        const int limit = std::clamp(pendingLimit_, 1, voiceCount_);
        pendingLimit_ = -1;
        if (limit != voices_.count()) voices_.setCount(limit, *this);
    }

    // Instrument's methods, through the instance (script_runtime.h).
    class Bank final : public D::VoiceBank {
      public:
        explicit Bank(ScriptProcessor& p) : p_(p) {}
        int count() const override { return p_.voiceCount_; }
        bool playing(int v) const override { return p_.voices_[v].active; }
        int key(int v) const override { return p_.voices_[v].note.key; }
        int channel(int v) const override { return p_.voices_[v].note.channel; }
        double velocity(int v) const override { return p_.voices_[v].velocity; }
        double pitch(int v, int frame) const override {
            return p_.voices_.pitchAt(v, frame) +
                   p_.notes_.expression(v, static_cast<int>(NoteExpression::Type::Tuning));
        }
        double expression(int v, int which) const override {
            return p_.notes_.expression(v, which);
        }
        double modulated(int slot, int v, double value) const override {
            if (!p_.notes_.modulates(slot)) return value;
            return p_.routes_.routed(slot, v, p_.notes_.modulated(slot, v, value));
        }
        void finished(int v) override {
            if (!p_.fadingNow_) p_.voices_.finished(v, p_);
        }
        void setMode(S::VoiceMode mode) override { p_.pendingMode_ = static_cast<int>(mode); }
        void setGlide(double ms) override { p_.voices_.setGlide(ms); }
        void setBendRange(double semitones) override { p_.voices_.setBendRange(semitones); }
        void setVoiceLimit(int voices) override { p_.pendingLimit_ = voices; }

      private:
        ScriptProcessor& p_;
    };

    // The patch's routes, as Param::routed() and forVoice() read them.
    class Routes final : public D::RouteHost {
      public:
        explicit Routes(ScriptProcessor& p) : p_(p) {}
        double routed(int slot, int v, double value) const override {
            return p_.routeTable_.routed(
                slot, v, value, [this](int k, int voice) { return p_.sourceValue(k, voice); });
        }

      private:
        ScriptProcessor& p_;
    };

    void setUpRoutes() {
        const Meaning& meaning = definition_->meaning();
        if (meaning.routes < 0) return;
        routeTable_.setUp(*table_, meaning);
        instance_.routes = &routes_;
        const auto& own = definition_->code()->sources();
        scriptSources_ = static_cast<int>(own.size());
        for (const D::SourceModel& s : own) sourceOffsets_.push_back(s.offset);
    }

    // Source `k` (the meaning's order: the script's, then an instrument's
    // own) for voice v; -1 asks for the value shared by every voice, which a
    // per-voice source does not have.
    double sourceValue(int k, int v) const {
        if (k < scriptSources_) {
            const Generation* g = running_ ? running_ : current_.get();
            const auto* s =
                reinterpret_cast<const S::Source*>(static_cast<const unsigned char*>(g->self()) +
                                                   sourceOffsets_[static_cast<size_t>(k)]);
            if (v < 0)
                return definition_->meaning().sources[static_cast<size_t>(k)].perVoice ? 0.0
                                                                                       : s->get(0);
            return s->get(v);
        }
        const bool voice = v >= 0 && v < voiceCount_;
        return notes_.source(k - scriptSources_, voice ? &voices_[v] : nullptr, voice ? v : 0);
    }

    void retire(std::unique_ptr<Generation> g) {
        // A full queue keeps it: freeing here would be the audio thread's to do.
        Generation* raw = g.release();
        if (!retired_.push(raw)) fading_.reset(raw);
    }

    // A script whose prepare() was refused memory stays stopped until it is
    // prepared again.
    bool refusedMemory() {
        const bool refused = instance_.status.memoryRefused.load(std::memory_order_relaxed);
        if (refused) instance_.status.silent.store(true, std::memory_order_relaxed);
        return refused;
    }

    void checkBudget() {
        const uint32_t exceeded = instance_.status.budgetExceeded.load(std::memory_order_relaxed);
        if (exceeded != budgetSeen_) {
            budgetSeen_ = exceeded;
            stopped_ = true;
            instance_.status.silent.store(true, std::memory_order_relaxed);
        }
    }

    static void silence(Block& block) {
        for (int c = 0; c < block.channels; ++c)
            std::fill(block.data[c], block.data[c] + block.frames, 0.0);
        for (int b = 0; b < block.auxOutputs; ++b)
            for (int c = 0; c < block.channels; ++c)
                std::fill(block.aux(b)[c], block.aux(b)[c] + block.frames, 0.0);
    }

    void report(const Generation& g) {
        for (uint16_t i : table_->outputs())
            if (const S::Param* p = g.param(i))
                setOutput(table_->at(i).id, D::ParamBinding::reported(*p));
    }

    // Loop iterations a hook may take: generous for real work, small enough
    // that a runaway loop is stopped within a block or so.
    static constexpr int kMaxVoices = NoteValues::kMaxVoices, kDefaultVoices = 8;
    using Voices = dsp::Voices<kMaxVoices>;
    static_assert(static_cast<int>(S::VoiceMode::Legato) == static_cast<int>(Voices::Mode::Legato));

    static constexpr std::int64_t kBudgetPerHook = std::int64_t{1} << 26;
    static constexpr std::int64_t kBudgetPerFrame = std::int64_t{1} << 16;

    std::shared_ptr<const ScriptDefinition> definition_;
    const ParamTable* table_;
    D::Instance instance_;
    // The main thread's: what an editor opened now shows.
    std::shared_ptr<const D::Code> editorCode_;
    std::shared_ptr<SharedChannel> editorChannel_;
    std::unique_ptr<Generation> current_;
    std::unique_ptr<Generation> fading_;
    std::vector<D::FileContents*> files_;  // by property index: the framework's, lent
    std::atomic<Generation*> incoming_{nullptr};
    Ring<Generation*, 3> retired_;
    Crossfade crossfade_;
    double spare_ = 0.0;
    bool stopped_ = false;
    bool swapRefusedMemory_ = false;
    bool fadingStopped_ = false;  // the old code ran out of budget: it fades from silence
    uint32_t budgetSeen_ = 0;
    int latency_ = 0;
    uint32_t tail_ = 0;
    // An instrument's.
    bool instrument_ = false;
    int voiceCount_ = kDefaultVoices;
    Voices voices_;
    Bank bank_{*this};
    int pendingMode_ = -1, pendingLimit_ = -1;
    int endFrame_ = 0;
    NoteValues notes_;
    // Routes, and what their sources read: which generation's hook is
    // running, and where its Source members are.
    RouteTable routeTable_;
    Routes routes_{*this};
    const Generation* running_ = nullptr;
    int scriptSources_ = 0;
    std::vector<int> sourceOffsets_;
    bool fadingNow_ = false;
    // block.offline as the audio thread last saw it, for swap()'s prepare.
    std::atomic<bool> offlineNow_{false};
};

}  // namespace supple::suite

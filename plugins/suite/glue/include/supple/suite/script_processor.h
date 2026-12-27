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
//   - Activated again, the script is as a new instance's prepare() leaves it,
//     so its author need not think of restarts. Where all prepare() can read
//     is as it was -- the setup and the parameters it reads
//     (Code::prepareReads) -- that is a reset. Otherwise prepare() runs on a
//     new struct. Files are not among it: they arrive after prepare().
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
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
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
        instance_.sampleRate = setup.sampleRate;
        instance_.maxBlockSize = setup.maxBlockSize;
        instance_.channels = setup.channels;
        instance_.offline = setup.offline;
        offlineNow_.store(setup.offline, std::memory_order_relaxed);
        // A replacement offered before this prepare plays from here on.
        if (Generation* waiting = incoming_.exchange(nullptr, std::memory_order_acq_rel))
            current_.reset(waiting);
        fading_.reset();
        running_ = current_.get();
        // Lent again after this. One loaded already keeps nothing it played.
        for (D::FileContents*& f : files_) {
            if (f) f->reset();
            f = nullptr;
        }
        current_->prepare(setup, v, instrument_ ? voiceCount_ : 0,
                          instance_.trace.load(std::memory_order_acquire));
        asPrepared();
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
        if (instrument_) voices_.reset(*this);  // ends the notes, by the script's hooks
        current_->reset();                      // with no files, as prepare() had none
        bindFiles(*current_);
        for (D::FileContents* f : files_)
            if (f) f->reset();
        if (fading_) retire(std::move(fading_));
        asPrepared();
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
    // The most of a file that is read: it is held in memory, because a script reads any frame at
    // any speed.
    static constexpr double kResponseSeconds = 20.0, kSampleSeconds = 600.0;
    // On the framework's loading thread: the file's audio, resampled to the
    // session's rate, its levels for peak() and rms(), and an impulse
    // response's convolution, prepared for the session's channels.
    static std::unique_ptr<D::FileContents> loadFile(const FileRequest& r, std::string& error) {
        const bool impulse = r.kind == static_cast<uint32_t>(D::FileModel::Kind::Impulse);
        auto contents = std::make_unique<D::FileContents>();
        auto samples = std::make_shared<D::MeasuredAudio>();
        auto& audio = samples->audio;
        const double most = impulse ? kResponseSeconds : kSampleSeconds;
        if (!dsp::loadAudioFile(r.path, audio, &error, most)) return nullptr;
        if (!audio.frames() || !audio.channels()) {
            error = "the file holds no audio";
            return nullptr;
        }
        if (audio.seconds() >= most) {
            dsp::AudioReader file;
            const auto frames = file.open(r.path) ? file.frames() : audio.frames();
            if (!frames)
                contents->wholeSeconds = std::numeric_limits<double>::infinity();
            else if (frames > audio.frames())
                contents->wholeSeconds = static_cast<double>(frames) / audio.sampleRate;
        }
        if (audio.sampleRate != r.sampleRate) audio = D::resampleFile(audio, r.sampleRate);
        if (impulse) {
            const dsp::AudioData& ir = audio;
            contents->length = static_cast<int>(ir.frames());
            contents->convolution = std::make_unique<dsp::Convolution>();
            contents->convolution->prepare(ir.data().data(), ir.channels(), ir.frames(),
                                           std::max(1, r.channels));
        } else {
            samples->measure();
            if (r.kind == static_cast<uint32_t>(D::FileModel::Kind::Sampler))
                samples->prepareSampler();
        }
        contents->samples = std::move(samples);
        return contents;
    }
    static std::shared_ptr<const FilePreview> previewFile(const D::FileContents& c) {
        return c.convolution ? nullptr : c.samples;
    }
    static std::string describeFile(const D::FileContents& c) {
        const auto& audio = c.samples->audio;
        char line[96];
        if (std::isfinite(c.wholeSeconds) && c.wholeSeconds > 0)
            std::snprintf(line, sizeof(line), "%d ch, only the first %.0f s of %.2f s",
                          audio.channels(), audio.seconds(), c.wholeSeconds);
        else if (c.wholeSeconds > 0)
            std::snprintf(line, sizeof(line), "%d ch, only the first %.0f s", audio.channels(),
                          audio.seconds());
        else
            std::snprintf(line, sizeof(line), "%d ch, %.2f s", audio.channels(), audio.seconds());
        return line;
    }

    // An instrument's notes and controllers (pitch bend, the sustain pedal,
    // and those the routes' sources follow).
    void note(const NoteEvent& e) {
        if (instrument_) voices_.note(e, *this);
    }
    void midi(const MidiMessage& m) {
        if (!instrument_) return;
        const int cc = m.isController() ? m.controller() : -1;
        const bool manual = current_->program().pedalChange() != nullptr;
        if ((cc == 64 || cc == 66 || cc == 67) && m.value() < 128) pedal(cc, m.value());
        if (cc == 121 && manual) {
            for (int number : {64, 66, 67}) pedal(number, 0);
        }
        // Hand a piano its real key releases, including the one that
        // happens with the damper rail only part way up.
        if (!manual || cc != 64) voices_.midi(m, *this);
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
    // setSettling()'s. For a script that says nothing of it, the tail and then
    // as long as its longest line, which a longer time would bring back; and at
    // least ten seconds, for the gains and envelopes that nobody hears.
    uint32_t settleSamples() const {
        const int set = instance_.settling;
        if (set == D::Instance::kWithTail) {
            const uint32_t tail = tailSamples();
            const auto longest = static_cast<uint32_t>(current_->prepared().longest);
            if (tail > UINT32_MAX - longest) return UINT32_MAX;
            return std::max(tail + longest,
                            static_cast<uint32_t>(std::lround(10.0 * instance_.sampleRate)));
        }
        return set < 0 ? UINT32_MAX : static_cast<uint32_t>(set);
    }
    // While a voice sounds, or new code comes in.
    bool busy() const {
        if (fading_ || incoming_.load(std::memory_order_acquire)) return true;
        for (int v = 0; instrument_ && v < voiceCount_; ++v)
            if (voices_[v].active) return true;
        return false;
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
        // Prepared here while the audio thread runs the current code. What it
        // asks for beside its struct waits for the swap.
        next->prepare({instance_.sampleRate, instance_.maxBlockSize, instance_.channels,
                       offlineNow_.load(std::memory_order_relaxed)},
                      values, instrument_ ? voiceCount_ : 0);
        const Prepared& left = next->prepared();
        if (left.memoryRefused) {
            swapRefusedMemory_ = true;
            return false;
        }
        const int latency = left.latency >= 0 ? left.latency : std::max(0, code->info().latency);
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
        caught_[static_cast<size_t>(v)] = false;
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
    void sendPedal(int number, int value) {
        if (auto hook = current_->program().pedalChange())
            callVoice([&] { hook(&instance_, current_->self(), number, value); });
    }

    void pedal(int number, int value) {
        auto& previous = pedals_[static_cast<size_t>(number - 64)];
        if (previous == value) return;
        if (number == 66 && (previous >= 64) != (value >= 64)) {
            for (int v = 0; v < voiceCount_; ++v) {
                const auto& voice = voices_[v];
                caught_[static_cast<size_t>(v)] =
                    value >= 64 && voice.active && voice.held && !voice.pedal;
            }
        }
        previous = value;
        sendPedal(number, value);
    }

    // The runtime record, the notes and the voices as prepare() leaves them:
    // the counterpart, beside the struct, of the copy a reset returns to.
    void asPrepared() {
        const Prepared& left = current_->prepared();
        instance_.latency = left.latency;
        instance_.tail = left.tail;
        instance_.settling = left.settling;
        instance_.status.clear();
        left.status.restore(instance_.status);
        instance_.status.memoryRefused.store(left.memoryRefused, std::memory_order_relaxed);
        budgetSeen_ = 0;
        stopped_ = refusedMemory();
        notes_.rest();
        if (!instrument_) return;
        pedals_.fill(0);
        caught_.fill(false);
        voices_ = Voices();
        voices_.prepare(instance_.sampleRate);
        voices_.setCount(std::clamp(left.voices.limit.value_or(voiceCount_), 1, voiceCount_),
                         *this);
        if (left.voices.mode) voices_.setMode(static_cast<Voices::Mode>(*left.voices.mode), *this);
        if (left.voices.glideMs) voices_.setGlide(*left.voices.glideMs);
        if (left.voices.bendRange) voices_.setBendRange(*left.voices.bendRange);
        pendingMode_ = pendingLimit_ = -1;
    }

    void run(Generation& g, const ParamValues& v) {
        g.load(v, false);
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
        io.slept = static_cast<double>(block.slept);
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
        const Observations seen = Observations::of(instance_.status);
        // Nor are the tail and the settling it would set.
        const int tail = instance_.tail, settling = instance_.settling;
        hook();
        instance_.tail = tail;
        instance_.settling = settling;
        if (Observations::of(instance_.status).budgetExceeded != seen.budgetExceeded)
            fadingStopped_ = true;
        seen.restore(instance_.status);
    }

    void adopt(Generation* next) {
        const bool manual = current_->program().pedalChange() != nullptr;
        if (instrument_ && !manual && next->program().pedalChange()) {
            // Retire the voice manager's latch through the old hooks.
            voices_.midi(MidiMessage::cc(0, 64, 0), *this);
        }
        // Old code its budget stopped stays silent through the fade.
        const bool stopped = stopped_;
        instance_.status.clear();
        instance_.status.memoryRefused.store(false, std::memory_order_relaxed);
        budgetSeen_ = 0;
        // Preserve what the replacement set while preparing on its own record.
        instance_.tail = next->prepared().tail;
        instance_.settling = next->prepared().settling;
        // Its values are the running one's; it starts from them, snapped.
        for (size_t i = 0; i < next->paramCount() && i < current_->paramCount(); ++i)
            if (S::Param* p = next->param(i); p && current_->param(i)) {
                D::ParamBinding::setValue(*p, current_->param(i)->value(), true);
                D::ParamBinding::setReported(*p, D::ParamBinding::reported(*current_->param(i)));
            }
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
            const VoiceSettings& v = current_->prepared().voices;
            if (v.mode) pendingMode_ = static_cast<int>(*v.mode);
            if (v.glideMs) voices_.setGlide(*v.glideMs);
            if (v.bendRange) voices_.setBendRange(*v.bendRange);
            if (v.limit) pendingLimit_ = *v.limit;
        }
        // The files are the new code's now; the old lets go of them.
        bindFiles(*current_);
        if (fading_)
            for (size_t i = 0; i < files_.size(); ++i) fading_->bindFile(i, nullptr);
        crossfade_.start();
        stopped_ = false;
        running_ = current_.get();
        checkBudget();
        if (instrument_) resumeVoices(manual);
    }

    void resumeVoices(bool wasManual) {
        // Restart the voices under the same pedals. Only keys already down
        // at the sostenuto edge may sound before that edge is replayed.
        const bool manual = current_->program().pedalChange() != nullptr;
        const bool latched = manual && pedals_[2] >= 64;
        if (manual) {
            for (int cc : {64, 67})
                if (pedals_[static_cast<size_t>(cc - 64)])
                    sendPedal(cc, pedals_[static_cast<size_t>(cc - 64)]);
            if (latched)
                for (int v = 0; v < voiceCount_; ++v)
                    if (voices_[v].active && caught_[static_cast<size_t>(v)]) startVoice(v, true);
            if (pedals_[2]) sendPedal(66, pedals_[2]);
        } else if (wasManual) {
            voices_.midi(MidiMessage::cc(0, 64, pedals_[0]), *this);
        }
        for (int v = 0; v < voiceCount_; ++v)
            if (voices_[v].active) {
                if (!latched || !caught_[static_cast<size_t>(v)]) startVoice(v, true);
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
        scriptSources_ = static_cast<int>(definition_->code()->sources().size());
    }

    // Source `k` (the meaning's order: the script's, then an instrument's
    // own) for voice v; -1 asks for the value shared by every voice, which a
    // per-voice source does not have.
    double sourceValue(int k, int v) const {
        if (k < scriptSources_) {
            const Generation* g = running_ ? running_ : current_.get();
            const S::Source& s = g->source(static_cast<size_t>(k));
            if (v < 0)
                return definition_->meaning().sources[static_cast<size_t>(k)].perVoice ? 0.0
                                                                                       : s.get(0);
            return s.get(v);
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
    std::array<int, 4> pedals_{};  // CC64..67, excluding portamento
    std::array<bool, kMaxVoices> caught_{};
    Bank bank_{*this};
    int pendingMode_ = -1, pendingLimit_ = -1;
    int endFrame_ = 0;
    NoteValues notes_;
    // Routes, and the generation whose hook is running: its Source members
    // are what they read.
    RouteTable routeTable_;
    Routes routes_{*this};
    const Generation* running_ = nullptr;
    int scriptSources_ = 0;
    bool fadingNow_ = false;
    // block.offline as the audio thread last saw it, for swap()'s prepare.
    std::atomic<bool> offlineNow_{false};
};

}  // namespace supple::suite

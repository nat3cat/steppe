// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The audio-thread core, independent of every plugin SDK.
//
// The CLAP plugin, the offline renderer and the tests all drive this one
// class, so what a test measures and what a host plays are the same code.
// It owns:
//
//   - parameter delivery. Host automation, editor edits and loaded state all
//     reach the processor through update() on the audio thread. Other threads
//     only write the ParamStore; nothing but this class touches the processor
//     while it is active.
//   - sample-accurate events. A host block is split exactly where parameter
//     and note events fall, and where a telemetry frame is due, and nowhere
//     else.
//   - precision. Host buffers may be float or double; the processor always
//     sees double, in place.
//   - bypass, crossfaded and delayed by the processor's current latency.
//   - telemetry, at a fixed rate whatever the event density, only while an
//     editor is open.
//   - a non-finite output guard: a NaN or infinity never reaches the host,
//     whether the processor made it, the host fed it in (bypass passes the
//     input), or a finite double overflowed a float buffer. The block is
//     silenced and the processor and dry history reset instead.
//   - the buses the plugin declares: a sidechain in, aux outputs, each as
//     wide as the main bus; a bus the host left unconnected is silence or
//     discarded.
//   - notes, MIDI, note expressions and per-note modulation in, each at its
//     exact frame; note ends, and a note effect's notes and MIDI, out
//     (NoteOutput), for the host to collect.
//   - smoothing for parameters marked smoothed(ms), per sample, retargeted
//     at each change's exact frame.
//   - output parameters: what the processor reports with setOutput() goes
//     to the store after every block (the editor and get_value read it) and
//     is due for the host about kOutputHz times a second.
//   - rest: whether the host may stop calling until something happens
//     (mayRest), from what came in, the processor's tailSamples(),
//     settleSamples() and busy(), and the engine's own glides and meters.
//   - whether the host renders offline (setOffline), and when the
//     processor's note names changed.
//   - what the editor plays and sees: notes from its keyboard (playNote) and
//     the keys held (in telemetry), only while an editor is open.
//   - the files file() properties name (setProperty): relocated when they
//     have moved, loaded on a worker thread with the processor's
//     loadFile(), and handed to its file() hook at the start of a block.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/Definition.h"
#include "core/Denormals.h"
#include "core/Dsp.h"
#include "core/FileSlots.h"
#include "core/Files.h"
#include "core/ParamValues.h"
#include "core/PropertyStore.h"
#include "core/ProcessorBase.h"
#include "core/Realtime.h"
#include "core/Telemetry.h"
#include "Processor.h"

namespace supple {

// One event for the engine, supplied in time order by whatever drives it.
struct EngineEvent {
    enum class Type : uint8_t { Value, Modulation, Note, Midi, Expression, NoteModulation };
    Type type = Type::Value;
    uint32_t time = 0;   // frame offset within the block
    int index = -1;      // parameter table index, for Value, Modulation and NoteModulation
    double value = 0.0;  // host value; a modulation offset in host units; an expression's value
    NoteEvent note{};    // Note
    MidiMessage midi{};  // Midi
    NoteAddress address{};  // Expression and NoteModulation: the notes it applies to
    NoteExpression::Type expression = NoteExpression::Type::Volume;
};

// One host block's audio. Any pointer may be null where the host connected
// nothing: a missing sidechain is silence, a missing aux output is skipped.
template <class T>
struct AudioBuses {
    const T* const* in = nullptr;         // main input; null for an instrument
    T* const* out = nullptr;              // main output; null for a note effect
    const T* const* sidechain = nullptr;  // [channel]
    T* const* const* aux = nullptr;       // [bus][channel]
};

// Event sources implement `bool next(EngineEvent&)`.
struct NoEvents {
    bool next(EngineEvent&) { return false; }
};

// Host values, shared by the host's main thread, the editor and the audio
// thread. Writes from anywhere but the audio thread are picked up by the
// engine at the start of its next block or flush.
class ParamStore {
  public:
    // Every parameter of `table` at its default. The table outlives this.
    explicit ParamStore(const ParamTable& table)
        : table_(&table),
          count_(table.count()),
          values_(std::make_unique<std::atomic<double>[]>(count_ > 0 ? count_ : 1)),
          dirty_(std::make_unique<std::atomic<bool>[]>(count_ > 0 ? count_ : 1)) {
        resetToDefaults();
    }
    ParamStore(const ParamStore&) = delete;
    ParamStore& operator=(const ParamStore&) = delete;

    size_t count() const { return count_; }
    double get(size_t index) const { return values_[index].load(std::memory_order_relaxed); }

    void set(size_t index, double host) {
        values_[index].store(sanitizeHost(table_->at(index), host), std::memory_order_relaxed);
        dirty_[index].store(true, std::memory_order_release);
        any_.store(true, std::memory_order_release);
    }

    void resetToDefaults() {
        for (size_t i = 0; i < count_; ++i) set(i, hostDefault(table_->at(i)));
    }

    // Engine only.
    void setFromAudio(size_t index, double host) {
        values_[index].store(host, std::memory_order_relaxed);
    }
    template <class Fn>
    void drain(Fn&& fn) {
        if (!any_.exchange(false, std::memory_order_acq_rel)) return;
        for (size_t i = 0; i < count_; ++i)
            if (dirty_[i].exchange(false, std::memory_order_acq_rel)) fn(i);
    }

  private:
    const ParamTable* table_;
    size_t count_;
    std::unique_ptr<std::atomic<double>[]> values_;
    std::unique_ptr<std::atomic<bool>[]> dirty_;
    std::atomic<bool> any_{false};
};

// The processor an engine runs: made from the Definition when it takes one,
// by default otherwise (the tests' probes).
template <class P>
P makeProcessor(const DefinitionPtr& definition) {
    if constexpr (std::is_constructible_v<P, const DefinitionPtr&>) {
        return P(definition);
    } else {
        (void)definition;
        return P();
    }
}

// Generic over the processor so framework tests can drive probes through
// the real engine; everything else uses the product's, as `Engine`.
template <class P>
class BasicEngine {
  public:
    using Processor = P;
    // How often output parameters are offered to the host.
    static constexpr double kOutputHz = 30.0;

    // The plugin `definition` describes; it outlives nothing here.
    explicit BasicEngine(DefinitionPtr definition)
        : definition_(std::move(definition)),
          table_(&definition_->params()),
          propertyList_(&definition_->properties()),
          info_(&definition_->info()),
          processor_(makeProcessor<P>(definition_)),
          store_(*table_),
          properties_(*propertyList_),
          values_(*table_),
          mod_(table_->count(), 0.0),
          modulation_(std::make_unique<std::atomic<double>[]>(table_->count() > 0 ? table_->count() : 1)),
          outputs_(table_->count(), 0.0),
          glides_(std::max<size_t>(1, table_->smoothed().size())),
          glidePointers_(glides_.size(), nullptr),
          moving_(std::make_unique<bool[]>(glides_.size())) {
        for (size_t i = 0; i < table_->count(); ++i) {
            modulation_[i].store(0.0, std::memory_order_relaxed);
            outputs_[i] = table_->at(i).def;
        }
        processor_.bindNoteOutput(&noteOutput_, info_->sendsNotes());
        processor_.bindOutputs(outputs_.data(), table_);
        processor_.bindNoteNamesChanged(&namesChanged_);
        if (propertyList_->fileCount() > 0) files_ = std::make_unique<FileSlots<P>>(*propertyList_);
    }
    BasicEngine(const BasicEngine&) = delete;
    BasicEngine& operator=(const BasicEngine&) = delete;

    const DefinitionPtr& definition() const { return definition_; }

    ParamStore& store() { return store_; }
    const ParamStore& store() const { return store_; }
    // Property values (core/Property.h): set on the main thread, heard by the
    // processor at the start of the next block.
    PropertyStore& properties() { return properties_; }
    const PropertyStore& properties() const { return properties_; }

    // Main thread: sets a property (false when its value is too long). For a
    // file() property, a path that names nothing is first relocated
    // (core/Files.h) -- the property then holds where the file was found --
    // and the file is loaded off the audio thread; `wait` blocks until the
    // processor will have it at its next block, as loading a session or
    // rendering offline wants. Setting what it already holds reloads it,
    // unless it loaded.
    bool setProperty(size_t index, std::string_view value, bool wait = false) {
        if (index >= propertyList_->count()) return false;
        if (!propertyList_->at(index).isFile() || !files_) return properties_.set(index, value);
        std::string path(value);
        if (!path.empty() && !files::exists(path))
            if (std::string found = files::relocate(path); !found.empty()) path = found;
        const bool same = properties_.get(index) == path;
        if (!properties_.set(index, path)) return false;
        if (!same || files_->status(index).state != FileStatus::State::Ready) files_->request(index, path, wait);
        else if (wait) files_->wait();
        return true;
    }
    // Main thread: the user picked this file property's file. Its folder is
    // remembered for relocating others, and any other file property whose
    // file is missing looks there now.
    void fileChosen(size_t index) {
        if (!files_ || index >= propertyList_->count() || !propertyList_->at(index).isFile()) return;
        const std::string folder = files::folderOf(properties_.get(index));
        files::rememberFolder(folder);
        for (size_t i = 0; i < propertyList_->count(); ++i) {
            if (i == index || !propertyList_->at(i).isFile()) continue;
            if (files_->status(i).state != FileStatus::State::Missing) continue;
            if (std::string found = files::relocate(properties_.get(i), {folder}); !found.empty()) setProperty(i, found);
        }
    }
    // What became of a file property's file.
    FileStatus fileStatus(size_t index) const {
        if (!files_ || index >= propertyList_->count() || !propertyList_->at(index).isFile()) return {};
        return files_->status(index);
    }
    // Main thread: until every file asked for so far is loaded.
    void waitForFiles() {
        if (files_) files_->wait();
    }
    Processor& processor() { return processor_; }
    const Processor& processor() const { return processor_; }

    // --- main thread, while inactive -----------------------------------------

    // channelsIn is 0 for an instrument, and both are 0 for a note effect.
    // The sidechain and every aux output are channelsOut wide.
    bool activate(double sampleRate, int maxBlock, int channelsIn, int channelsOut) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        maxBlock_ = std::max(1, maxBlock);
        channelsIn_ = std::max(0, channelsIn);
        channelsOut_ = std::max(0, channelsOut);

        const size_t width = static_cast<size_t>(channelsOut_), frames = static_cast<size_t>(maxBlock_);
        scratch_.assign(width, std::vector<double>(frames, 0.0));
        pointers_.resize(width);
        for (size_t c = 0; c < width; ++c) pointers_[c] = scratch_[c].data();
        sidechain_.assign(info_->sidechain ? width : 0, std::vector<double>(frames, 0.0));
        sidechainPointers_.resize(sidechain_.size());
        for (size_t c = 0; c < sidechain_.size(); ++c) sidechainPointers_[c] = sidechain_[c].data();
        const size_t auxBuses = static_cast<size_t>(info_->auxCount());
        aux_.assign(auxBuses * width, std::vector<double>(frames, 0.0));
        auxChannels_.resize(auxBuses * width);
        auxBuses_.resize(auxBuses);
        for (size_t k = 0; k < aux_.size(); ++k) auxChannels_[k] = aux_[k].data();
        for (size_t b = 0; b < auxBuses; ++b) auxBuses_[b] = auxChannels_.data() + b * width;
        const auto& smoothed = table_->smoothed();
        glideBuffer_.assign(smoothed.size() * static_cast<size_t>(maxBlock_), 0.0);
        for (size_t k = 0; k < smoothed.size(); ++k) {
            const ParamDef& p = table_->at(smoothed[k]);
            glides_[k].smoother.setTime(p.smoothing, sampleRate_);
            glides_[k].log = p.taper == Taper::Log;
            // Settled at a billionth of the range (in log space, a billionth
            // of the value): as soon as a large range as a small one.
            glides_[k].smoother.setPrecision(glides_[k].log ? 1e-9 : 1e-9 * std::max(1.0, p.max - p.min));
            glidePointers_[k] = glideBuffer_.data() + k * static_cast<size_t>(maxBlock_);
        }
        editorNotes_.clear();
        for (auto& off : editorOff_) off.store(0, std::memory_order_relaxed);
        for (auto& k : held_) k = 0;
        // Outputs start from their defaults, for the host and the editor.
        for (uint16_t i : table_->outputs()) {
            outputs_[i] = table_->at(i).def;
            store_.setFromAudio(i, hostDefault(table_->at(i)));
        }
        outputPeriod_ = std::max(1, static_cast<int>(std::lround(sampleRate_ / kOutputHz)));
        outputCountdown_ = outputPeriod_;
        outputsDue_ = false;

        // Every value is read fresh, so any pending store changes are moot.
        store_.drain([](size_t) {});
        for (size_t i = 0; i < table_->count(); ++i) {
            mod_[i] = 0.0;
            modulation_[i].store(0.0, std::memory_order_relaxed);
            refresh(i);
        }
        values_.markAll();
        values_.setInitial(true);
        offlineNow_ = offline_.load(std::memory_order_relaxed);
        processor_.prepare(ProcessSetup{sampleRate_, maxBlock_, channelsOut_, offlineNow_}, values_);
        properties_.deliverAll(
            [this](size_t i, std::string_view value) { processor_.property(propertyList_->at(i).id, value); });
        if (files_) {
            // Loaded for this rate, block size and width before the first block.
            files_->prepare({sampleRate_, maxBlock_, channelsOut_});
            files_->deliverAll(
                [this](size_t i, auto* contents) { processor_.file(propertyList_->at(i).id, contents); });
        }
        retargetGlides(true);
        processor_.update(values_);
        values_.clearChanges();
        voices_.store(processor_.voiceCount(), std::memory_order_relaxed);
        voicesChanged_ = false;

        activeLatency_ = std::max(0, processor_.latencySamples());
        latency_.store(activeLatency_, std::memory_order_relaxed);
        tail_.store(processor_.tailSamples(), std::memory_order_relaxed);
        tailChanged_ = false;
        const int maxLatency = std::max(activeLatency_, processor_.maxLatencySamples());
        bypassDelay_.resize(static_cast<size_t>(channelsOut_));
        for (auto& d : bypassDelay_) d.prepare(maxLatency);
        delayCapacity_ = maxLatency;
        dryLatency_ = activeLatency_;
        bypass_.setTime(10.0, sampleRate_);
        bypass_.set(bypassOn() ? 1.0 : 0.0, true);

        period_ = std::max(1, static_cast<int>(std::lround(sampleRate_ / kTelemetryHz)));
        countdown_ = period_;
        resetPeaks();
        restartWanted_.store(false, std::memory_order_relaxed);
        sent_ = outputs_;
        outputsMoving_ = false;
        heardTransport_ = Transport{};
        due_ = -1;
        wake();
        active_ = true;
        unplayed_ = true;
        return true;
    }

    void deactivate() { active_ = false; }
    bool active() const { return active_; }

    // Telemetry is produced only while this is on: an editor is open.
    void setMetering(bool on) { metering_.store(on, std::memory_order_relaxed); }
    bool metering() const { return metering_.load(std::memory_order_relaxed); }
    // Any thread: the host renders without real-time pressure. Heard at the
    // next activation (setup.offline) and the next block (block.offline).
    void setOffline(bool on) { offline_.store(on, std::memory_order_relaxed); }
    bool offline() const { return offline_.load(std::memory_order_relaxed); }
    TelemetryRing& telemetry() { return telemetry_; }
    // Main thread (the editor's keyboard): a note for the processor, played
    // at the start of the next block on port 0, channel 0, with no note ID.
    // A full queue drops new note-ons; refused note-offs have a per-key mailbox.
    void playNote(int key, double velocity, bool on) {
        if (!info_->takesNotes() || key < 0 || key > 127) return;
        const uint64_t bit = uint64_t{1} << (key & 63);
        if (on && (editorOff_[key >> 6].load(std::memory_order_acquire) & bit)) return;
        if (!editorNotes_.push({static_cast<int16_t>(key), on, static_cast<float>(std::clamp(velocity, 0.0, 1.0))}) && !on)
            editorOff_[key >> 6].fetch_or(bit, std::memory_order_release);
    }

    // Latency reported to the host at the last activation. It may not change
    // until the next one; restartWanted() says when it should.
    int latency() const { return latency_.load(std::memory_order_relaxed); }
    uint32_t tail() const { return tail_.load(std::memory_order_relaxed); }
    double sampleRate() const { return sampleRate_; }
    int channels() const { return channelsOut_; }
    // The processor's voiceCount() as of its last update.
    int voices() const { return voices_.load(std::memory_order_relaxed); }
    // Audio thread: true once after voiceCount() changed while active.
    bool takeVoiceChange() {
        const bool changed = voicesChanged_;
        voicesChanged_ = false;
        return changed;
    }
    // Set when latency moved, or a restart-flagged parameter changed, while
    // active. The caller asks the host to restart; this clears it.
    bool takeRestartRequest() { return restartWanted_.exchange(false, std::memory_order_acq_rel); }
    // Current modulation offset, for an editor to draw. Host units.
    double modulation(size_t index) const { return modulation_[index].load(std::memory_order_relaxed); }
    uint32_t safetyResets() const { return safetyResets_.load(std::memory_order_relaxed); }
    // Audio thread: true once after tailSamples() changed while active, for
    // the caller to tell the host.
    bool takeTailChange() {
        const bool changed = tailChanged_;
        tailChanged_ = false;
        return changed;
    }
    // Audio thread: true once after the processor called noteNamesChanged().
    bool takeNoteNamesChange() {
        const bool changed = namesChanged_;
        namesChanged_ = false;
        return changed;
    }
    // What the processor sent during the last process() or flush(): note
    // ends, and notes and MIDI of its own.
    const NoteOutput& noteOutput() const { return noteOutput_; }
    // Audio thread: keep unaccepted events for frame zero of the next block.
    void deferNotes(int first) {
        for (int i = first; i < noteOutput_.count(); ++i) {
            const auto& e = noteOutput_[i];
            pendingNotes_.push(e.kind, e.note, e.midi, 0);
        }
        noteOutput_.clear();
    }
    // Audio thread: true about kOutputHz times a second while processing,
    // when the caller should tell the host the output parameters' values
    // (the store's) that changed since it last did.
    bool takeOutputsDue() {
        const bool due = outputsDue_;
        outputsDue_ = false;
        return due;
    }

    // Audio thread, after process(): whether the host may leave out the calls
    // that follow until an event, a sound at an input or a change of tempo,
    // with nothing lost: neither what sounds until then nor what would sound
    // after it. Never while an editor or a layer watches, so a display goes
    // down with the sound instead of stopping where it was.
    bool mayRest() const { return resting_; }

    // --- audio thread ----------------------------------------------------------

    // Before process(): the host's count of samples at the block's start, or
    // -1 if it keeps none, for Block::slept.
    void setClock(int64_t samples, int frames) SUPPLE_REALTIME {
        slept_ = resting_ && samples > due_ && due_ >= 0 ? samples - due_ : 0;
        due_ = samples >= 0 ? samples + std::max(0, frames) : -1;
    }

    // Clears every trace of earlier audio, and adopts whatever the store holds
    // now -- a state loaded just before reset() included -- snapped, not
    // glided to, as are changes flushed before the next block: what follows
    // depends only on the current state.
    void reset() SUPPLE_REALTIME {
        if (!active_) return;
        noteOutput_.clear();
        noteOutput_.setOffset(0);
        syncStore();
        processor_.reset();
        for (auto& key : held_) key = 0;
        for (auto& d : bypassDelay_) d.clear();
        bypass_.set(bypassOn() ? 1.0 : 0.0, true);
        reinitialize();
        deferNotes(0);
        unplayed_ = true;
        wake();
    }

    // Parameter events with no audio (CLAP params.flush). Valid active or not.
    template <class Source>
    void flush(Source& events) SUPPLE_REALTIME {
        noteOutput_.clear();
        noteOutput_.setOffset(0);
        syncStore();
        EngineEvent e;
        while (events.next(e)) apply(e);
        commit();
    }

    // The main buses only: an effect's input and output, an instrument's
    // output.
    template <class T, class Source>
    void process(const T* const* in, T* const* out, int frames, Source& events,
                 const Transport* transport = nullptr) SUPPLE_REALTIME {
        AudioBuses<T> io;
        io.in = in;
        io.out = out;
        process(io, frames, events, transport);
    }

    template <class T, class Source>
    void process(const AudioBuses<T>& io, int frames, Source& events,
                 const Transport* transport = nullptr) SUPPLE_REALTIME {
        noteOutput_.clear();
        noteOutput_.setOffset(0);
        if (!active_ || frames <= 0 || (!io.out && channelsOut_ > 0)) return;
        ScopedFlushDenormals noDenormals;
        // Before anything is written: a host may give one buffer for both.
        const bool silent = silentIn(io, frames);
        for (int i = 0; i < pendingNotes_.count(); ++i) {
            const auto& e = pendingNotes_[i];
            noteOutput_.push(e.kind, e.note, e.midi, 0);
        }
        pendingNotes_.clear();
        syncStore();
        offlineNow_ = offline_.load(std::memory_order_relaxed);

        const bool metering = metering_.load(std::memory_order_relaxed);
        if (metering != wasMetering_) {
            wasMetering_ = metering;
            countdown_ = period_;
            resetPeaks();
        }
        if (info_->takesNotes()) {
            EditorNote n;
            while (editorNotes_.pop(n)) {
                EngineEvent note;
                note.type = EngineEvent::Type::Note;
                note.note.type = n.on ? NoteEvent::Type::On : NoteEvent::Type::Off;
                note.note.key = n.key;
                note.note.velocity = n.velocity;
                noteOutput_.setOffset(0);
                apply(note);
            }
            for (int word = 0; word < 2; ++word) {
                const uint64_t off = editorOff_[word].exchange(0, std::memory_order_acq_rel);
                for (int key = 0; key < 64; ++key) {
                    if (!(off & (uint64_t{1} << key))) continue;
                    EngineEvent note;
                    note.type = EngineEvent::Type::Note;
                    note.note.type = NoteEvent::Type::Off;
                    note.note.key = static_cast<int16_t>(word * 64 + key);
                    note.note.velocity = 0;
                    apply(note);
                }
            }
        }

        EngineEvent e;
        bool pending = events.next(e);
        int frame = 0;
        while (frame < frames) {
            while (pending && static_cast<int>(e.time) <= frame) {
                noteOutput_.setOffset(static_cast<uint32_t>(frame));
                apply(e);
                pending = events.next(e);
            }
            commit();
            int end = std::min(frames, frame + maxBlock_);
            if (pending) end = std::min(end, static_cast<int>(e.time));
            if (metering) end = std::min(end, frame + countdown_);
            run(io, frame, end - frame, metering, transport);
            unplayed_ = false;
            if (metering) {
                countdown_ -= end - frame;
                if (countdown_ <= 0) {
                    publish();
                    countdown_ = period_;
                }
            }
            frame = end;
        }
        // Events stamped past the end of the block are kept, not dropped.
        noteOutput_.setOffset(static_cast<uint32_t>(frames - 1));
        while (pending) {
            apply(e);
            pending = events.next(e);
        }
        commit();
        publishOutputs(frames);
        listen(silent, frames, transport);
    }

    // Convenience for tools and tests: one block with no events.
    template <class T>
    void process(const T* const* in, T* const* out, int frames) SUPPLE_REALTIME {
        NoEvents none;
        process(in, out, frames, none, nullptr);
    }

  private:
    bool flagged(size_t i, uint32_t flag) const { return table_->at(i).is(flag); }

    bool bypassOn() const {
        return table_->bypassIndex() >= 0 && values_.atIndex(static_cast<size_t>(table_->bypassIndex())) > 0.5;
    }

    void refresh(size_t i) {
        const ParamDef& p = table_->at(i);
        if (p.isOutput()) return;  // the processor's to report, not to read
        const double host = sanitizeHost(p, store_.get(i) + mod_[i]);
        values_.setIndex(i, toPlain(p, host));
    }

    void syncStore() {
        store_.drain([this](size_t i) {
            refresh(i);
            stirred_ = true;
        });
        // While stopped, activate() delivers every value anyway.
        if (active_ && propertyList_->count() > 0)
            properties_.deliver([this](size_t i, std::string_view value) {
                processor_.property(propertyList_->at(i).id, value);
                stirred_ = true;
            });
        if (active_ && files_) {
            bool delivered = false;
            files_->deliver([this, &delivered](size_t i, auto* contents) {
                processor_.file(propertyList_->at(i).id, contents);
                delivered = true;
            });
            if (delivered) reread();
            stirred_ |= delivered;
        }
    }

    void apply(const EngineEvent& e) {
        using Type = EngineEvent::Type;
        stirred_ = true;
        if (e.type == Type::Note || e.type == Type::Midi || e.type == Type::Expression) {
            if (!active_) return;
            commit();  // a note sees every parameter change stamped before it
            if (e.type == Type::Note) {
                hold(e.note);
                processor_.note(e.note);
            } else if (e.type == Type::Midi) {
                processor_.midi(e.midi);
            } else if (std::isfinite(e.value)) {
                NoteExpression x;
                x.type = e.expression;
                x.address = e.address;
                x.value = e.value;
                processor_.noteExpression(x);
            }
            return;
        }
        if (e.index < 0 || e.index >= static_cast<int>(table_->count())) return;
        const size_t i = static_cast<size_t>(e.index);
        const ParamDef& p = table_->at(i);
        if (p.isOutput()) return;  // read-only: a host has no business setting it
        if (e.type == Type::NoteModulation) {
            if (!active_ || !p.is(pflag::kPolyMod)) return;
            commit();
            NoteModulation m;
            m.address = e.address;
            m.id = p.id;
            m.amount = std::isfinite(e.value) ? e.value : 0.0;
            processor_.noteModulation(m);
            return;
        }
        if (e.type == EngineEvent::Type::Value) {
            store_.setFromAudio(i, sanitizeHost(p, e.value));
        } else {
            if (!p.is(pflag::kModulatable)) return;
            mod_[i] = std::isfinite(e.value) ? e.value : 0.0;
            modulation_[i].store(mod_[i], std::memory_order_relaxed);
        }
        refresh(i);
    }

    // Which keys are down, for the editor's keyboard.
    void hold(const NoteEvent& n) {
        const bool any = n.key < 0 || n.key > 127;
        if (n.type == NoteEvent::Type::On) {
            if (!any && held_[n.key] < 255) ++held_[n.key];
        } else if (any) {
            for (auto& k : held_) k = 0;
        } else if (n.type == NoteEvent::Type::Choke) {
            held_[n.key] = 0;
        } else if (held_[n.key] > 0) {
            --held_[n.key];
        }
    }

    void commit() {
        if (!values_.anyChanged()) return;
        if (active_) {
            if (table_->anyRestart() && !values_.initial()) {
                for (size_t i = 0; i < table_->count(); ++i)
                    if (flagged(i, pflag::kRestart) && values_.changed(table_->at(i).id))
                        restartWanted_.store(true, std::memory_order_release);
            }
            // With no audio since activation or reset() there is nothing to
            // glide from: a change then (a flush before the first block)
            // snaps, so the next render depends only on the values it is
            // given.
            const bool snap = values_.initial() || unplayed_;
            if (table_->bypassIndex() >= 0 &&
                values_.changed(table_->at(static_cast<size_t>(table_->bypassIndex())).id))
                bypass_.set(bypassOn() ? 1.0 : 0.0, snap);
            const auto& smoothed = table_->smoothed();
            for (size_t k = 0; k < smoothed.size(); ++k)
                if (values_.changed(table_->at(smoothed[k]).id)) retarget(k, snap);
            processor_.update(values_);
            reread();
        }
        values_.clearChanges();
    }

    // What the processor reports about itself, after anything that may have
    // changed it: an update, a file.
    void reread() {
        const int voices = processor_.voiceCount();
        if (voices != voices_.load(std::memory_order_relaxed)) {
            voices_.store(voices, std::memory_order_relaxed);
            voicesChanged_ = true;
        }
        const int latency = std::max(0, processor_.latencySamples());
        dryLatency_ = std::min(latency, delayCapacity_);
        if (latency != activeLatency_) restartWanted_.store(true, std::memory_order_release);
        rereadTail();
    }

    // The tail, after an update and after every split: it may follow what
    // the processor hears as it plays (a delay's, the song's tempo).
    void rereadTail() {
        const uint32_t tail = processor_.tailSamples();
        if (tail != tail_.load(std::memory_order_relaxed)) {
            tail_.store(tail, std::memory_order_relaxed);
            tailChanged_ = true;
        }
    }

    // After the processor's reset: its tail may have gone with its history.
    void reinitialize() {
        values_.markAll();
        values_.setInitial(true);
        retargetGlides(true);
        processor_.update(values_);
        values_.clearChanges();
        rereadTail();
    }

    // --- smoothing ------------------------------------------------------------

    struct Glide {
        dsp::Smoother smoother;  // in log space for a log taper
        double target = 0.0;     // plain: what a settled glide reads, exactly
        bool log = false;
        int filled = 0;          // leading buffer frames already holding target
    };

    void retarget(size_t k, bool snap) {
        Glide& g = glides_[k];
        g.target = values_.atIndex(table_->smoothed()[k]);
        g.smoother.set(g.log ? std::log(g.target) : g.target, snap);
        g.filled = 0;
    }
    void retargetGlides(bool snap) {
        for (size_t k = 0; k < table_->smoothed().size(); ++k) retarget(k, snap);
    }

    void fillGlides(int n) {
        for (size_t k = 0; k < table_->smoothed().size(); ++k) {
            Glide& g = glides_[k];
            double* out = glidePointers_[k];
            if (g.smoother.settled()) {
                moving_[k] = false;
                if (g.filled < n) {
                    std::fill(out, out + n, g.target);
                    g.filled = n;
                }
                continue;
            }
            moving_[k] = true;
            g.filled = 0;
            for (int i = 0; i < n; ++i) {
                const double v = g.smoother.next();
                out[i] = g.smoother.settled() ? g.target : g.log ? std::exp(v) : v;
            }
        }
    }

    // --- outputs ----------------------------------------------------------------

    void publishOutputs(int frames) {
        if (table_->outputs().empty()) return;
        for (uint16_t i : table_->outputs()) {
            const ParamDef& p = table_->at(i);
            const double host = sanitizeHost(p, toHost(p, outputs_[i]));
            if (host != store_.get(i)) store_.setFromAudio(i, host);
        }
        // The remainder carries over, so the rate holds whatever the block
        // size; a block longer than a period counts once.
        outputCountdown_ -= frames;
        if (outputCountdown_ <= 0) {
            outputCountdown_ = std::max(1, outputCountdown_ + outputPeriod_);
            offerOutputs();
        }
    }

    // The host is to be told the outputs; whether they still move, by more
    // than a thousandth of their range since it last was.
    void offerOutputs() {
        outputsDue_ = true;
        outputsMoving_ = false;
        for (uint16_t i : table_->outputs()) {
            const ParamDef& p = table_->at(i);
            if (std::fabs(outputs_[i] - sent_[i]) > 1e-3 * (p.max - p.min)) outputsMoving_ = true;
            sent_[i] = outputs_[i];
        }
    }

    // --- rest -------------------------------------------------------------------

    // Something happened: what the processor holds counts from here again.
    void wake() {
        quiet_ = 0;
        stirred_ = false;
        resting_ = false;
    }

    // After a block: how long nothing has come in, and so whether the
    // processor has anything left to do.
    void listen(bool silent, int frames, const Transport* transport) {
        const bool rested = resting_;
        const Transport now = transport ? *transport : Transport{};
        stirred_ |= now.playing != heardTransport_.playing || now.hasTempo != heardTransport_.hasTempo ||
                    now.tempo != heardTransport_.tempo;
        heardTransport_ = now;
        if (stirred_ || channelsOut_ == 0 || processor_.busy() || !silent) {
            wake();
            return;
        }
        quiet_ += frames;
        const int64_t rings = processor_.tailSamples(), settles = processor_.settleSamples();
        resting_ = rings < kForever && settles < kForever &&
                   quiet_ >= std::max(activeLatency_, dryLatency_) + std::max(rings, settles) && !wasMetering_ &&
                   pendingNotes_.count() == 0 && bypass_.settled() && !outputsMoving_ && glidesSettled();
        // The last the host hears of the outputs for now is where they came
        // to rest.
        if (resting_ && !rested && !table_->outputs().empty()) offerOutputs();
    }

    bool glidesSettled() const {
        for (size_t k = 0; k < table_->smoothed().size(); ++k)
            if (!glides_[k].smoother.settled()) return false;
        return true;
    }

    template <class T>
    bool silentIn(const AudioBuses<T>& io, int frames) const {
        const auto silent = [frames](const T* s) {
            for (int i = 0; s && i < frames; ++i)
                if (s[i] != T(0)) return false;
            return true;
        };
        const int inputs = io.in ? std::min(channelsIn_, channelsOut_) : 0;
        for (int c = 0; c < inputs; ++c)
            if (!silent(io.in[c])) return false;
        for (size_t c = 0; io.sidechain && c < sidechain_.size(); ++c)
            if (!silent(io.sidechain[c])) return false;
        return true;
    }

    template <class T>
    void run(const AudioBuses<T>& io, int offset, int n, bool metering, const Transport* transport) {
        const T* const* in = io.in;
        T* const* out = io.out;
        const int inputs = in ? std::min(channelsIn_, channelsOut_) : 0;
        for (int c = 0; c < channelsOut_; ++c) {
            double* s = scratch_[static_cast<size_t>(c)].data();
            if (c < inputs && in[c]) {
                const T* src = in[c] + offset;
                for (int i = 0; i < n; ++i) s[i] = static_cast<double>(src[i]);
                if (metering && c < kMeterChannels) inputPeak_[c] = std::max(inputPeak_[c], peak(s, n));
            } else {
                std::fill(s, s + n, 0.0);
            }
        }

        for (size_t c = 0; c < sidechain_.size(); ++c) {
            double* s = sidechain_[c].data();
            const T* src = io.sidechain ? io.sidechain[c] : nullptr;
            if (src)
                for (int i = 0; i < n; ++i) s[i] = static_cast<double>(src[offset + i]);
            else
                std::fill(s, s + n, 0.0);
        }
        for (auto& a : aux_) std::fill(a.begin(), a.begin() + n, 0.0);

        fillGlides(n);
        Block block;
        block.data = pointers_.data();
        block.channels = channelsOut_;
        block.frames = n;
        block.metering = metering;
        block.offline = offlineNow_;
        block.slept = std::exchange(slept_, 0);
        block.params = table_;
        block.glides = glidePointers_.data();
        block.moving = moving_.get();
        block.sidechain = sidechainPointers_.data();
        block.sidechainConnected = io.sidechain != nullptr;
        block.auxOutputs = static_cast<int>(auxBuses_.size());
        block.auxData = auxBuses_.data();
        if (transport) {
            // Where this split starts, not where the host block did.
            transport_ = *transport;
            if (transport_.playing && transport_.hasTempo && transport_.hasBeats)
                transport_.beats += offset / sampleRate_ * transport_.tempo / 60.0;
            block.transport = &transport_;
        }
        noteOutput_.setOffset(static_cast<uint32_t>(offset));
        processor_.process(block);
        rereadTail();

        // x * 0 is 0 for every finite x and NaN otherwise: one branch per block.
        double probe = 0.0;
        for (int c = 0; c < channelsOut_; ++c) {
            const double* s = scratch_[static_cast<size_t>(c)].data();
            for (int i = 0; i < n; ++i) probe += s[i] * 0.0;
        }
        for (const auto& a : aux_)
            for (int i = 0; i < n; ++i) probe += a[static_cast<size_t>(i)] * 0.0;
        if (!(probe == 0.0)) {
            for (auto& s : scratch_) std::fill(s.begin(), s.begin() + n, 0.0);
            for (auto& a : aux_) std::fill(a.begin(), a.begin() + n, 0.0);
            processor_.reset();
            reinitialize();
            safetyResets_.fetch_add(1, std::memory_order_relaxed);
        }

        writeOutput(io, offset, n, inputs);

        // Again on what the host receives: the dry path carries the host's
        // own input, and a finite double can overflow a float.
        probe = 0.0;
        for (int c = 0; c < channelsOut_; ++c) {
            if (!out[c]) continue;
            const T* d = out[c] + offset;
            for (int i = 0; i < n; ++i) probe += static_cast<double>(d[i]) * 0.0;
        }
        forEachAuxOut(io, [&](T* d) {
            for (int i = 0; i < n; ++i) probe += static_cast<double>(d[offset + i]) * 0.0;
        });
        if (!(probe == 0.0)) {
            for (int c = 0; c < channelsOut_; ++c)
                if (out[c]) std::fill(out[c] + offset, out[c] + offset + n, T(0));
            forEachAuxOut(io, [&](T* d) { std::fill(d + offset, d + offset + n, T(0)); });
            for (auto& d : bypassDelay_) d.clear();
            processor_.reset();
            reinitialize();
            safetyResets_.fetch_add(1, std::memory_order_relaxed);
        }

        if (metering) {
            for (int c = 0; c < std::min(channelsOut_, kMeterChannels); ++c)
                if (out[c]) outputPeak_[c] = std::max(outputPeak_[c], peakOf(out[c] + offset, n));
        }
    }

    // Each connected aux output channel the host gave, with its scratch.
    template <class T, class Fn>
    void forEachAuxOut(const AudioBuses<T>& io, Fn&& fn) {
        if (!io.aux) return;
        for (size_t b = 0; b < auxBuses_.size(); ++b) {
            if (!io.aux[b]) continue;
            for (int c = 0; c < channelsOut_; ++c)
                if (T* d = io.aux[b][c]) fn(d);
        }
    }

    template <class T>
    void writeOutput(const AudioBuses<T>& io, int offset, int n, int inputs) {
        const T* const* in = io.in;
        T* const* out = io.out;
        const size_t width = static_cast<size_t>(channelsOut_);
        const bool hasBypass = table_->bypassIndex() >= 0;
        // The common case: not bypassed, nothing to delay. Straight copy.
        if (!hasBypass || (bypass_.settled() && bypass_.value() == 0.0 && dryLatency_ == 0)) {
            for (int c = 0; c < channelsOut_; ++c) {
                if (!out[c]) continue;
                const double* s = scratch_[static_cast<size_t>(c)].data();
                T* dst = out[c] + offset;
                for (int i = 0; i < n; ++i) dst[i] = static_cast<T>(s[i]);
            }
            for (size_t b = 0; io.aux && b < auxBuses_.size(); ++b)
                for (size_t c = 0; io.aux[b] && c < width; ++c)
                    if (T* d = io.aux[b][c]) {
                        const double* s = aux_[b * width + c].data();
                        for (int i = 0; i < n; ++i) d[offset + i] = static_cast<T>(s[i]);
                    }
            return;
        }
        // The dry delay runs whenever latency is non-zero, bypassed or not,
        // so engaging bypass finds it already holding the right history. Aux
        // outputs have no dry signal: bypass fades them to silence.
        for (int i = 0; i < n; ++i) {
            const double b = bypass_.next();
            for (int c = 0; c < channelsOut_; ++c) {
                double dry = (c < inputs && in[c]) ? static_cast<double>(in[c][offset + i]) : 0.0;
                if (dryLatency_ > 0) dry = bypassDelay_[static_cast<size_t>(c)].process(dry, dryLatency_);
                const double wet = scratch_[static_cast<size_t>(c)][static_cast<size_t>(i)];
                const double y = b == 0.0 ? wet : (b == 1.0 ? dry : wet + (dry - wet) * b);
                if (out[c]) out[c][offset + i] = static_cast<T>(y);
            }
            for (size_t k = 0; io.aux && k < auxBuses_.size(); ++k)
                for (size_t c = 0; io.aux[k] && c < width; ++c)
                    if (T* d = io.aux[k][c]) d[offset + i] = static_cast<T>(aux_[k * width + c][static_cast<size_t>(i)] * (1.0 - b));
        }
    }

    static double peak(const double* s, int n) {
        double p = 0.0;
        for (int i = 0; i < n; ++i) p = std::max(p, std::fabs(s[i]));
        return p;
    }
    template <class T>
    static double peakOf(const T* s, int n) {
        double p = 0.0;
        for (int i = 0; i < n; ++i) p = std::max(p, std::fabs(static_cast<double>(s[i])));
        return p;
    }

    void resetPeaks() {
        for (int c = 0; c < kMeterChannels; ++c) inputPeak_[c] = outputPeak_[c] = 0.0;
    }

    void publish() {
        TelemetryFrame f;
        f.channels = std::min(channelsOut_, kMeterChannels);
        for (int c = 0; c < kMeterChannels; ++c) {
            f.inputPeak[c] = static_cast<float>(inputPeak_[c]);
            f.outputPeak[c] = static_cast<float>(outputPeak_[c]);
        }
        for (int k = 0; k < 128; ++k)
            if (held_[k]) f.keys[k >> 6] |= uint64_t{1} << (k & 63);
        processor_.telemetryTaken();
        telemetry_.push(f);  // full: the editor stalled; this frame is dropped
        resetPeaks();
    }

    DefinitionPtr definition_;
    const ParamTable* table_;
    const PropertyList* propertyList_;
    const PluginInfo* info_;
    Processor processor_;
    ParamStore store_;
    PropertyStore properties_;
    ParamValues values_;
    std::vector<double> mod_;
    std::unique_ptr<std::atomic<double>[]> modulation_;
    std::vector<double> outputs_;  // plain, written by the processor
    int outputPeriod_ = 1600;
    int outputCountdown_ = 1600;
    bool outputsDue_ = false;
    std::vector<double> sent_;  // plain, as the host was last told
    bool outputsMoving_ = false;

    // One per smoothed parameter, at least one.
    std::vector<Glide> glides_;
    std::vector<double*> glidePointers_;
    std::unique_ptr<bool[]> moving_;
    std::vector<double> glideBuffer_;

    double sampleRate_ = 48000.0;
    int maxBlock_ = 512;
    int channelsIn_ = 2;
    int channelsOut_ = 2;
    bool active_ = false;
    bool unplayed_ = false;  // no audio since activation or reset()
    static constexpr int64_t kForever = INT32_MAX;  // as hosts read a tail (CLAP_EXT_TAIL)
    int64_t quiet_ = 0;       // frames since anything came in
    bool stirred_ = false;    // something did, in this block or between blocks
    bool resting_ = false;
    int64_t due_ = -1;   // the host's count where the last block ended
    int64_t slept_ = 0;  // Block::slept for the next one
    Transport heardTransport_;  // the last block's
    std::vector<std::vector<double>> scratch_;
    std::vector<double*> pointers_;
    std::vector<std::vector<double>> sidechain_;  // [channel]
    std::vector<const double*> sidechainPointers_;
    std::vector<std::vector<double>> aux_;  // [bus * width + channel]
    std::vector<double*> auxChannels_;
    std::vector<double* const*> auxBuses_;
    std::atomic<int> voices_{0};
    bool voicesChanged_ = false;

    int activeLatency_ = 0;
    int dryLatency_ = 0;
    int delayCapacity_ = 0;
    std::atomic<int> latency_{0};
    std::atomic<uint32_t> tail_{0};
    bool tailChanged_ = false;
    Transport transport_;
    NoteOutput noteOutput_;
    NoteOutput pendingNotes_;
    std::atomic<bool> restartWanted_{false};
    std::atomic<uint32_t> safetyResets_{0};
    std::vector<dsp::DelayLine> bypassDelay_;
    dsp::Ramp bypass_;

    std::atomic<bool> metering_{false};
    bool wasMetering_ = false;
    std::atomic<bool> offline_{false};
    bool offlineNow_ = false;  // audio thread: offline_ as this block began
    bool namesChanged_ = false;
    int period_ = 400;
    int countdown_ = 400;
    double inputPeak_[kMeterChannels]{};
    double outputPeak_[kMeterChannels]{};
    TelemetryRing telemetry_;
    struct EditorNote {
        int16_t key = 60;
        bool on = true;
        float velocity = 1.0f;
    };
    Ring<EditorNote, 6> editorNotes_;
    std::atomic<uint64_t> editorOff_[2]{};
    uint8_t held_[128]{};
    // Last: its worker stops before anything a load might touch goes.
    std::unique_ptr<FileSlots<P>> files_;
};

using Engine = BasicEngine<product::Processor>;

}  // namespace supple

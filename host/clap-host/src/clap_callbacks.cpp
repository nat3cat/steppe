// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a CLAP plug-in may call in the host: clap_host, the extensions this host offers, and
// the event lists of a block. Callbacks a plug-in may make on its audio thread do not allocate,
// lock or format.
#include <algorithm>
#include <cstring>

#include "clap_backend.h"
#include "clap_thread.h"
#include "midi_output.h"

namespace supple::host {

struct ClapCallbacks {
    static ClapBackend& self(const clap_host_t* h) {
        return *static_cast<ClapBackend*>(h->host_data);
    }
    // Sets a flag for the main thread to find, and tells it.
    static void raise(const clap_host_t* h, std::atomic<bool> ClapBackend::* flag) {
        self(h).*flag = true;
        self(h).signals_.notifyMain();
    }

    // clap_host
    static const void* CLAP_ABI getExtension(const clap_host_t*, const char* id);
    static void CLAP_ABI requestRestart(const clap_host_t* h) {
        self(h).restart_ = true;
        self(h).signals_.notifyMain();
    }
    static void CLAP_ABI requestProcess(const clap_host_t* h) {
        self(h).processRequested_.store(true, std::memory_order_release);
        self(h).signals_.notifyAudio();
        self(h).signals_.notifyMain();
    }
    static void CLAP_ABI requestCallback(const clap_host_t* h) {
        raise(h, &ClapBackend::callbackRequested_);
    }

    // clap.log
    static void CLAP_ABI log(const clap_host_t* h, clap_log_severity severity, const char* msg) {
        static constexpr const char* kNames[] = {
            "debug", "info", "warning", "error", "fatal", "host-misbehaving", "plugin-misbehaving"};
        const char* name = severity >= 0 && severity <= 6 ? kNames[severity] : "log";
        if (tClapAudioThread) {
            ClapBackend::LogLine line{};
            std::size_t n = 0;
            for (const char* part : {"[", name, "] ", msg})
                for (; part && *part && n + 1 < sizeof(line.text); ++part) line.text[n++] = *part;
            line.text[n] = 0;
            self(h).audioLog_.push(line);  // lost when full
        } else {
            self(h).log_.add(std::string("[") + name + "] " + (msg ? msg : ""));
        }
        self(h).signals_.notifyMain();
    }

    // clap.preset-load: its answer to from_location() says whether it worked, this only why not.
    static void CLAP_ABI presetError(const clap_host_t* h, std::uint32_t, const char*, const char*,
                                     std::int32_t, const char* msg) {
        self(h).presetError_ = msg ? msg : "";
    }
    static void CLAP_ABI presetLoaded(const clap_host_t*, std::uint32_t, const char*, const char*) {
    }

    // clap.thread-check
    static bool CLAP_ABI isMainThread(const clap_host_t* h) {
        return std::this_thread::get_id() == self(h).mainThread_ && !tClapAudioThread;
    }
    static bool CLAP_ABI isAudioThread(const clap_host_t*) { return tClapAudioThread; }

    // clap.params
    static void CLAP_ABI paramsRescan(const clap_host_t* h, clap_param_rescan_flags flags) {
        self(h).paramsClear_.clear();  // a rescan re-enables what was cleared before it
        self(h).rescanFlags_.fetch_or(flags);
        raise(h, &ClapBackend::rescanned_);
    }
    static void CLAP_ABI paramsClear(const clap_host_t* h, clap_id id,
                                     clap_param_clear_flags flags) {
        self(h).paramsClear_.push_back({id, flags});
        self(h).signals_.notifyMain();
    }
    static void CLAP_ABI paramsRequestFlush(const clap_host_t* h) {
        self(h).flushRequested_.store(true, std::memory_order_release);
        self(h).signals_.notifyAudio();
        self(h).signals_.notifyMain();
    }

    // clap.state, clap.latency, clap.tail
    static void CLAP_ABI stateMarkDirty(const clap_host_t* h) {
        raise(h, &ClapBackend::stateDirty_);
    }
    static void CLAP_ABI latencyChanged(const clap_host_t* h) {
        raise(h, &ClapBackend::latencyChanged_);
    }
    static void CLAP_ABI tailChanged(const clap_host_t* h) { raise(h, &ClapBackend::tailChanged_); }

    // clap.audio-ports, clap.note-ports, clap.note-name
    static bool CLAP_ABI audioPortsRescanSupported(const clap_host_t*, uint32_t) { return false; }
    static void CLAP_ABI audioPortsRescan(const clap_host_t* h, uint32_t) { requestRestart(h); }
    static uint32_t CLAP_ABI noteDialects(const clap_host_t*) {
        return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    }
    static void CLAP_ABI noteRescan(const clap_host_t*, uint32_t) {}
    static void CLAP_ABI noteNamesChanged(const clap_host_t*) {}

    // clap.timer-support (main thread)
    static bool CLAP_ABI registerTimer(const clap_host_t* h, uint32_t periodMs, clap_id* id) {
        auto& s = self(h);
        *id = s.nextTimer_++;
        s.timers_.push_back(
            {*id, std::max<std::uint32_t>(periodMs, 1),
             std::chrono::steady_clock::now() + std::chrono::milliseconds(periodMs)});
        s.signals_.notifyMain();
        return true;
    }
    static bool CLAP_ABI unregisterTimer(const clap_host_t* h, clap_id id) {
        const auto gone =
            std::erase_if(self(h).timers_, [&](const auto& timer) { return timer.id == id; });
        if (gone) self(h).signals_.notifyMain();
        return gone != 0;
    }

    // clap.gui. The editor lives in a window of the host's, whose owner applies these on its
    // next pass.
    static void CLAP_ABI guiResizeHintsChanged(const clap_host_t*) {}
    static bool CLAP_ABI guiRequestResize(const clap_host_t* h, uint32_t width, uint32_t height) {
        self(h).guiSize_.store((std::uint64_t(width) << 32) | height, std::memory_order_release);
        raise(h, &ClapBackend::guiResize_);
        return true;
    }
    static bool CLAP_ABI guiRequestShow(const clap_host_t* h) {
        raise(h, &ClapBackend::guiShow_);
        return true;
    }
    static bool CLAP_ABI guiRequestHide(const clap_host_t* h) {
        raise(h, &ClapBackend::guiHide_);
        return true;
    }
    static void CLAP_ABI guiClosed(const clap_host_t* h, bool) {
        raise(h, &ClapBackend::guiClosed_);
    }

    // editor-keys: the owner of the editor's window gives them to its shortcuts.
    static void CLAP_ABI editorKey(const clap_host_t* h, uint32_t key, uint32_t modifiers) {
        auto& keys = self(h).editorKeys_;
        if (keys.size() < Instance::EditorRequests::kMaxKeys) keys.push_back({key, modifiers});
        self(h).signals_.notifyMain();
    }

    // clap.posix-fd-support (main thread)
    static bool CLAP_ABI registerFd(const clap_host_t* h, int fd, clap_posix_fd_flags_t flags) {
        auto& fds = self(h).fds_;
        if (std::any_of(fds.begin(), fds.end(), [&](const auto& x) { return x.first == fd; }))
            return false;
        fds.emplace_back(fd, flags);
        self(h).signals_.notifyMain();
        return true;
    }
    static bool CLAP_ABI modifyFd(const clap_host_t* h, int fd, clap_posix_fd_flags_t flags) {
        for (auto& [known, knownFlags] : self(h).fds_)
            if (known == fd) {
                knownFlags = flags;
                self(h).signals_.notifyMain();
                return true;
            }
        return false;
    }
    static bool CLAP_ABI unregisterFd(const clap_host_t* h, int fd) {
        const auto gone = std::erase_if(self(h).fds_, [&](const auto& x) { return x.first == fd; });
        if (gone) self(h).signals_.notifyMain();
        return gone != 0;
    }

    // com.suppleaudio.semantic-params
    static void CLAP_ABI semanticChanged(const clap_host_t* h, uint32_t) {
        raise(h, &ClapBackend::semanticChanged_);
    }

    // The event lists of a block or a flush.
    static uint32_t CLAP_ABI inSize(const clap_input_events_t* list) {
        return static_cast<ClapBackend*>(list->ctx)->eventCount_;
    }
    static const clap_event_header_t* CLAP_ABI inGet(const clap_input_events_t* list,
                                                     uint32_t index) {
        const auto& s = *static_cast<ClapBackend*>(list->ctx);
        return index < s.eventCount_ ? &s.events_[index].header : nullptr;
    }
    static bool CLAP_ABI outTryPush(const clap_output_events_t* list,
                                    const clap_event_header_t* e) {
        if (!e || e->size < sizeof(clap_event_header_t)) return false;
        auto& s = *static_cast<ClapBackend*>(list->ctx);
        if ((!s.sink_ && !s.flushing_) || e->space_id != CLAP_CORE_EVENT_SPACE_ID) return true;
        OutputEvent out{};
        out.time = s.flushing_ ? 0 : e->time;
        out.flags = e->flags;
        switch (e->type) {
            case CLAP_EVENT_PARAM_VALUE: {
                const auto* p = as<clap_event_param_value_t>(e);
                if (!p) return false;
                out.kind = OutputEvent::Kind::ParamValue;
                out.paramId = p->param_id;
                out.value = p->value;
                out.noteId = p->note_id;
                out.port = p->port_index;
                out.channel = p->channel;
                out.key = p->key;
                return push(s, out);
            }
            case CLAP_EVENT_PARAM_GESTURE_BEGIN:
            case CLAP_EVENT_PARAM_GESTURE_END: {
                const auto* g = as<clap_event_param_gesture_t>(e);
                if (!g) return false;
                out.kind = e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN
                               ? OutputEvent::Kind::GestureBegin
                               : OutputEvent::Kind::GestureEnd;
                out.paramId = g->param_id;
                return push(s, out);
            }
            case CLAP_EVENT_NOTE_END: {
                const auto* n = as<clap_event_note_t>(e);
                if (!n) return false;
                out.kind = OutputEvent::Kind::NoteEnd;
                out.noteId = n->note_id;
                out.port = n->port_index;
                out.channel = n->channel;
                out.key = n->key;
                return push(s, out);
            }
            // Note and MIDI output (ADR-0068).
            case CLAP_EVENT_NOTE_ON:
            case CLAP_EVENT_NOTE_OFF:
            case CLAP_EVENT_NOTE_CHOKE:
            case CLAP_EVENT_NOTE_EXPRESSION:
            case CLAP_EVENT_MIDI:
            case CLAP_EVENT_MIDI2:
            case CLAP_EVENT_MIDI_SYSEX:
                return pushNoteOutput(s, e, out);
            default:
                return true;
        }
    }

  private:
    // The event as the type its header names, or null if it is too short for one.
    template <class T>
    static const T* as(const clap_event_header_t* e) {
        return e->size < sizeof(T) ? nullptr : reinterpret_cast<const T*>(e);
    }

    enum class Mapped : std::uint8_t { Malformed, Unsupported, Yes };

    static bool pushNoteOutput(ClapBackend& s, const clap_event_header_t* e,
                               OutputEvent& out) SUPPLE_RT {
        if (s.flushing_) {  // a flush has no block to place it in
            s.idleDropped_.fetch_add(1, std::memory_order_relaxed);
            s.signals_.notifyMain();
            return true;
        }
        switch (mapNoteOutput(e, out)) {
            case Mapped::Malformed:
                return false;
            case Mapped::Unsupported:
                ++s.sink_->unsupported;
                return true;
            case Mapped::Yes:
                break;
        }
        out.time = midiout::blockTime(e->time, s.blockFrames_);
        return push(s, out);
    }

    static Mapped mapNoteOutput(const clap_event_header_t* e, OutputEvent& out) SUPPLE_RT {
        const auto mapped = [](bool ok) { return ok ? Mapped::Yes : Mapped::Unsupported; };
        switch (e->type) {
            case CLAP_EVENT_NOTE_ON:
            case CLAP_EVENT_NOTE_OFF:
            case CLAP_EVENT_NOTE_CHOKE: {
                const auto* n = as<clap_event_note_t>(e);
                if (!n) return Mapped::Malformed;
                const auto kind = e->type == CLAP_EVENT_NOTE_ON    ? OutputEvent::Kind::NoteOn
                                  : e->type == CLAP_EVENT_NOTE_OFF ? OutputEvent::Kind::NoteOff
                                                                   : OutputEvent::Kind::NoteChoke;
                return mapped(midiout::note(kind, n->port_index, n->channel, n->key, n->note_id,
                                            n->velocity, out));
            }
            case CLAP_EVENT_NOTE_EXPRESSION: {
                // Pressure on one key is poly pressure. MIDI 1.0 has no message for the other
                // expressions of a note (tuning, volume, pan, vibrato).
                const auto* x = as<clap_event_note_expression_t>(e);
                if (!x) return Mapped::Malformed;
                out.port = x->port_index;
                out.noteId = x->note_id;
                std::uint8_t amount = 0;
                return mapped(x->expression_id == CLAP_NOTE_EXPRESSION_PRESSURE &&
                              x->port_index >= 0 && x->channel >= 0 && x->channel < 16 &&
                              x->key >= 0 && x->key < 128 && midiout::seven(x->value, amount) &&
                              midiout::shortMessage(static_cast<std::uint8_t>(0xa0 | x->channel),
                                                    static_cast<std::uint8_t>(x->key), amount,
                                                    out));
            }
            case CLAP_EVENT_MIDI: {
                const auto* m = as<clap_event_midi_t>(e);
                if (!m) return Mapped::Malformed;
                out.port = static_cast<std::int16_t>(m->port_index);
                return mapped(m->port_index <= 0x7fff &&
                              midiout::shortMessage(m->data[0], m->data[1], m->data[2], out));
            }
            case CLAP_EVENT_MIDI2: {
                const auto* m = as<clap_event_midi2_t>(e);
                if (!m) return Mapped::Malformed;
                out.port = static_cast<std::int16_t>(m->port_index);
                return mapped(m->port_index <= 0x7fff && midiout::fromUmp(m->data, out));
            }
            default:  // SysEx
                return Mapped::Unsupported;
        }
    }

    static bool push(ClapBackend& s, const OutputEvent& out) SUPPLE_RT {
        if (s.flushing_) {
            const bool kept = s.idleOutputs_.push(out);
            if (!kept) s.idleDropped_.fetch_add(1, std::memory_order_relaxed);
            s.signals_.notifyMain();
            return kept;
        }
        if (s.sink_->count == s.sink_->storage.size()) {
            ++s.sink_->dropped;
            return false;
        }
        s.sink_->storage[s.sink_->count++] = out;
        return true;
    }
};

const void* CLAP_ABI ClapCallbacks::getExtension(const clap_host_t*, const char* id) {
    static constexpr clap_host_log_t kLog = {log};
    static constexpr clap_host_thread_check_t kThreadCheck = {isMainThread, isAudioThread};
    static constexpr clap_host_params_t kParams = {paramsRescan, paramsClear, paramsRequestFlush};
    static constexpr clap_host_state_t kState = {stateMarkDirty};
    static constexpr clap_host_preset_load_t kPresetLoad = {presetError, presetLoaded};
    static constexpr clap_host_latency_t kLatency = {latencyChanged};
    static constexpr clap_host_tail_t kTail = {tailChanged};
    static constexpr clap_host_audio_ports_t kAudioPorts = {audioPortsRescanSupported,
                                                            audioPortsRescan};
    static constexpr clap_host_note_ports_t kNotePorts = {noteDialects, noteRescan};
    static constexpr clap_host_note_name_t kNoteName = {noteNamesChanged};
    static constexpr clap_host_timer_support_t kTimer = {registerTimer, unregisterTimer};
    static constexpr clap_host_gui_t kGui = {guiResizeHintsChanged, guiRequestResize,
                                             guiRequestShow, guiRequestHide, guiClosed};
    static constexpr clap_host_supple_editor_keys_t kEditorKeys = {
        sizeof(clap_host_supple_editor_keys_t), editorKey};
    static constexpr clap_host_supple_semantic_params_t kSemantic = {
        sizeof(clap_host_supple_semantic_params_t), semanticChanged};
    [[maybe_unused]] static constexpr clap_host_posix_fd_support_t kFd = {registerFd, modifyFd,
                                                                          unregisterFd};
    static constexpr std::pair<const char*, const void*> kOffered[] = {
        {CLAP_EXT_LOG, &kLog},
        {CLAP_EXT_THREAD_CHECK, &kThreadCheck},
        {CLAP_EXT_PARAMS, &kParams},
        {CLAP_EXT_STATE, &kState},
        {CLAP_EXT_PRESET_LOAD, &kPresetLoad},
        {CLAP_EXT_PRESET_LOAD_COMPAT, &kPresetLoad},
        {CLAP_EXT_LATENCY, &kLatency},
        {CLAP_EXT_TAIL, &kTail},
        {CLAP_EXT_AUDIO_PORTS, &kAudioPorts},
        {CLAP_EXT_NOTE_PORTS, &kNotePorts},
        {CLAP_EXT_NOTE_NAME, &kNoteName},
        {CLAP_EXT_TIMER_SUPPORT, &kTimer},
        {CLAP_EXT_GUI, &kGui},
#if !defined(_WIN32)
        {CLAP_EXT_POSIX_FD_SUPPORT, &kFd},
#endif
        {CLAP_EXT_SUPPLE_SEMANTIC_PARAMS, &kSemantic},
        {CLAP_EXT_SUPPLE_EDITOR_KEYS, &kEditorKeys},
    };
    for (const auto& [name, table] : kOffered)
        if (!std::strcmp(id, name)) return table;
    return nullptr;
}

void ClapBackend::describeHost() {
    host_.clap_version = CLAP_VERSION;
    host_.host_data = this;
    host_.name = identity_.name.c_str();
    host_.vendor = identity_.vendor.c_str();
    host_.url = identity_.url.c_str();
    host_.version = identity_.version.c_str();
    host_.get_extension = ClapCallbacks::getExtension;
    host_.request_restart = ClapCallbacks::requestRestart;
    host_.request_process = ClapCallbacks::requestProcess;
    host_.request_callback = ClapCallbacks::requestCallback;
    inEvents_ = {this, ClapCallbacks::inSize, ClapCallbacks::inGet};
    outEvents_ = {this, ClapCallbacks::outTryPush};
}

}  // namespace supple::host

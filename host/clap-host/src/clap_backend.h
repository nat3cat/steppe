// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: a CLAP plug-in in this process. The host side of its extensions is in
// clap_callbacks.cpp, a block's way through it in clap_process.cpp.
#pragma once

#include <clap/clap.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "backend.h"
#include "clap_library.h"
#include "pending_edits.h"
#include "supple/base/spsc.h"
#include "supple/clap/editor_keys.h"
#include "supple/clap/semantic_params.h"

namespace supple::host {

class ClapBackend final : public Backend {
  public:
    static Result<std::unique_ptr<ClapBackend>> create(std::shared_ptr<Library> library,
                                                       const std::string& id,
                                                       const HostIdentity& identity,
                                                       Signals& signals, PluginLog& log);
    ~ClapBackend() override;

    Status activate(const Activation& how) override;
    void deactivate() override;
    std::uint32_t latency() const override;
    std::uint32_t tail() const override;
    bool reportsTail() const override { return tail_ != nullptr; }
    bool keyFollowsActivation() const override { return portsActivation_ != nullptr; }

    std::vector<ParamInfo> params() override;
    Result<double> paramValue(std::uint32_t id) override;
    Result<std::string> paramText(std::uint32_t id, double plain) override;
    Result<double> paramFromText(std::uint32_t id, std::string_view text) override;
    Status setParam(std::uint32_t id, double plain) override;

    bool semantic() const override { return semantic_ != nullptr; }
    Result<json::Value> semanticSchema() override;
    Result<std::string> getPatch(bool changedOnly) override;
    Status setPatch(std::string_view json, std::uint32_t mode) override;
    Result<std::string> describe(bool changedOnly) override;
    Result<json::Value> pluginStatus() override;
    Result<json::Value> factoryPatches() override;
    Result<std::vector<NoteNameInfo>> noteNames() override;
    bool traces() const override { return trace_ != nullptr; }
    Status startTrace(std::uint32_t interval, std::uint32_t bins) override;
    Result<json::Value> readTrace() override;
    bool drawsEditor() const override { return picture_ != nullptr; }
    void watchEditor(bool on) override { picture_->watch(plugin_, on); }
    Result<Instance::Picture> drawEditor(
        double scale, std::span<const clap_supple_pointer_input_t> input) override;

    Result<std::vector<std::uint8_t>> saveState() override;
    Status loadState(std::span<const std::uint8_t> bytes) override;
    Status loadPreset(const NativePreset& preset) override;

    bool startProcessing() SUPPLE_RT override;
    void stopProcessing() SUPPLE_RT override;
    Instance::ProcessResult process(const ProcessBlock& block,
                                    OutputEvents* out) SUPPLE_RT override;
    void flushParams() SUPPLE_RT override;
    bool needsAudioFlush() const override { return flushRequested_.load(); }
    void reset() SUPPLE_RT override;
    bool processRequested() const SUPPLE_RT override {
        return processRequested_.load(std::memory_order_acquire);
    }
    bool takeProcessRequest() SUPPLE_RT override {
        return processRequested_.exchange(false, std::memory_order_acq_rel);
    }
    std::uint64_t restsFor() const SUPPLE_RT override {
        return restsFor_.load(std::memory_order_relaxed);
    }

    bool service() override;
    void dropRequests() override;
    Instance::Notifications takeNotifications() override;
    Instance::IdleOutputs takeIdleOutputs() override;
    void collectLog() override;

    bool hasEditor() override;
    Result<Instance::EditorSize> openEditor(NativeWindow parent, double scale,
                                            std::optional<EditorFrame> frame) override;
    Result<Instance::EditorSize> resizeEditor(std::uint32_t width, std::uint32_t height) override;
    Result<Instance::EditorSize> setEditorScale(double scale, double from) override;
    std::optional<EditorFrame> closeEditor() override;
    Instance::EditorRequests takeEditorRequests() override;
    std::vector<std::pair<int, std::uint32_t>> watchedFds() const override { return fds_; }
    void onFd(int fd, std::uint32_t flags) override;
    int nextTimerMs() const override;

    const clap_plugin_t* raw() const override { return plugin_; }

  private:
    friend struct ClapCallbacks;  // clap_callbacks.cpp

    union Event {
        clap_event_header_t header;
        clap_event_note_t note;
        clap_event_param_value_t param;
        clap_event_param_mod_t mod;
        clap_event_midi_t midi;
        clap_event_note_expression_t expression;
    };
    struct LogLine {
        char text[240];
    };
    struct Timer {
        clap_id id;
        std::uint32_t periodMs;
        std::chrono::steady_clock::time_point next;
    };
    // The audio ports of one direction, in the plug-in's order. Each has a full array of
    // channel pointers for every block: the block's channels where it has them, else the
    // port's own, which are silent for an input and never read for an output. The arrays and
    // channels are made at activation.
    struct PortSide {
        std::vector<std::uint32_t> channels;  // of each port
        int main = -1;
        std::vector<clap_audio_buffer_t> buffers;
        std::vector<std::vector<float>> spare;
        std::vector<float*> pointers;
        std::vector<std::size_t> first;  // each port's place in the two above

        void prepare(std::uint32_t maxFrames);
        // The pointers of `port`, one for each of its channels.
        float** channelsOf(std::size_t port) { return pointers.data() + first[port]; }
        float* spareOf(std::size_t port, std::uint32_t channel) SUPPLE_RT {
            return spare[first[port] + channel].data();
        }
    };

    ClapBackend(std::shared_ptr<Library> library, std::string id, const HostIdentity& identity,
                Signals& signals, PluginLog& log);
    void describeHost();  // clap_callbacks.cpp
    template <class T>
    const T* extension(const char* id) const {
        return static_cast<const T*>(plugin_->get_extension(plugin_, id));
    }
    void readExtensions();
    void chooseStereo();
    Status readPorts();
    void readNotePorts();
    // Hands the edits made while inactive to the plug-in, on the main thread.
    void flushInactiveEdits();
    // params.flush with the events in the arena; its output goes to the idle queue.
    void flushEvents() SUPPLE_RT;
    bool addParam(std::uint32_t time, std::uint32_t id, double value) SUPPLE_RT;
    void addEvent(const host::Event& event, std::uint32_t frames) SUPPLE_RT;
    void addNote(const host::Event& event, std::uint32_t time) SUPPLE_RT;
    // Moves queued edits into the arena while `reserve` places stay free.
    void takeQueuedEdits(std::size_t reserve) SUPPLE_RT;
    void connectPorts(const ProcessBlock& block) SUPPLE_RT;
    const clap_event_transport_t* transportOf(const ProcessBlock& block) SUPPLE_RT;

    const std::shared_ptr<Library> library_;
    const std::string id_;
    const HostIdentity identity_;
    const std::thread::id mainThread_ = std::this_thread::get_id();
    clap_host_t host_{};
    const clap_plugin_t* plugin_ = nullptr;
    bool active_ = false;

    const clap_plugin_params_t* params_ = nullptr;
    const clap_plugin_state_t* state_ = nullptr;
    const clap_plugin_preset_load_t* presetLoad_ = nullptr;
    const clap_plugin_latency_t* latency_ = nullptr;
    const clap_plugin_tail_t* tail_ = nullptr;
    const clap_plugin_timer_support_t* timer_ = nullptr;
    const clap_plugin_gui_t* gui_ = nullptr;
    const clap_plugin_posix_fd_support_t* fdSupport_ = nullptr;
    const clap_plugin_note_name_t* noteName_ = nullptr;
    const clap_plugin_audio_ports_activation_t* portsActivation_ = nullptr;
    const clap_plugin_render_t* render_ = nullptr;
    RenderMode mode_ = RenderMode::Realtime;  // what it was last told; every plug-in begins so
    const clap_plugin_supple_semantic_params_t* semantic_ = nullptr;
    const clap_plugin_supple_plugin_status_t* status_ = nullptr;
    const clap_plugin_supple_editor_picture_t* picture_ = nullptr;
    const clap_plugin_supple_trace_t* trace_ = nullptr;

    // What the plug-in asked for or reported, from any thread; service() and the take
    // functions collect it.
    std::atomic<bool> callbackRequested_{false}, processRequested_{false}, flushRequested_{false};
    std::atomic<bool> stateDirty_{false}, latencyChanged_{false}, tailChanged_{false};
    std::atomic<bool> semanticChanged_{false}, rescanned_{false};
    std::atomic<std::uint32_t> rescanFlags_{0};
    std::atomic<bool> guiResize_{false}, guiClosed_{false}, guiShow_{false}, guiHide_{false};
    std::atomic<std::uint64_t> guiSize_{0};  // width above height
    std::atomic<std::uint64_t> restsFor_{0};
    // Main thread only.
    std::vector<Instance::Notifications::ParamClear> paramsClear_;
    std::string presetError_;  // what it said of the preset it could not load
    std::vector<Timer> timers_;
    clap_id nextTimer_ = 1;
    std::vector<std::pair<int, std::uint32_t>> fds_;
    bool editorOpen_ = false;
    std::vector<Instance::EditorKey> editorKeys_;

    SpscRing<LogLine, 256> audioLog_;  // audio thread to main
    PendingEdits edits_;               // main thread to audio

    // The events of one block or flush. Sized at activation; the audio thread never grows it.
    std::vector<Event> events_;
    std::uint32_t eventCount_ = 0;
    std::atomic<std::uint32_t> droppedEvents_{0};
    clap_input_events_t inEvents_{};
    clap_output_events_t outEvents_{};
    OutputEvents* sink_ = nullptr;  // of the block being processed
    std::uint32_t blockFrames_ = 0;
    // The keys that are down, each as it was named when it was struck.
    struct Key {
        std::int32_t port, channel, key, noteId;
        bool letGo = false;  // but a pedal holds it
        // Whether a release names it: -1 names all.
        bool is(const Key& released) const SUPPLE_RT;
    };
    static constexpr std::size_t kMostKeys = 1024;
    std::vector<Key> keysDown_;
    // The channels on which these pedals are down, a bit for each.
    std::uint16_t sustained_ = 0, sostenuto_ = 0;
    void followKeys(const clap_event_header_t& event) SUPPLE_RT;
    // For how long at the block's end it has neither heard nor played anything, if its answer lets
    // the host leave it out from there on, else 0. But for the answer that is a matter of the
    // samples and of where the events are, never of how the time is cut into blocks.
    std::uint64_t mayRest(clap_process_status answer, const ProcessBlock& block,
                          std::uint32_t heardUntil) SUPPLE_RT;
    std::uint32_t delay_ = 0;   // its latency, as it was activated
    std::uint64_t second_ = 0;  // in frames
    // The frames since it last heard something, an event too, and since it was last louder than
    // -120 dBFS.
    std::uint64_t unheardFor_ = 0, quietFor_ = 0;
    // The place in the song, as long as that goes on. A loop and a stop take it back or hold it,
    // which CLAP lets its counter do only with a reset: it counts on from the last block then.
    std::int64_t steadyTime(const ProcessBlock& block) SUPPLE_RT;
    std::int64_t steadyFrom_ = 0;   // the least that the next block may have
    void forgetPlayed() SUPPLE_RT;  // it was reset, and all of this starts over
    // What flushes put out, for the main thread, which never clears the ring. One thread
    // flushes at a time: main while inactive, the audio thread while active.
    SpscRing<OutputEvent, Instance::IdleOutputs::kCapacity> idleOutputs_;
    std::atomic<std::uint64_t> idleDropped_{0};
    bool flushing_ = false;

    PortSide in_, out_;
    int key_ = -1;  // the input port that takes the key
    bool keyActive_ = false;
    bool midiNotes_ = false;  // its note port takes MIDI and no CLAP notes
    clap_event_transport_t transport_{};
};

}  // namespace supple::host

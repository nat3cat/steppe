// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// One plugin instance: what the files beside this one share. Each holds a part
// of the CLAP surface:
//
//   Plugin.cpp        life cycle, process(), redefinition, the extension list
//   PluginPorts.cpp   audio and note ports, voices, latency and tail
//   PluginParams.cpp  parameters, state, presets, render mode, note names
//   PluginGui.cpp     the editor and its host side
//   PluginFactory.cpp the module's entry: which plugins it offers
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <clap/clap.h>
#include <clapwrapper/vst3.h>

#include "core/Definition.h"
#include "core/Engine.h"
#include "core/PresetLibrary.h"
#include "core/StateFormat.h"
#include "plugin/EditBridge.h"
#include "plugin/Layer.h"

#if SUPPLE_WITH_GUI
#include "gui/EditorHost.h"
#include "gui/Gui.h"
#endif

namespace supple::plugin {

using Processor = product::Processor;

#ifdef NDEBUG
inline constexpr bool kDebugBuild = false;
#else
inline constexpr bool kDebugBuild = true;
#endif

// Every entry point whose thread CLAP fixes, for the debug build's checks.
enum class Site : uint8_t {
    Init, Destroy, Activate, Deactivate, StartProcessing, StopProcessing, Reset, Process, OnMainThread,
    ParamsCount, ParamsInfo, ParamsValue, ParamsToText, ParamsFromText, ParamsFlush,
    StateSave, StateLoad, PortsConfig, PortsActivation, Latency, PresetLoad,
    GuiCreate, GuiDestroy, GuiSize, GuiParent, GuiShow, GuiHide, Timer,
    Render, ContextMenu, NoteNames, kCount
};
inline constexpr const char* kSiteNames[] = {
    "init", "destroy", "activate", "deactivate", "start_processing", "stop_processing", "reset", "process",
    "on_main_thread", "params.count", "params.get_info", "params.get_value", "params.value_to_text",
    "params.text_to_value", "params.flush", "state.save", "state.load", "audio-ports-config",
    "audio-ports-activation", "latency.get",
    "preset-load", "gui.create", "gui.destroy", "gui size", "gui.set_parent", "gui.show", "gui.hide",
    "timer-support.on_timer", "render", "context-menu", "note-name"};
static_assert(std::size(kSiteNames) == static_cast<size_t>(Site::kCount));
enum class Thread : uint8_t { Main, Audio, AudioWhileActive };

// What the audio thread finds wrong, logged from the main thread, once each
// per instance.
enum Report : uint32_t {
    kNonFinite = 1u << 0,     // the guard silenced a NaN or infinity
    kNotesDropped = 1u << 1,  // more notes in one block than NoteOutput holds
    kBadBuses = 1u << 2,      // process() without the buses the plugin declared
};

struct Plugin final : StateAccess, Instance
#if SUPPLE_WITH_GUI
    , gui::EditorHost
#endif
{
    clap_plugin_t clap{};
    const clap_host_t* host = nullptr;
    const clap_host_params_t* hostParams = nullptr;
    const clap_host_latency_t* hostLatency = nullptr;
    const clap_host_timer_support_t* hostTimer = nullptr;
    const clap_host_gui_t* hostGui = nullptr;
    const clap_host_tail_t* hostTail = nullptr;
    const clap_host_voice_info_t* hostVoiceInfo = nullptr;
    const clap_host_state_t* hostState = nullptr;
    const clap_host_preset_load_t* hostPresetLoad = nullptr;
    const clap_host_log_t* hostLog = nullptr;
    const clap_host_thread_check_t* hostThreadCheck = nullptr;
    const clap_host_context_menu_t* hostContextMenu = nullptr;
    const clap_host_note_name_t* hostNoteName = nullptr;
    const clap_host_audio_ports_t* hostAudioPorts = nullptr;
    const clap_host_note_ports_t* hostNotePorts = nullptr;
    // The host creates the plugin on its main thread; without thread-check,
    // that is how a debug build knows it.
    std::thread::id mainThread = std::this_thread::get_id();

    // What this instance is. Everything below follows from it.
    DefinitionPtr definition;
    uint32_t magic;  // the state tag
    std::unique_ptr<Engine> engine;
    std::unique_ptr<EditBridge> edits;
    int channels;  // the main bus width: the selected layout's
    bool active = false;
    // The host's say on the sidechain (audio-ports-activation), changed only
    // while inactive: an inactive one is unconnected, whatever buffers it has.
    bool sidechainActive = true;
    int reportedLatency = -1;         // main thread: what the host was last told
    bool restartOutstanding = false;  // main thread
    double editorScale = 1.0;         // main thread: survives editor close and state
    // Each output parameter's value as the host last heard it, by event; its
    // get_value reports the same, so the host's two views never disagree.
    // (The editor reads the store, which follows every block.) Written on
    // the audio thread.
    std::unique_ptr<std::atomic<double>[]> heardOutputs;  // by place in table().outputs()
    bool resendOutputs = true;  // audio thread: after activation, tell the host every value once

    // The preset library (main thread), for a plugin with presets.
    std::unique_ptr<PresetLibrary> presets;
    NoteNames noteNameList;  // main thread: the note names as the host last read them

    // The product's layer (plugin/Layer.h), if it has one, and its timer.
    std::unique_ptr<Layer> layer;
    clap_id layerTimerId = CLAP_INVALID_ID;
    std::atomic<bool> layerCallback{false};
    // What redefine() asked for, applied at the next deactivation.
    DefinitionPtr pendingDefinition;
    bool watching = false;  // main thread: the layer's watch()
    bool applyRestart = false;  // main thread: an apply changed a restart parameter

    explicit Plugin(DefinitionPtr d)
        : definition(std::move(d)),
          magic(state::fourcc(definition->info().stateTag.c_str())),
          engine(std::make_unique<Engine>(definition)),
          edits(std::make_unique<EditBridge>(definition->params().count())),
          channels(definition->info().channels.empty() ? 0 : definition->info().channels.front()) {
        forgetOutputs();
    }
    // Every output at its default, as the host takes it until it hears one.
    void forgetOutputs() {
        heardOutputs = std::make_unique<std::atomic<double>[]>(std::max<size_t>(1, table().outputs().size()));
        for (size_t k = 0; k < table().outputs().size(); ++k)
            heardOutputs[k].store(hostDefault(table().at(table().outputs()[k])), std::memory_order_relaxed);
    }

    const PluginInfo& info() const { return definition->info(); }
    const ParamTable& table() const { return definition->params(); }
    const PropertyList& propertyList() const { return definition->properties(); }

    // --- Instance: what the layer sees (main thread) --------------------------------

    const clap_plugin_t* clapPlugin() const override { return &clap; }
    const clap_host_t* clapHost() const override { return host; }
    const void* hostExtension(const char* id) const override {
        return host && host->get_extension ? host->get_extension(host, id) : nullptr;
    }
    const DefinitionPtr& currentDefinition() const override { return definition; }
    bool isActive() const override { return active; }
    state::Snapshot snapshot() const override;
    void* processor() override { return &engine->processor(); }
    void requestLayerCallback() override {
        layerCallback.store(true, std::memory_order_release);
        requestCallback();
    }
    void log(clap_log_severity severity, std::string_view text) const override {
        const std::string line(text);
        log(severity, line.c_str());
    }
    void rebuildEditor() override;
    void watch(bool on) override {
        if (on && !watching) engine->telemetry().clear();
        watching = on;
        updateMetering();
    }
    using Instance::drawEditor;
    bool drawEditor(double scale, std::span<const PointerInput> input, Picture& picture,
                    std::string& why) override;
    // Telemetry flows while an editor shows or a layer watches.
    void updateMetering();

    // A processor that names keys (Processor::noteNames), playing notes.
    bool namesNotes() const { return NamesNotes<Processor> && info().takesNotes(); }

    // The table index of a parameter the host and the editor may set: an
    // output is read-only. -1 otherwise.
    int editable(uint32_t id) const {
        const int i = table().indexOf(id);
        return i >= 0 && !table().at(static_cast<size_t>(i)).isOutput() ? i : -1;
    }

    // --- diagnostics ---------------------------------------------------------------

    // Main thread.
    void log(clap_log_severity severity, const char* text) const {
        if (hostLog && hostLog->log)
            hostLog->log(host, severity, text);
        else if (kDebugBuild)
            std::fprintf(stderr, "%s: %s\n", info().name.c_str(), text);
    }

    bool onMainThread() const {
        if (hostThreadCheck && hostThreadCheck->is_main_thread) return hostThreadCheck->is_main_thread(host);
        return std::this_thread::get_id() == mainThread;
    }
    // Without thread-check there is no telling: hosts may process on any
    // thread, the main one included.
    bool onAudioThread() const {
        return !(hostThreadCheck && hostThreadCheck->is_audio_thread) || hostThreadCheck->is_audio_thread(host);
    }

    // Debug builds: notes a call on a thread CLAP does not allow, for the
    // main thread to log. Any thread, and real-time safe.
    std::atomic<uint64_t> wrongThreads{0};  // every site seen called wrongly
    uint64_t loggedThreads = 0;             // main thread: those logged
    void expect(Thread thread, Site site) {
        if constexpr (!kDebugBuild) return;
        const bool ok = thread == Thread::Main    ? onMainThread()
                        : thread == Thread::Audio ? onAudioThread()
                        : active                  ? onAudioThread()
                                                  : onMainThread();
        if (ok) return;
        const uint64_t bit = uint64_t{1} << static_cast<unsigned>(site);
        // Nothing is asked of a host destroying the plugin: no callback could
        // reach it.
        if (!(wrongThreads.fetch_or(bit, std::memory_order_acq_rel) & bit) && site != Site::Destroy) requestCallback();
    }

    // What the audio thread found (Report bits), for the main thread to log.
    std::atomic<uint32_t> reports{0};
    uint32_t loggedReports = 0;   // main thread
    uint32_t safetyResetsSeen = 0;  // audio thread
    void report(uint32_t what) {
        if (!(reports.fetch_or(what, std::memory_order_acq_rel) & what)) requestCallback();
    }

    // Main thread: everything noted since the last time, once each.
    void logReports();

    // --- whole edits, note names (main thread) ----------------------------------------

    // One complete edit of parameter i, as a menu item asks for: the host
    // hears a gesture around it, as from the editor.
    void editWhole(size_t i, double hostValue);

    NoteNames currentNoteNames() const;
    // Tells the host when the names moved since it last read them.
    void checkNoteNames();

    // --- state (main thread) -------------------------------------------------------

    double currentEditorScale() const;

    std::vector<uint8_t> save(state::Context context);

    bool load(const uint8_t* data, size_t size, state::Context context);

    // Everything the snapshot holds, for its context: a preset changes the
    // sound and leaves the session (editor size, perProject() properties,
    // which preset is loaded) as it was.
    void apply(const state::Snapshot& snapshot, state::Context context) override;
    void applyValues(const state::Snapshot& snapshot) override;

    // The values and properties; perProject() properties only with `perProject`.
    void applySound(const state::Snapshot& snapshot, bool perProject);

    // Hosts hear that the values moved.
    void afterApply();

    void restoreEditorScale(double scale);

    // The session changed from inside the plugin; the host should save it.
    void markDirty() override {
        if (hostState && hostState->mark_dirty) hostState->mark_dirty(host);
    }

    // --- StateAccess: the preset library's loads are the plugin's own -------------
    std::vector<uint8_t> saveState(state::Context context) override { return save(context); }
    void appendChunks(std::vector<uint8_t>& bytes, const state::Snapshot& s, state::Context context) override {
        if (layer && layer->chunkTag() != 0)
            state::appendChunk(bytes, layer->chunkTag(), layer->saveChunk(s, context));
    }
    bool loadState(const uint8_t* data, size_t size, state::Context context) override {
        if (!load(data, size, context)) return false;
        markDirty();
        return true;
    }

    void createPresets();

    // Reasons for the next on_main_thread, set from any thread.
    std::atomic<bool> callbackRequested{false};
    std::atomic<bool> restartWanted{false};
    std::atomic<bool> flushWanted{false};
    std::atomic<bool> flushRequested{false};
    std::atomic<bool> voicesChanged{false};
    std::atomic<bool> namesChanged{false};

    template <class T>
    T* hostExtension(const char* id) const {
        return host && host->get_extension ? static_cast<T*>(const_cast<void*>(host->get_extension(host, id)))
                                           : nullptr;
    }

    // Any thread.
    void requestCallback() {
        if (!callbackRequested.exchange(true, std::memory_order_acq_rel) && host && host->request_callback)
            host->request_callback(host);
    }

    // Main thread.
    void requestRestart() {
        if (!active || restartOutstanding || !host || !host->request_restart) return;
        restartOutstanding = true;
        host->request_restart(host);
    }

    // Main thread. Asks the host to call process() or flush(), which is where
    // edits reach it -- with the transport stopped, nothing else would.
    void requestFlush() {
        if (flushRequested.exchange(true, std::memory_order_acq_rel)) return;
        if (hostParams && hostParams->request_flush) hostParams->request_flush(host);
    }

    // Audio thread, or main thread while inactive.
    void drainEdits(const clap_output_events_t* out);

    // After the engine ran (audio thread, or main thread while inactive).
    // `frames` is the block length, 0 for a flush.
    void afterAudioWork(const clap_output_events_t* out, uint32_t frames);

    // The note ends the processor reported and, from a note effect, its notes
    // and MIDI. What a full queue refuses goes out with the next block.
    void sendNotes(const clap_output_events_t* out, uint32_t frames);
    // Audio thread. Each output whose value moved since the host last heard
    // it; one the queue refuses is offered again next time.
    void publishOutputs(const clap_output_events_t* out, uint32_t frames);

    // Main thread: parameters whose change requires a restart, compared
    // against the values the active processor was built with.
    bool restartParamsDiffer(const std::vector<double>& hostValues) const;

    // --- redefinition (main thread) ----------------------------------------------------

    bool redefine(DefinitionPtr next) override;

    // While inactive: the pending definition replaces the current one. What
    // the instance holds carries over through the state, by parameter ID and
    // the layer's chunk.
    void swapDefinition();
    // Tells the host about ports the new definition changed.
    void rescanPorts(const PluginInfo& before, int channelsBefore);

#if SUPPLE_WITH_GUI
    std::unique_ptr<gui::Gui> editor;
    bool editorShown = false;  // telemetry flows to it
    clap_id timerId = CLAP_INVALID_ID;
    double platformScale = 1.0;

    // The layer's editor, if it makes one; the automatic one otherwise.
    std::unique_ptr<gui::EditorBase> makeEditor(gui::EditorHost& h);

    // --- gui::EditorHost (main thread) ---------------------------------------
    const Definition& pluginDefinition() const override { return *definition; }
    double value(uint32_t id) const override {
        const int i = table().indexOf(id);
        return i >= 0 ? engine->store().get(static_cast<size_t>(i)) : 0.0;
    }
    double modulation(uint32_t id) const override {
        const int i = table().indexOf(id);
        return i >= 0 ? engine->modulation(static_cast<size_t>(i)) : 0.0;
    }

    void beginEdit(uint32_t id) override;
    void setValue(uint32_t id, double v) override;
    void endEdit(uint32_t id) override;
    std::string_view property(uint32_t id) const override;
    bool setProperty(uint32_t id, std::string_view value) override;
    uint64_t propertiesVersion() const override { return engine->properties().version(); }
    FileStatus fileStatus(uint32_t id) const override {
        const int i = propertyList().indexOf(id);
        return i >= 0 ? engine->fileStatus(static_cast<size_t>(i)) : FileStatus{};
    }
    PresetLibrary* presetLibrary() override { return presets.get(); }

    bool hostPopup(uint32_t param, float x, float y) override;
    bool hostMenu(uint32_t param, gui::HostMenu& menu) override;
    bool performHostMenu(uint32_t param, uint32_t action) override;
    void unusedKey(uint32_t code, uint32_t mods) override;

    void log(gui::LogLevel level, std::string_view message) override;

    void playNote(int key, double velocity, bool on) override;
    bool popTelemetry(TelemetryFrame& frame) override { return engine->telemetry().pop(frame); }
    int latencySamples() const override { return engine->latency(); }
    double sampleRate() const override { return engine->sampleRate(); }

    void startTimer();
    void stopTimer();
    void closeEditor();
#endif
};

inline Plugin* self(const clap_plugin_t* p) { return static_cast<Plugin*>(p->plugin_data); }

// The first input port that is not the main bus.
uint32_t sidechainPort(const PluginInfo& info);
// Whether the plugin reports its voices (CLAP voice-info).
bool voiceInfo(const Plugin& s);

// The extensions the plugin offers, each defined with what it does.
extern const clap_plugin_audio_ports_t kAudioPorts;
extern const clap_plugin_audio_ports_config_t kAudioPortsConfig;
extern const clap_plugin_configurable_audio_ports_t kConfigurablePorts;
extern const clap_plugin_audio_ports_activation_t kPortsActivation;
extern const clap_plugin_note_ports_t kNotePorts;
extern const clap_plugin_voice_info_t kVoiceInfoExt;
extern const clap_plugin_as_vst3_t kAsVst3;
extern const clap_plugin_latency_t kLatency;
extern const clap_plugin_tail_t kTail;
extern const clap_plugin_params_t kParams;
extern const clap_plugin_state_context_t kStateContext;
extern const clap_plugin_preset_load_t kPresetLoad;
extern const clap_plugin_render_t kRenderExt;
extern const clap_plugin_context_menu_t kContextMenu;
extern const clap_plugin_note_name_t kNoteName;
extern const clap_plugin_state_t kState;
extern const clap_plugin_timer_support_t kTimer;
#if SUPPLE_WITH_GUI
extern const clap_plugin_gui_t kGui;
#endif

// A new instance's clap_plugin_t callbacks (Plugin.cpp).
void setCallbacks(clap_plugin_t& clap);

}  // namespace supple::plugin

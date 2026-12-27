// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The CLAP plugin. clap-wrapper builds the VST3 and AUv2 from this same
// object code, so every format has the same parameters, state and sound.
//
// This file translates; it does not decide. Audio, parameters, bypass and
// telemetry belong to Engine (core/Engine.h); the editor's edits to
// EditBridge; text to core/Param.h; state to core/StateFormat.h. What is left
// is the CLAP surface and the threading contract around it:
//
//   main thread   init, activate, state, presets, params info/text, gui,
//                 timers, on_main_thread. Writes only the ParamStore and the
//                 PropertyStore.
//   audio thread  process, reset, and params.flush while active. The only
//                 thread that touches the processor while it is active.
//
// Host-facing requests made from the audio thread (restart, flush retries,
// what goes in the host's log) go through request_callback and are made from
// on_main_thread. A debug build checks every entry point's thread against
// CLAP's rules and logs a host that breaks them.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <type_traits>

#include "core/Realtime.h"
#include "plugin/PluginInstance.h"
#include "plugin/PluginEvents.h"
#include "plugin/TestHooks.h"

namespace supple::plugin {

// --- the instance ---

state::Snapshot Plugin::snapshot() const {
    engine->properties().collect();
    state::Snapshot s(*definition);
    for (size_t i = 0; i < table().count(); ++i) s.host[i] = engine->store().get(i);
    for (size_t i = 0; i < propertyList().count(); ++i) {
        s.property[i] = engine->properties().get(i);
        s.hasProperty[i] = true;
    }
    return s;
}

void Plugin::logReports() {
    const uint32_t found = reports.load(std::memory_order_acquire) & ~loggedReports;
    loggedReports |= found;
    if (found & kNonFinite)
        log(CLAP_LOG_WARNING, "the processor produced a non-finite sample (NaN or infinity): the block was "
                              "silenced and the processor reset");
    if (found & kNotesDropped)
        log(CLAP_LOG_WARNING, "more notes and MIDI in one block than the plugin can send: the rest were dropped");
    if (found & kBadBuses)
        log(CLAP_LOG_HOST_MISBEHAVING, "process() was called without the audio buses the plugin declared, or "
                                       "with one narrower than the selected layout");
    const uint64_t threads = wrongThreads.load(std::memory_order_acquire) & ~loggedThreads;
    loggedThreads |= threads;
    for (size_t k = 0; k < static_cast<size_t>(Site::kCount); ++k) {
        if (!(threads & (uint64_t{1} << k))) continue;
        char text[160];
        std::snprintf(text, sizeof(text), "%s was called on a thread CLAP does not allow for it", kSiteNames[k]);
        log(CLAP_LOG_HOST_MISBEHAVING, text);
    }
}

void Plugin::drainEdits(const clap_output_events_t* out) {
    flushRequested.store(false, std::memory_order_release);
    if (!out) return;
    const bool delivered = edits->drain([&](EditBridge::Kind kind, size_t i) {
        const uint32_t id = table().at(i).id;
        if (kind == EditBridge::Kind::Value) {
            const auto e = valueEvent(id, engine->store().get(i), 0);
            return out->try_push(out, &e.header);
        }
        auto e = outEvent<clap_event_param_gesture_t>(
            kind == EditBridge::Kind::Begin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END, 0);
        e.param_id = id;
        return out->try_push(out, &e.header);
    });
    if (!delivered) {
        // request_flush is forbidden on the audio thread; ask from main.
        flushWanted.store(true, std::memory_order_release);
        requestCallback();
    }
}

void Plugin::afterAudioWork(const clap_output_events_t* out, uint32_t frames) {
    if (engine->properties().needsCollection()) requestCallback();
    if (engine->takeRestartRequest()) {
        restartWanted.store(true, std::memory_order_release);
        requestCallback();
    }
    // Only ever set while active, so this is the audio thread, as the
    // tail extension requires.
    if (engine->takeTailChange() && hostTail && hostTail->changed) hostTail->changed(host);
    if (engine->takeVoiceChange()) {  // voice_info.changed is main-thread only
        voicesChanged.store(true, std::memory_order_release);
        requestCallback();
    }
    if (engine->takeNoteNamesChange() && namesNotes()) {  // so is note_name.changed
        namesChanged.store(true, std::memory_order_release);
        requestCallback();
    }
    if (const uint32_t resets = engine->safetyResets(); resets != safetyResetsSeen) {
        safetyResetsSeen = resets;
        report(kNonFinite);
    }
    sendNotes(out, frames);
    // Outputs last: stamped at the block's final frame, after every note
    // end, since the host's list must stay in time order.
    if (engine->takeOutputsDue()) publishOutputs(out, frames);
}

void Plugin::sendNotes(const clap_output_events_t* out, uint32_t frames) {
    const NoteOutput& sent = engine->noteOutput();
    if (sent.dropped() > 0) report(kNotesDropped);
    int delivered = 0;
    for (; out && delivered < sent.count(); ++delivered) {
        const NoteOutput::Entry& entry = sent[delivered];
        const uint32_t time = frames ? std::min(entry.time, frames - 1) : 0;
        if (entry.kind == NoteOutput::Kind::Midi) {
            auto e = outEvent<clap_event_midi_t>(CLAP_EVENT_MIDI, time);
            std::memcpy(e.data, entry.midi.data, 3);
            if (!out->try_push(out, &e.header)) break;
            continue;
        }
        // A note end names the note as it arrived, on the input port; the
        // processor's own notes leave on the output port.
        const NoteEvent& n = entry.note;
        const bool end = entry.kind == NoteOutput::Kind::End;
        auto e = outEvent<clap_event_note_t>(end                              ? CLAP_EVENT_NOTE_END
                                             : n.type == NoteEvent::Type::On  ? CLAP_EVENT_NOTE_ON
                                             : n.type == NoteEvent::Type::Off ? CLAP_EVENT_NOTE_OFF
                                                                              : CLAP_EVENT_NOTE_CHOKE,
                                             time);
        e.note_id = n.noteId;
        e.port_index = end ? n.port : 0;
        e.channel = n.channel;
        e.key = n.key;
        e.velocity = end ? 0.0 : std::clamp(n.velocity, 0.0, 1.0);
        if (!out->try_push(out, &e.header)) break;
    }
    engine->deferNotes(delivered);
}

void Plugin::publishOutputs(const clap_output_events_t* out, uint32_t frames) {
    if (!out) return;
    for (size_t k = 0; k < table().outputs().size(); ++k) {
        const size_t i = table().outputs()[k];
        const double v = engine->store().get(i);
        if (!resendOutputs && v == heardOutputs[k].load(std::memory_order_relaxed)) continue;
        const auto e = valueEvent(table().at(i).id, v, frames ? frames - 1 : 0);
        if (out->try_push(out, &e.header)) heardOutputs[k].store(v, std::memory_order_relaxed);
        else return;  // the rest next time, the resend included
    }
    resendOutputs = false;
}

bool Plugin::redefine(DefinitionPtr next) {
    if (!next || next->info().id != info().id || next->info().stateTag != info().stateTag ||
        !next->problems().empty())
        return false;
    pendingDefinition = std::move(next);
    if (!active) swapDefinition();
    else requestRestart();  // the swap happens as the host deactivates
    return true;
}

void Plugin::rescanPorts(const PluginInfo& before, int channelsBefore) {
    const PluginInfo& after = info();
    const bool ports = before.kind != after.kind || before.sidechain != after.sidechain ||
                       before.auxOutputs != after.auxOutputs || before.channels != after.channels ||
                       channels != channelsBefore;
    if (ports) sidechainActive = true;  // the host sets it again after the rescan
    if (ports && hostAudioPorts && hostAudioPorts->rescan) {
        const uint32_t flags = CLAP_AUDIO_PORTS_RESCAN_NAMES | CLAP_AUDIO_PORTS_RESCAN_FLAGS |
                               CLAP_AUDIO_PORTS_RESCAN_CHANNEL_COUNT | CLAP_AUDIO_PORTS_RESCAN_PORT_TYPE |
                               CLAP_AUDIO_PORTS_RESCAN_IN_PLACE_PAIR | CLAP_AUDIO_PORTS_RESCAN_LIST;
        hostAudioPorts->rescan(host, flags);
    }
    if ((before.takesNotes() != after.takesNotes() || before.sendsNotes() != after.sendsNotes()) && hostNotePorts &&
        hostNotePorts->rescan)
        hostNotePorts->rescan(host, CLAP_NOTE_PORTS_RESCAN_ALL);
}

void Plugin::swapDefinition() {
    DefinitionPtr next = std::move(pendingDefinition);
    pendingDefinition.reset();
    if (!next || next == definition) return;
    const std::vector<uint8_t> carried = save(state::Context::Project);
    const PluginInfo before = info();
    const int channelsBefore = channels;
    const bool offline = engine->offline();
    definition = std::move(next);
    engine = std::make_unique<Engine>(definition);
    engine->setOffline(offline);
    edits = std::make_unique<EditBridge>(table().count());
    forgetOutputs();
    resendOutputs = true;
    if (!info().offers(channels)) channels = info().channels.empty() ? 0 : info().channels.front();
    presets.reset();
    createPresets();
    if (!load(carried.data(), carried.size(), state::Context::Project))
        log(CLAP_LOG_WARNING, "the state did not carry over to the new definition: it starts from its defaults");
    if (hostParams && hostParams->rescan) hostParams->rescan(host, CLAP_PARAM_RESCAN_ALL);
    rescanPorts(before, channelsBefore);
    if (namesNotes() && !hostNoteName) hostNoteName = hostExtension<const clap_host_note_name_t>(CLAP_EXT_NOTE_NAME);
    checkNoteNames();
    // The editor shows the old table: a new one for the new, at the same
    // scale if the host agrees to the size.
    rebuildEditor();
    updateMetering();
    if (layer) layer->redefined();
}

constexpr uint32_t kLayerTimerMs = 33;  // ~30 Hz layer ticks

// --- lifecycle ---------------------------------------------------------------------------------

bool CLAP_ABI pluginInit(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->hostParams = s->hostExtension<const clap_host_params_t>(CLAP_EXT_PARAMS);
    s->hostLatency = s->hostExtension<const clap_host_latency_t>(CLAP_EXT_LATENCY);
    s->hostTimer = s->hostExtension<const clap_host_timer_support_t>(CLAP_EXT_TIMER_SUPPORT);
    s->hostGui = s->hostExtension<const clap_host_gui_t>(CLAP_EXT_GUI);
    s->hostTail = s->hostExtension<const clap_host_tail_t>(CLAP_EXT_TAIL);
    s->hostVoiceInfo = s->hostExtension<const clap_host_voice_info_t>(CLAP_EXT_VOICE_INFO);
    s->hostState = s->hostExtension<const clap_host_state_t>(CLAP_EXT_STATE);
    s->hostPresetLoad = s->hostExtension<const clap_host_preset_load_t>(CLAP_EXT_PRESET_LOAD);
    if (!s->hostPresetLoad) s->hostPresetLoad = s->hostExtension<const clap_host_preset_load_t>(CLAP_EXT_PRESET_LOAD_COMPAT);
    s->hostLog = s->hostExtension<const clap_host_log_t>(CLAP_EXT_LOG);
    s->hostThreadCheck = s->hostExtension<const clap_host_thread_check_t>(CLAP_EXT_THREAD_CHECK);
    s->expect(Thread::Main, Site::Init);
    s->hostContextMenu = s->hostExtension<const clap_host_context_menu_t>(CLAP_EXT_CONTEXT_MENU);
    if (!s->hostContextMenu)
        s->hostContextMenu = s->hostExtension<const clap_host_context_menu_t>(CLAP_EXT_CONTEXT_MENU_COMPAT);
    if (s->namesNotes()) s->hostNoteName = s->hostExtension<const clap_host_note_name_t>(CLAP_EXT_NOTE_NAME);
    s->hostAudioPorts = s->hostExtension<const clap_host_audio_ports_t>(CLAP_EXT_AUDIO_PORTS);
    s->hostNotePorts = s->hostExtension<const clap_host_note_ports_t>(CLAP_EXT_NOTE_PORTS);
    s->createPresets();
    s->layer = product::makeLayer(*s);
    if (s->layer && s->hostTimer && s->hostTimer->register_timer) {
        clap_id id = CLAP_INVALID_ID;
        if (s->hostTimer->register_timer(s->host, kLayerTimerMs, &id)) s->layerTimerId = id;
    }
    return true;
}

void CLAP_ABI pluginDestroy(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::Destroy);
    if (s->layerTimerId != CLAP_INVALID_ID && s->hostTimer && s->hostTimer->unregister_timer)
        s->hostTimer->unregister_timer(s->host, s->layerTimerId);
    s->layerTimerId = CLAP_INVALID_ID;
    s->layer.reset();  // first: it may reach the rest until it goes
#if SUPPLE_WITH_GUI
    // A host should destroy the editor first; not all do, and a timer left
    // pointing at freed memory is not survivable.
    s->closeEditor();
#endif
    delete s;
}

bool CLAP_ABI pluginActivate(const clap_plugin_t* p, double sampleRate, uint32_t, uint32_t maxFrames) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::Activate);
    if (!s->engine->activate(sampleRate, static_cast<int>(std::max<uint32_t>(1, maxFrames)),
                             s->info().audioInput() ? s->channels : 0, s->channels))
        return false;
    const int latency = s->engine->latency();
    // Telling the host during activate() is the only time it is allowed.
    if (s->reportedLatency >= 0 && latency != s->reportedLatency && s->hostLatency && s->hostLatency->changed)
        s->hostLatency->changed(s->host);
    s->reportedLatency = latency;
    s->restartOutstanding = false;
    // Whatever the host heard before, it hears each output again.
    s->resendOutputs = true;
    s->restartWanted.store(false, std::memory_order_relaxed);
    s->active = true;
    if (s->layer) s->layer->activated();
    return true;
}

void CLAP_ABI pluginDeactivate(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::Deactivate);
    s->engine->deactivate();
    s->active = false;
    // A redefinition waits for this: parameters change only while inactive.
    if (s->pendingDefinition) s->swapDefinition();
    if (s->layer) s->layer->deactivated();
}

bool CLAP_ABI pluginStartProcessing(const clap_plugin_t* p) SUPPLE_REALTIME {
    self(p)->expect(Thread::Audio, Site::StartProcessing);
    return true;
}
void CLAP_ABI pluginStopProcessing(const clap_plugin_t* p) SUPPLE_REALTIME {
    self(p)->expect(Thread::Audio, Site::StopProcessing);
}

void CLAP_ABI pluginReset(const clap_plugin_t* p) SUPPLE_REALTIME {
    self(p)->expect(Thread::Audio, Site::Reset);
    self(p)->engine->reset();
}

template <class T>
T* const* channelsOf(const clap_audio_buffer_t& b) {
    if constexpr (std::is_same_v<T, float>) return b.data32;
    else return b.data64;
}

// Hands the engine every bus the host connected, in one precision. False
// when the host broke the ports' contract.
template <class T, class Source>
bool processAs(Plugin* s, const clap_process_t* process, Source& events, const Transport* t) SUPPLE_REALTIME {
    const PluginInfo& info = s->info();
    const uint32_t width = static_cast<uint32_t>(s->channels);
    AudioBuses<T> io;
    clap_audio_buffer_t& out = process->audio_outputs[0];
    io.out = channelsOf<T>(out);
    if (info.audioInput()) {
        const clap_audio_buffer_t& in = process->audio_inputs[0];
        if (in.channel_count < width || !channelsOf<T>(in)) return false;
        io.in = channelsOf<T>(in);
    }
    // A bus the host left unconnected or deactivated, or narrower than it
    // was told, is silence in and nowhere out.
    if (info.sidechain && s->sidechainActive) {
        if (sidechainPort(info) < process->audio_inputs_count) {
            const clap_audio_buffer_t& sc = process->audio_inputs[sidechainPort(info)];
            if (sc.channel_count >= width) io.sidechain = channelsOf<T>(sc);
        }
    }
    // Aux buses beyond what fits here are left untouched (and silent).
    constexpr uint32_t kMaxAux = 64;
    T* const* aux[kMaxAux] = {};
    const uint32_t auxCount = std::min(static_cast<uint32_t>(info.auxCount()), kMaxAux);
    if (auxCount > 0) {
        for (uint32_t k = 0; k < auxCount; ++k) {
            if (1 + k >= process->audio_outputs_count) break;
            clap_audio_buffer_t& bus = process->audio_outputs[1 + k];
            bus.constant_mask = 0;
            if (bus.channel_count >= width) aux[k] = channelsOf<T>(bus);
        }
        io.aux = aux;
    }
    s->engine->process(io, static_cast<int>(process->frames_count), events, t);
    return true;
}

clap_process_status CLAP_ABI pluginProcess(const clap_plugin_t* p, const clap_process_t* process) SUPPLE_REALTIME {
    Plugin* s = self(p);
    s->expect(Thread::Audio, Site::Process);
    ClapEvents events(s->table(), s->info().takesNotes(), process->in_events);
    // Edits first, so the host records them in the block that plays them.
    s->drainEdits(process->out_events);

    Transport transport;
    if (process->transport) transport = transportOf(*process->transport);
    const Transport* t = process->transport ? &transport : nullptr;
    s->engine->setClock(process->steady_time, static_cast<int>(process->frames_count));

    if (s->info().noteEffect()) {
        // Notes in, notes out, no audio: still split at every event.
        AudioBuses<double> none;
        s->engine->process(none, static_cast<int>(process->frames_count), events, t);
    } else if (process->audio_outputs_count < 1 || (s->info().audioInput() && process->audio_inputs_count < 1)) {
        s->report(kBadBuses);
        s->engine->flush(events);
    } else {
        clap_audio_buffer_t& out = process->audio_outputs[0];
        // Bus widths are fixed by the selected configuration and activate();
        // a mismatch is a host contract violation, not a cue to reallocate.
        if (static_cast<int>(out.channel_count) < s->channels) {
            s->report(kBadBuses);
            return CLAP_PROCESS_ERROR;
        }
        // Every sample is written, and nothing establishes that they are
        // equal: a stale hint would have the host read sample 0 throughout.
        out.constant_mask = 0;
        // The ports require one precision throughout; mixed is refused.
        bool ok = true;
        if (out.data32)
            ok = processAs<float>(s, process, events, t);
        else if (out.data64)
            ok = processAs<double>(s, process, events, t);
        else
            s->engine->flush(events);
        if (!ok) {
            s->report(kBadBuses);
            return CLAP_PROCESS_ERROR;
        }
    }
    s->afterAudioWork(process->out_events, process->frames_count);
    // Not CLAP_PROCESS_TAIL: a host would stop once nothing sounds, with a
    // compressor's gain still on its way back. The engine knows when both are
    // over.
    return s->engine->mayRest() ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
}

const void* CLAP_ABI pluginExtension(const clap_plugin_t* p, const char* id) {
    const Plugin& s = *self(p);
    const PluginInfo& info = s.info();
    if (s.layer)
        if (const void* own = s.layer->extension(id)) return own;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (info.sidechain && (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS_ACTIVATION) ||
                           !std::strcmp(id, CLAP_EXT_AUDIO_PORTS_ACTIVATION_COMPAT)))
        return &kPortsActivation;
    if (info.audioOutput()) {
        if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS_CONFIG)) return &kAudioPortsConfig;
        if (!std::strcmp(id, CLAP_EXT_CONFIGURABLE_AUDIO_PORTS) ||
            !std::strcmp(id, CLAP_EXT_CONFIGURABLE_AUDIO_PORTS_COMPAT))
            return &kConfigurablePorts;
    }
    if ((info.takesNotes() || info.sendsNotes()) && !std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (voiceInfo(s) && !std::strcmp(id, CLAP_EXT_VOICE_INFO)) return &kVoiceInfoExt;
    if (info.takesNotes() && !std::strcmp(id, CLAP_PLUGIN_AS_VST3)) return &kAsVst3;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, CLAP_EXT_STATE_CONTEXT)) return &kStateContext;
    if (info.presets && (!std::strcmp(id, CLAP_EXT_PRESET_LOAD) || !std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT)))
        return &kPresetLoad;
    if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kLatency;
    if (!std::strcmp(id, CLAP_EXT_TAIL)) return &kTail;
    if (Processor::kOfflineMode && !std::strcmp(id, CLAP_EXT_RENDER)) return &kRenderExt;
    if (!std::strcmp(id, CLAP_EXT_CONTEXT_MENU) || !std::strcmp(id, CLAP_EXT_CONTEXT_MENU_COMPAT)) return &kContextMenu;
    if (s.namesNotes() && !std::strcmp(id, CLAP_EXT_NOTE_NAME)) return &kNoteName;
#if SUPPLE_WITH_GUI
    if (!std::strcmp(id, CLAP_EXT_GUI)) return &kGui;
    if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kTimer;
#else
    if (s.layer && !std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kTimer;
#endif
    return nullptr;
}

void CLAP_ABI pluginOnMainThread(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::OnMainThread);
    s->callbackRequested.store(false, std::memory_order_release);
    s->engine->properties().collect();
    s->logReports();
    if (s->restartWanted.exchange(false, std::memory_order_acq_rel)) s->requestRestart();
    if (s->namesChanged.exchange(false, std::memory_order_acq_rel)) s->checkNoteNames();
    if (s->voicesChanged.exchange(false, std::memory_order_acq_rel) && s->hostVoiceInfo && s->hostVoiceInfo->changed)
        s->hostVoiceInfo->changed(s->host);
    if (s->flushWanted.exchange(false, std::memory_order_acq_rel)) {
        s->flushRequested.store(false, std::memory_order_release);
        s->requestFlush();
    }
    if (s->layer && s->layerCallback.exchange(false, std::memory_order_acq_rel)) s->layer->onMainThread();
}

void setCallbacks(clap_plugin_t& clap) {
    clap.init = pluginInit;
    clap.destroy = pluginDestroy;
    clap.activate = pluginActivate;
    clap.deactivate = pluginDeactivate;
    clap.start_processing = pluginStartProcessing;
    clap.stop_processing = pluginStopProcessing;
    clap.reset = pluginReset;
    clap.process = pluginProcess;
    clap.get_extension = pluginExtension;
    clap.on_main_thread = pluginOnMainThread;
}

Layer* Layer::of(const clap_plugin_t* plugin) {
    return plugin && plugin->plugin_data ? self(plugin)->layer.get() : nullptr;
}

}  // namespace supple::plugin

supple::gui::EditorHost* supple_test_editor_host(const clap_plugin_t* plugin) {
#if SUPPLE_WITH_GUI
    return plugin ? supple::plugin::self(plugin) : nullptr;
#else
    (void)plugin;
    return nullptr;
#endif
}

void supple_test_set_metering(const clap_plugin_t* plugin, bool on) {
    if (plugin) supple::plugin::self(plugin)->engine->setMetering(on);
}

uint64_t supple_test_wrong_threads(const clap_plugin_t* plugin) {
    return plugin ? supple::plugin::self(plugin)->wrongThreads.load() : 0;
}

uint32_t supple_test_reports(const clap_plugin_t* plugin) {
    return plugin ? supple::plugin::self(plugin)->reports.load() : 0;
}

bool supple_test_offline(const clap_plugin_t* plugin) {
    return plugin && supple::plugin::self(plugin)->engine->offline();
}

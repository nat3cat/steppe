// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The ports a host sees: the audio buses and their widths, the note ports, the
// voices, latency and tail.
#include <cstdio>
#include <cstring>

#include "plugin/PluginInstance.h"

namespace supple::plugin {

// --- audio ports ----------------------------------------------------------------------

// Inputs: the main bus (an effect), then the sidechain. Outputs: the main bus
// (all but a note effect), then each aux output. Every port is as wide as the
// selected layout. IDs are stable: main 0, sidechain 1, aux k is 1 + k.
uint32_t inputPorts(const PluginInfo& info) {
    return (info.audioInput() ? 1u : 0u) + (info.sidechain ? 1u : 0u);
}
uint32_t outputPorts(const PluginInfo& info) {
    return info.audioOutput() ? 1u + static_cast<uint32_t>(info.auxCount()) : 0u;
}
uint32_t sidechainPort(const PluginInfo& info) { return info.audioInput() ? 1u : 0u; }  // its input index

const char* portType(int channels) {
    return channels == 1 ? CLAP_PORT_MONO : channels == 2 ? CLAP_PORT_STEREO : nullptr;
}

bool portExists(const PluginInfo& info, bool isInput, uint32_t index) {
    return index < (isInput ? inputPorts(info) : outputPorts(info));
}

uint32_t CLAP_ABI portsCount(const clap_plugin_t* p, bool isInput) {
    return isInput ? inputPorts(self(p)->info()) : outputPorts(self(p)->info());
}

bool CLAP_ABI portsGet(const clap_plugin_t* p, uint32_t index, bool isInput, clap_audio_port_info_t* out) {
    const PluginInfo& info = self(p)->info();
    if (!portExists(info, isInput, index)) return false;
    const int channels = self(p)->channels;
    const bool main = isInput ? info.audioInput() && index == 0 : index == 0;
    std::memset(out, 0, sizeof(*out));
    if (isInput) {
        out->id = main ? 0 : 1;
        std::snprintf(out->name, sizeof(out->name), "%s", main ? "Input" : "Sidechain");
    } else {
        out->id = index;
        std::snprintf(out->name, sizeof(out->name), "%s", main ? "Output" : info.auxOutputs[index - 1].c_str());
    }
    out->flags = CLAP_AUDIO_PORT_SUPPORTS_64BITS | CLAP_AUDIO_PORT_REQUIRES_COMMON_SAMPLE_SIZE;
    if (main) out->flags |= CLAP_AUDIO_PORT_IS_MAIN;
    out->channel_count = static_cast<uint32_t>(channels);
    out->port_type = portType(channels);
    // In-place pairing is reciprocal, and only between the main buses.
    out->in_place_pair = main && info.audioInput() ? 0 : CLAP_INVALID_ID;
    return true;
}

const clap_plugin_audio_ports_t kAudioPorts = {portsCount, portsGet};

uint32_t CLAP_ABI configsCount(const clap_plugin_t* p) {
    return static_cast<uint32_t>(self(p)->info().channels.size());
}

// A configuration's ID is its channel count: stable, and meaningful in logs.
bool CLAP_ABI configsGet(const clap_plugin_t* p, uint32_t index, clap_audio_ports_config_t* out) {
    const PluginInfo& info = self(p)->info();
    if (index >= info.channels.size()) return false;
    const int channels = info.channels[index];
    std::memset(out, 0, sizeof(*out));
    out->id = static_cast<clap_id>(channels);
    if (channels > 2)
        std::snprintf(out->name, sizeof(out->name), "%d channels", channels);
    else
        std::snprintf(out->name, sizeof(out->name), "%s", channels == 1 ? "Mono" : "Stereo");
    out->input_port_count = inputPorts(info);
    out->output_port_count = outputPorts(info);
    out->has_main_input = info.audioInput();
    out->main_input_channel_count = info.audioInput() ? static_cast<uint32_t>(channels) : 0;
    out->main_input_port_type = info.audioInput() ? portType(channels) : nullptr;
    out->has_main_output = true;
    out->main_output_channel_count = static_cast<uint32_t>(channels);
    out->main_output_port_type = portType(channels);
    return true;
}

bool CLAP_ABI configsSelect(const clap_plugin_t* p, clap_id id) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::PortsConfig);
    if (s->active) return false;
    for (int channels : s->info().channels) {
        if (static_cast<clap_id>(channels) != id) continue;
        s->channels = channels;
        s->sidechainActive = true;  // a selection resets the ports' activation
        return true;
    }
    return false;
}

const clap_plugin_audio_ports_config_t kAudioPortsConfig = {configsCount, configsGet, configsSelect};

// A host asking for widths port by port (clap-wrapper does, for a VST3
// host's speaker arrangements): every port takes the main bus's width, so
// the requests must agree on one declared width. Ports a request leaves out
// follow it.
bool layoutRequested(const PluginInfo& info, const clap_audio_port_configuration_request_t* requests, uint32_t count,
                     int& channels) {
    if (!requests || count == 0) return false;
    int width = -1;
    for (uint32_t k = 0; k < count; ++k) {
        const auto& r = requests[k];
        if (!portExists(info, r.is_input, r.port_index)) return false;
        const int w = static_cast<int>(r.channel_count);
        if (width >= 0 && w != width) return false;
        width = w;
    }
    if (!info.offers(width)) return false;
    const char* type = portType(width);
    for (uint32_t k = 0; k < count; ++k)
        if (requests[k].port_type && (!type || std::strcmp(requests[k].port_type, type) != 0)) return false;
    channels = width;
    return true;
}

bool CLAP_ABI configurableCanApply(const clap_plugin_t* p, const clap_audio_port_configuration_request_t* requests,
                                   uint32_t count) {
    int channels = 0;
    return !self(p)->active && layoutRequested(self(p)->info(), requests, count, channels);
}

bool CLAP_ABI configurableApply(const clap_plugin_t* p, const clap_audio_port_configuration_request_t* requests,
                                uint32_t count) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::PortsConfig);
    int channels = 0;
    if (s->active || !layoutRequested(s->info(), requests, count, channels)) return false;
    s->channels = channels;
    s->sidechainActive = true;
    return true;
}

const clap_plugin_configurable_audio_ports_t kConfigurablePorts = {configurableCanApply, configurableApply};

// A host may deactivate the sidechain (one with nothing routed to it) while
// the plugin is inactive; the DSP then sees it unconnected, though the host
// still passes silent buffers. Other ports stay active.
bool CLAP_ABI portsCanActivateWhileProcessing(const clap_plugin_t*) { return false; }

bool CLAP_ABI portsSetActive(const clap_plugin_t* p, bool isInput, uint32_t index, bool isActive, uint32_t sampleSize) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::PortsActivation);
    const PluginInfo& info = s->info();
    if (s->active || !portExists(info, isInput, index) ||
        (sampleSize != 0 && sampleSize != 32 && sampleSize != 64)) return false;
    if (isInput && info.sidechain && index == sidechainPort(info)) {
        s->sidechainActive = isActive;
        return true;
    }
    return isActive;
}

const clap_plugin_audio_ports_activation_t kPortsActivation = {portsCanActivateWhileProcessing, portsSetActive};

// --- notes --------------------------------------------------------------------------------

uint32_t CLAP_ABI notePortsCount(const clap_plugin_t* p, bool isInput) {
    const PluginInfo& info = self(p)->info();
    return (isInput ? info.takesNotes() : info.sendsNotes()) ? 1 : 0;
}

bool CLAP_ABI notePortsGet(const clap_plugin_t* p, uint32_t index, bool isInput, clap_note_port_info_t* out) {
    const PluginInfo& info = self(p)->info();
    if (index != 0 || !(isInput ? info.takesNotes() : info.sendsNotes())) return false;
    std::memset(out, 0, sizeof(*out));
    out->id = 0;
    out->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    out->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(out->name, sizeof(out->name), "%s", isInput ? "Notes" : "Notes Out");
    return true;
}

const clap_plugin_note_ports_t kNotePorts = {notePortsCount, notePortsGet};

// A plugin with a voice pool tells the host about its voices.
bool voiceInfo(const Plugin& s) { return s.info().takesNotes() && s.info().voices > 0; }

bool CLAP_ABI voiceInfoGet(const clap_plugin_t* p, clap_voice_info_t* out) {
    if (!out) return false;
    const int capacity = self(p)->info().voices;
    out->voice_capacity = static_cast<uint32_t>(capacity);
    out->voice_count = static_cast<uint32_t>(std::clamp(self(p)->engine->voices(), 0, capacity));
    out->flags = self(p)->info().overlappingNotes ? CLAP_VOICE_INFO_SUPPORTS_OVERLAPPING_NOTES : 0;
    return true;
}

const clap_plugin_voice_info_t kVoiceInfoExt = {voiceInfoGet};

// clap-wrapper's VST3 extension: which note expressions a VST3 host may
// offer (PluginInfo::noteExpressions), and every MIDI channel.
uint32_t CLAP_ABI vst3MidiChannels(const clap_plugin_t*, uint32_t) { return 16; }
uint32_t CLAP_ABI vst3NoteExpressions(const clap_plugin_t* p) { return self(p)->info().noteExpressions; }
const clap_plugin_as_vst3_t kAsVst3 = {vst3MidiChannels, vst3NoteExpressions};

// --- latency and tail ---------------------------------------------------------------------

// The value from the last activation: latency may only change across one.
uint32_t CLAP_ABI latencyGet(const clap_plugin_t* p) {
    self(p)->expect(Thread::Main, Site::Latency);
    return static_cast<uint32_t>(self(p)->engine->latency());
}
const clap_plugin_latency_t kLatency = {latencyGet};

uint32_t CLAP_ABI tailGet(const clap_plugin_t* p) { return self(p)->engine->tail(); }
const clap_plugin_tail_t kTail = {tailGet};

}  // namespace supple::plugin

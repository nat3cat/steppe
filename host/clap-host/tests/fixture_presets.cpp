// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A CLAP with presets of its own, for the host's and the engine's tests: a gain without
// parameters, whose level only a preset or a state sets. Its discovery finds two presets inside
// the plug-in and the *.bank files below the folder that SUPPLE_PRESET_FIXTURE_FOLDER names; one
// has a line "<level> <name>" for each preset. SUPPLE_PRESET_FIXTURE makes the search crash or
// hang. A second plug-in of the module has none, and a preset that is for it alone is said so.
#include <clap/clap.h>
#include <clap/factory/preset-discovery.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace {

const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
const clap_plugin_descriptor_t kBank = {
    CLAP_VERSION_INIT, "com.suppleaudio.test.bank", "Test Bank", "Supple Audio", "", "", "",
    "0.1.0",           "A gain with presets",       kFeatures};
const clap_plugin_descriptor_t kPlain = {CLAP_VERSION_INIT,
                                         "com.suppleaudio.test.no-bank",
                                         "Test No Bank",
                                         "Supple Audio",
                                         "",
                                         "",
                                         "",
                                         "0.1.0",
                                         "A gain without",
                                         kFeatures};

struct Named {
    const char* name;
    const char* key;
    const char* feature;
    float level;
};
constexpr Named kInside[] = {{"Half", "k1", "Loud", 0.5f}, {"Eighth", "k2", "Soft", 0.125f}};

struct Line {
    float level = 0;
    std::string name;
};
std::vector<Line> linesOf(const char* path) {
    std::vector<Line> out;
    std::ifstream in(path);
    for (std::string text; std::getline(in, text);) {
        std::istringstream words(text);
        Line line;
        if (!(words >> line.level)) continue;
        std::getline(words >> std::ws, line.name);
        out.push_back(std::move(line));
    }
    return out;
}

struct Bank {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    std::atomic<float> level{1};  // the host saves and loads it while the plug-in processes
    // Some plug-ins take a preset over only while they process: those of a file named "late".
    std::atomic<float> next{-1};
};
Bank& of(const clap_plugin_t* p) { return *static_cast<Bank*>(p->plugin_data); }

bool CLAP_ABI save(const clap_plugin_t* p, const clap_ostream_t* out) {
    const float level = of(p).level;
    return out->write(out, &level, sizeof(float)) == sizeof(float);
}
bool CLAP_ABI load(const clap_plugin_t* p, const clap_istream_t* in) {
    float level = 0;
    if (in->read(in, &level, sizeof(float)) != sizeof(float)) return false;
    of(p).level = level;
    return true;
}
const clap_plugin_state_t kState = {save, load};

bool CLAP_ABI fromLocation(const clap_plugin_t* p, uint32_t kind, const char* location,
                           const char* key) {
    if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && !location)
        for (const Named& preset : kInside)
            if (key && !std::strcmp(key, preset.key)) {
                of(p).level = preset.level;
                return true;
            }
    if (kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location)
        for (const Line& line : linesOf(location))
            if (!key || line.name == key) {
                if (std::string_view(location).ends_with("late.bank"))
                    of(p).next = line.level;
                else
                    of(p).level = line.level;
                return true;
            }
    const clap_host_t* h = of(p).host;
    if (const auto* host =
            static_cast<const clap_host_preset_load_t*>(h->get_extension(h, CLAP_EXT_PRESET_LOAD)))
        host->on_error(h, kind, location, key, 0, "no such preset in the bank");
    return false;
}
const clap_plugin_preset_load_t kPresetLoad = {fromLocation};

const clap_plugin_audio_ports_t kPorts = {
    [](const clap_plugin_t*, bool) { return 1u; },
    [](const clap_plugin_t*, uint32_t index, bool, clap_audio_port_info_t* info) {
        if (index) return false;
        *info = {};
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
    }};

clap_process_status CLAP_ABI process(const clap_plugin_t* p, const clap_process_t* block) {
    if (const float next = of(p).next.exchange(-1); next >= 0) of(p).level = next;
    const float level = of(p).level;
    for (uint32_t c = 0; c < 2; ++c)
        for (uint32_t i = 0; i < block->frames_count; ++i)
            block->audio_outputs[0].data32[c][i] = block->audio_inputs[0].data32[c][i] * level;
    return CLAP_PROCESS_CONTINUE;
}

const void* CLAP_ABI extension(const clap_plugin_t* p, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kPorts;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    return p->desc == &kBank && !std::strcmp(id, CLAP_EXT_PRESET_LOAD) ? &kPresetLoad : nullptr;
}

const clap_plugin_t* CLAP_ABI create(const clap_plugin_factory_t*, const clap_host_t* host,
                                     const char* id) {
    for (const auto* desc : {&kBank, &kPlain}) {
        if (std::strcmp(id, desc->id)) continue;
        auto* bank = new Bank;
        bank->host = host;
        bank->plugin = {desc,
                        bank,
                        [](const clap_plugin_t*) { return true; },
                        [](const clap_plugin_t* p) { delete &of(p); },
                        [](const clap_plugin_t*, double, uint32_t, uint32_t) { return true; },
                        [](const clap_plugin_t*) {},
                        [](const clap_plugin_t*) { return true; },
                        [](const clap_plugin_t*) {},
                        [](const clap_plugin_t*) {},
                        process,
                        extension,
                        [](const clap_plugin_t*) {}};
        return &bank->plugin;
    }
    return nullptr;
}
const clap_plugin_factory_t kPlugins = {
    [](const clap_plugin_factory_t*) { return 2u; },
    [](const clap_plugin_factory_t*, uint32_t i) { return i ? &kPlain : &kBank; }, create};

// --- discovery -------------------------------------------------------------------------------

using Discovery = clap_preset_discovery_factory_t;
using ProviderClap = clap_preset_discovery_provider_t;
const clap_preset_discovery_provider_descriptor_t kProviderInfo = {
    CLAP_VERSION_INIT, "com.suppleaudio.test.bank.presets", "Test Bank presets", "Supple Audio"};

const char* folder() {
    const char* path = std::getenv("SUPPLE_PRESET_FIXTURE_FOLDER");
    return path && *path ? path : nullptr;
}

bool CLAP_ABI providerInit(const ProviderClap* p) {
    const auto& indexer = *static_cast<const clap_preset_discovery_indexer_t*>(p->provider_data);
    const clap_preset_discovery_filetype_t bank{"Bank", nullptr, "bank"};
    const clap_preset_discovery_location_t inside{CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT,
                                                  "Factory", CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
                                                  nullptr};
    if (!indexer.declare_filetype(&indexer, &bank) || !indexer.declare_location(&indexer, &inside))
        return false;
    if (!folder()) return true;
    const clap_preset_discovery_location_t files{CLAP_PRESET_DISCOVERY_IS_USER_CONTENT, "User",
                                                 CLAP_PRESET_DISCOVERY_LOCATION_FILE, folder()};
    // Twice, as a plug-in may: its presets are listed once.
    return indexer.declare_location(&indexer, &files) && indexer.declare_location(&indexer, &files);
}

bool CLAP_ABI metadata(const ProviderClap*, uint32_t kind, const char* location,
                       const clap_preset_discovery_metadata_receiver_t* to) {
    if (const char* fault = std::getenv("SUPPLE_PRESET_FIXTURE")) {
#if defined(_WIN32)
        if (!std::strcmp(fault, "crash"))
            RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#else
        if (!std::strcmp(fault, "crash")) std::raise(SIGKILL);  // leaves no core file
#endif
        if (!std::strcmp(fault, "hang"))
            for (;;) std::this_thread::sleep_for(std::chrono::seconds(60));
    }
    const clap_universal_plugin_id_t bank{"clap", kBank.id}, plain{"clap", kPlain.id};
    if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) {
        for (const Named& preset : kInside) {
            if (!to->begin_preset(to, preset.name, preset.key)) return true;
            to->add_plugin_id(to, &bank);
            to->add_feature(to, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT);
            to->add_feature(to, preset.feature);
        }
        if (!to->begin_preset(to, "Not this plug-in's", "k3")) return true;
        to->add_plugin_id(to, &plain);
        return true;
    }
    const auto lines = linesOf(location);
    if (lines.empty()) {
        to->on_error(to, 0, "not a bank");
        return false;
    }
    if (lines.size() == 1) {  // named by its file
        if (!to->begin_preset(to, nullptr, nullptr)) return true;
        to->add_plugin_id(to, &bank);
        return true;
    }
    for (const Line& line : lines) {
        if (!to->begin_preset(to, line.name.c_str(), line.name.c_str())) return true;
        to->add_plugin_id(to, &bank);
        if (line.name == "Shipped") to->set_flags(to, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
    return true;
}

const Discovery kDiscovery = {
    [](const Discovery*) { return 1u; }, [](const Discovery*, uint32_t) { return &kProviderInfo; },
    [](const Discovery*, const clap_preset_discovery_indexer_t* indexer,
       const char*) -> const ProviderClap* {
        return new ProviderClap{&kProviderInfo,
                                const_cast<clap_preset_discovery_indexer_t*>(indexer),
                                providerInit,
                                [](const ProviderClap* p) { delete p; },
                                metadata,
                                [](const ProviderClap*, const char*) -> const void* {
                                    return nullptr; }};
    }};

const void* CLAP_ABI factory(const char* id) {
    if (!std::strcmp(id, CLAP_PLUGIN_FACTORY_ID)) return &kPlugins;
    return !std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID) ? &kDiscovery : nullptr;
}

}  // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION_INIT, [](const char*) { return true; }, [] {}, factory};

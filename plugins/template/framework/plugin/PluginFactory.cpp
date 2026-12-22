// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The module's CLAP factory: the plugins its catalog offers, and an instance of
// each.
#include <cstring>
#include <mutex>

#include "core/Catalog.h"
#include "plugin/Entry.h"
#include "plugin/PluginInstance.h"
#include "plugin/PresetDiscovery.h"

namespace supple::plugin {
namespace {

// A plugin's CLAP descriptor and the text it points to.
struct Descriptor {
    DefinitionPtr definition;
    std::vector<std::string> text;  // id, name, vendor, url, version, description
    std::vector<const char*> features;
    clap_plugin_descriptor_t clap{};

    explicit Descriptor(DefinitionPtr d) : definition(std::move(d)) {
        const PluginInfo& i = definition->info();
        text = {i.id, i.name, i.vendor, i.url, i.version, i.description};
        for (const std::string& f : i.features) features.push_back(f.c_str());
        features.push_back(nullptr);
        clap = {CLAP_VERSION_INIT, text[0].c_str(), text[1].c_str(), text[2].c_str(), text[3].c_str(), "", "",
                text[4].c_str(), text[5].c_str(), features.data()};
    }
};

// What the factory has listed (under catalogMutex()). A descriptor lives as
// long as the module: hosts keep the pointers.
struct Listing {
    std::vector<std::unique_ptr<Descriptor>> all;  // every one handed out
    std::vector<const Descriptor*> current;        // the catalog as last listed

    // The catalog now. A plugin that changed gets a new descriptor; the old
    // one stays valid.
    void refresh() {
        current.clear();
        for (DefinitionPtr& d : catalog().list())
            if (usable(*d)) current.push_back(&descriptorFor(std::move(d)));
    }
    // A plugin whose definition breaks the rules is not offered.
    static bool usable(const Definition& d) { return d.problems().empty(); }
    const Descriptor& descriptorFor(DefinitionPtr d) {
        for (auto& existing : all)
            if (existing->definition == d) return *existing;
        all.push_back(std::make_unique<Descriptor>(std::move(d)));
        return *all.back();
    }
};

Listing& listing() {
    static Listing instance;
    return instance;
}

uint32_t CLAP_ABI factoryCount(const clap_plugin_factory_t*) {
    const std::lock_guard lock(catalogMutex());
    listing().refresh();
    return static_cast<uint32_t>(listing().current.size());
}

const clap_plugin_descriptor_t* CLAP_ABI factoryDescriptor(const clap_plugin_factory_t*, uint32_t index) {
    const std::lock_guard lock(catalogMutex());
    if (listing().current.empty()) listing().refresh();
    return index < listing().current.size() ? &listing().current[index]->clap : nullptr;
}

const clap_plugin_t* CLAP_ABI factoryCreate(const clap_plugin_factory_t*, const clap_host_t* host, const char* id) {
    if (!host || !id) return nullptr;
    DefinitionPtr definition;
    const Descriptor* descriptor = nullptr;
    {
        const std::lock_guard lock(catalogMutex());
        definition = catalog().find(id);
        if (!definition || !Listing::usable(*definition)) return nullptr;
        descriptor = &listing().descriptorFor(definition);
    }
    auto* s = new Plugin(std::move(definition));
    s->host = host;
    s->clap.desc = &descriptor->clap;
    s->clap.plugin_data = s;
    setCallbacks(s->clap);
    return &s->clap;
}

const clap_plugin_factory_t kFactory = {factoryCount, factoryDescriptor, factoryCreate};

}  // namespace
}  // namespace supple::plugin

bool supple_entry_init(const char*) { return true; }
void supple_entry_deinit() {}
const void* supple_entry_get_factory(const char* factoryId) {
    if (!factoryId) return nullptr;
    if (!std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID)) return &supple::plugin::kFactory;
    if (!std::strcmp(factoryId, CLAP_PRESET_DISCOVERY_FACTORY_ID) ||
        !std::strcmp(factoryId, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT)) {
        // Offered while any plugin in the catalog has presets.
        const std::lock_guard lock(supple::catalogMutex());
        for (const supple::DefinitionPtr& d : supple::catalog().list())
            if (d->info().presets) return supple::plugin::presetDiscoveryFactory();
    }
    return nullptr;
}

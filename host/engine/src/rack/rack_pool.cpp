// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_pool.h"

#include <iterator>

#include "rack/plugin_module.h"
#include "rack/rack_listeners.h"
#include "rack/rack_modules.h"
#include "supple/engine/racks.h"

namespace supple::engine::detail {

using model::Id;
using model::Session;

RackPool::RackPool() : catalog_(builtinModuleCatalog()) {}
RackPool::~RackPool() = default;

void RackPool::setCatalog(std::shared_ptr<const rack::Catalog> catalog) {
    catalog_ = catalog ? std::move(catalog) : builtinModuleCatalog();
}

namespace {
void setParams(rack::Instance& in, const model::RackModule& m) {
    const auto& params = in.type().params();
    for (std::size_t i = 0; i < params.size(); ++i) {
        const json::Value* v = m.params.isObject() ? m.params.find(params[i].key) : nullptr;
        in.setParam(static_cast<int>(i), moduleParamValue(params[i], v));
    }
}
}  // namespace

rack::Instance* RackPool::get(Id id, const model::RackModule& module,
                              const rack::Instance::Setup& setup,
                              const std::optional<NotesInput>& notesInput) {
    const rack::Catalog::Entry* type = catalog_->find(module.type);
    auto it = modules_.find(id);
    if (!type) {
        if (it != modules_.end()) {
            retired_.emplace_back(generation_, std::move(it->second.instance));
            modules_.erase(it);
        }
        return nullptr;
    }
    if (it != modules_.end() &&
        (it->second.type != module.type || it->second.code != type->generation ||
         it->second.rate != setup.sampleRate || it->second.seed != setup.seed ||
         &it->second.instance->type() != type->type.get())) {
        retired_.emplace_back(generation_, std::move(it->second.instance));
        modules_.erase(it);
        it = modules_.end();
    }
    // A Notes module's live input changed: the same instance, a new
    // generation. Its feed hands that to the audio thread, which ends the
    // live notes only; the timeline's keep playing (ADR-0062).
    if (it != modules_.end() && it->second.notesInput != notesInput) {
        it->second.notesInput = notesInput;
        ++it->second.liveGeneration;
    }
    if (it == modules_.end()) {
        std::unique_ptr<rack::Instance> made =
            type->type->code() ? rack::Instance::make(type->type, setup)
            : module.type == model::kPluginModule
                ? rack::Instance::make(type->type, std::make_unique<PluginModule>(), setup)
            : module.type == kProbeModule
                ? rack::Instance::make(type->type, std::make_unique<ProbeModule>(), setup)
            : module.type == kCaptureModule
                ? rack::Instance::make(type->type, std::make_unique<CaptureModule>(), setup)
                : rack::host::make(type->type, setup);
        if (!made) return nullptr;  // a host type this engine does not make here
        it = modules_
                 .emplace(id, Entry{std::move(made), module.type, type->generation,
                                    setup.sampleRate, setup.seed, notesInput})
                 .first;
    }
    setParams(*it->second.instance, module);
    if (auto* probe = dynamic_cast<ProbeModule*>(it->second.instance->host()))
        probe->reserve(probeListenerFrames(it->second.instance->param(0), setup.sampleRate));
    if (auto* capture = dynamic_cast<CaptureModule*>(it->second.instance->host()))
        capture->reserve();
    return it->second.instance.get();
}

std::uint64_t RackPool::liveGeneration(Id id) const {
    const auto it = modules_.find(id);
    return it == modules_.end() ? 0 : it->second.liveGeneration;
}

rack::Instance* RackPool::find(Id id) const {
    auto it = modules_.find(id);
    return it == modules_.end() ? nullptr : it->second.instance.get();
}

void RackPool::prune(const Session& session, std::uint64_t liveGeneration) {
    for (auto it = modules_.begin(); it != modules_.end();)
        it = session.modules.contains(it->first) ? std::next(it) : modules_.erase(it);
    std::erase_if(retired_, [&](const auto& r) { return r.first <= liveGeneration; });
}

void RackPool::applyParams(const Session& session) {
    for (auto& [id, e] : modules_)
        if (const model::RackModule* m = session.modules.find(id)) setParams(*e.instance, *m);
}

}  // namespace supple::engine::detail

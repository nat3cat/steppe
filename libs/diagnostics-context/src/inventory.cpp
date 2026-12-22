// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/diagctx/inventory.h"

#include <algorithm>
#include <cstring>
#include <mutex>

#include "images.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/scope.h"

namespace supple::diagctx {
namespace {
std::mutex gGate;  // every announcement takes it: see inventory.h
RunFile gFile = -1;
PluginRecord gPlugins[kMaxInstances], gRetired[kRetiredPlugins];
std::uint32_t gLastOrdinal = 0, gRetiredCount = 0;

void writePlugin(std::uint32_t cell) noexcept {
    (void)writeRun(gFile, offsetof(RunRecord, plugins) + cell * sizeof(PluginRecord),
                   &gPlugins[cell], sizeof(PluginRecord));
}

void retire(std::uint32_t cell) noexcept {
    PluginRecord& plugin = gPlugins[cell];
    plugin.state = InstanceState::Destroyed;
    const std::uint32_t slot = gRetiredCount++ % kRetiredPlugins;
    gRetired[slot] = plugin;
    plugin = {};
    // Kept before it is cleared: a run that ends in between has it twice, under one ordinal.
    (void)writeRun(gFile, offsetof(RunRecord, retired) + slot * sizeof(PluginRecord),
                   &gRetired[slot], sizeof(PluginRecord));
    if (gRetiredCount > kRetiredPlugins) {
        const std::uint32_t forgotten = gRetiredCount - kRetiredPlugins;
        (void)writeRun(gFile, offsetof(RunRecord, pluginsForgotten), &forgotten, sizeof(forgotten));
    }
    writePlugin(cell);
}

// A library that says it is active was just loaded, and brought others with it.
void listWithLibrary(const PluginRecord& plugin) noexcept {
    if (plugin.state == InstanceState::Active &&
        (plugin.kind == InstanceKind::ClapLibrary || plugin.kind == InstanceKind::Vst3Library))
        detail::listImages();
}

std::uint16_t generationOf(std::uint32_t cell) noexcept {
    return unpackWord(table().instances[cell].audio.load(std::memory_order_relaxed)).generation;
}
}  // namespace

void announce(std::uint32_t cell, InstanceKind kind, InstanceOrigin origin, InstanceMode mode,
              InstanceState state, std::uint64_t image, const Identity& identity,
              std::uint16_t bridge) noexcept {
    const std::lock_guard lock(gGate);
    if (cell >= kMaxInstances) return;
    PluginRecord& plugin = gPlugins[cell];
    const std::uint16_t generation = generationOf(cell);
    if (plugin.ordinal != 0 && plugin.generation != generation) retire(cell);  // it never said so
    if (plugin.ordinal == 0) plugin.ordinal = ++gLastOrdinal;
    plugin.generation = generation;
    plugin.bridge = bridge;
    plugin.kind = kind;
    plugin.origin = origin;
    plugin.mode = mode;
    plugin.state = state;
    plugin.cell = cell;
    const std::string_view texts[kTextFields]{identity.name, identity.vendor, identity.version,
                                              identity.id};
    for (std::size_t i = 0; i < kTextFields; ++i) {
        const std::size_t n = std::min(texts[i].size(), kMaxText);
        plugin.length[i] = static_cast<std::uint8_t>(n);
        std::memset(plugin.text[i], 0, kMaxText);
        if (n != 0) std::memcpy(plugin.text[i], texts[i].data(), n);  // data() may be null
    }
    listWithLibrary(plugin);
    const detail::Image* found = image != 0 ? detail::imageAt(image) : nullptr;
    plugin.build = found ? found->build : BuildId{};
    writePlugin(cell);
}

void announceState(std::uint32_t cell, InstanceState state) noexcept {
    const std::lock_guard lock(gGate);
    if (cell >= kMaxInstances || gPlugins[cell].ordinal == 0) return;
    gPlugins[cell].state = state;
    listWithLibrary(gPlugins[cell]);
    writePlugin(cell);
}

void announceRemove(std::uint32_t cell) noexcept {
    const std::lock_guard lock(gGate);
    if (cell >= kMaxInstances || gPlugins[cell].ordinal == 0) return;
    retire(cell);
}

PluginRecord announced(std::uint32_t cell) noexcept {
    const std::lock_guard lock(gGate);
    return cell < kMaxInstances ? gPlugins[cell] : PluginRecord{};
}

void setRunFile(RunFile file) noexcept {
    const std::lock_guard lock(gGate);
    gFile = file;
    detail::setCrashFile(file);
    for (std::uint32_t cell = 0; cell < kMaxInstances; ++cell)
        if (gPlugins[cell].ordinal != 0) writePlugin(cell);
}

const char* instanceKindName(InstanceKind kind) noexcept {
    switch (kind) {
        case InstanceKind::Clap:
            return "clap";
        case InstanceKind::Vst3:
            return "vst3";
        case InstanceKind::ClapLibrary:
            return "clap_library";
        case InstanceKind::Vst3Library:
            return "vst3_library";
        case InstanceKind::None:
        case InstanceKind::Count_:
            break;
    }
    return nullptr;
}
const char* instanceOriginName(InstanceOrigin origin) noexcept {
    switch (origin) {
        case InstanceOrigin::Foreign:
            return "foreign";
        case InstanceOrigin::Host:
            return "host";
        case InstanceOrigin::Stock:
            return "stock";
        case InstanceOrigin::Library:
            return "library";
        case InstanceOrigin::Project:
            return "project";
        case InstanceOrigin::None:
        case InstanceOrigin::Count_:
            break;
    }
    return nullptr;
}
const char* instanceModeName(InstanceMode mode) noexcept {
    switch (mode) {
        case InstanceMode::InProcess:
            return "in_process";
        case InstanceMode::Bridged:
            return "bridged";
        case InstanceMode::None:
        case InstanceMode::Count_:
            break;
    }
    return nullptr;
}
const char* instanceStateName(InstanceState state) noexcept {
    switch (state) {
        case InstanceState::Loading:
            return "loading";
        case InstanceState::Active:
            return "active";
        case InstanceState::Inactive:
            return "inactive";
        case InstanceState::Destroyed:
            return "destroyed";
        case InstanceState::None:
        case InstanceState::Count_:
            break;
    }
    return nullptr;
}

}  // namespace supple::diagctx

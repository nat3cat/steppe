// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// Helpers the diagnostics tests share: a diagnostics folder of a test's own, the files of an
// incident in it, and inventory packets built the way the worker builds them.
#include <doctest/doctest.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include "../src/inventory.h"
#include "../src/private_files.h"
#include "../src/storage.h"
#include "supple/base/files.h"
#include "supple/json/json.h"
namespace supple::diagnostics::detail::test {
// A private diagnostics folder under a fresh temporary directory, removed with everything in it.
struct Root {
    std::filesystem::path path;
    Root() {
        auto id = incidentId();
        REQUIRE(id);
        path = std::filesystem::temp_directory_path() / (*id) / "app" / "diagnostics";
        REQUIRE(prepareDirectory(path));
    }
    ~Root() {
        std::error_code ec;
        std::filesystem::remove_all(path.parent_path().parent_path(), ec);
    }
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;
};
// The boot packet of run `id` (the fixture's role): its incident is `id` in the last two of its
// 32 hex digits, zeros before.
inline Packet boot(unsigned id = 0) {
    Packet p;
    p.role = 3;
    std::fill(p.incident.begin(), p.incident.begin() + 32, '0');
    p.incident[30] = "0123456789abcdef"[(id >> 4) & 15];
    p.incident[31] = "0123456789abcdef"[id & 15];
    return p;
}
inline std::string incident(unsigned id) { return std::string(boot(id).incident.data(), 32); }
// An incident's file: its report, or `.run`, `.pub`, `.ack` or `.settled`.
inline std::filesystem::path file(const Root& root, unsigned id, const char* extension = ".json") {
    return root.path / (incident(id) + extension);
}
// Dates `path` `ago` before now (negative: ahead of the clock). Tests order files by setting
// their times; none waits for a clock.
inline void age(const std::filesystem::path& path, std::filesystem::file_time_type::duration ago) {
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() - ago);
}
inline void age(const Root& root, unsigned id, std::filesystem::file_time_type::duration ago,
                const char* extension = ".json") {
    age(file(root, id, extension), ago);
}
inline json::Value readJson(const std::filesystem::path& path) {
    auto text = readTextFile(path);
    REQUIRE(text);
    auto value = json::parse(*text);
    REQUIRE(value);
    return std::move(*value);
}
// Replaces the file at `path` with `value` as the product writes it (publishing alone never
// replaces a file on Windows).
inline void republish(const std::filesystem::path& path, const json::Value& value) {
    REQUIRE(privateRemove(path));
    REQUIRE(privatePublish(path, json::writeCanonical(value) + "\n"));
}
// The number of `.json` files in the folder, reports and others.
inline unsigned jsonCount(const std::filesystem::path& root) {
    unsigned n = 0;
    for (const auto& e : std::filesystem::directory_iterator(root))
        if (e.path().extension() == ".json") ++n;
    return n;
}

// ---- inventory packets, as the worker sends them for run 0
// An Instance packet whose record is still empty.
inline Packet base() {
    Packet p = boot(0);
    p.kind = Message::Instance;
    return p;
}
// Sets text field `field` (name, vendor, version, id), cut to the field's size.
inline void setText(Packet& p, std::size_t field, std::string_view text) {
    const auto n = std::min<std::size_t>(text.size(), sizeof(p.instance.text[field]));
    std::memset(p.instance.text[field], 0, sizeof(p.instance.text[field]));
    if (n) std::memcpy(p.instance.text[field], text.data(), n);
    p.instance.length[field] = static_cast<std::uint8_t>(n);
}
// A CLAP instance from elsewhere, in this process, described in full.
inline Packet add(std::uint32_t cell, std::uint16_t generation, diagctx::InstanceState state,
                  std::string_view name = "Gain", std::string_view vendor = "Acme") {
    Packet p = base();
    auto& r = p.instance;
    r.cell = cell;
    r.generation = generation;
    r.event = static_cast<std::uint8_t>(diagctx::EventKind::Add);
    r.kind = static_cast<std::uint8_t>(diagctx::InstanceKind::Clap);
    r.origin = static_cast<std::uint8_t>(diagctx::InstanceOrigin::Foreign);
    r.mode = static_cast<std::uint8_t>(diagctx::InstanceMode::InProcess);
    r.state = static_cast<std::uint8_t>(state);
    r.image = 0x7000;
    setText(p, 0, name);
    setText(p, 1, vendor);
    setText(p, 2, "1.2");
    setText(p, 3, "com.acme.gain");
    return p;
}
inline Packet change(std::uint32_t cell, std::uint16_t generation, diagctx::EventKind event,
                     diagctx::InstanceState state) {
    Packet p = base();
    p.instance.cell = cell;
    p.instance.generation = generation;
    p.instance.event = static_cast<std::uint8_t>(event);
    p.instance.state = static_cast<std::uint8_t>(state);
    return p;
}
// An active instance that runs in bridge `bridge`.
inline Packet addIn(std::uint32_t cell, std::uint16_t generation, std::uint16_t bridge,
                    std::string_view name = "Gain") {
    Packet p = add(cell, generation, diagctx::InstanceState::Active, name);
    p.instance.bridge = bridge;
    p.instance.mode = static_cast<std::uint8_t>(diagctx::InstanceMode::Bridged);
    return p;
}
// A bridge's start (`how` None) or end.
inline Packet bridgeEvent(std::uint16_t bridge, diagctx::BridgeHow how = diagctx::BridgeHow::None,
                          std::int32_t status = 0) {
    Packet p = base();
    p.instance.event = static_cast<std::uint8_t>(diagctx::EventKind::Bridge);
    p.instance.bridge = bridge;
    p.instance.how = static_cast<std::uint8_t>(how);
    p.instance.status = status;
    return p;
}
// Where a bridged instance is inside its bridge: its cell, generation and image there.
inline Packet childEvent(std::uint32_t cell, std::uint16_t generation, std::uint32_t childCell,
                         std::uint16_t childGeneration, std::uint64_t image) {
    Packet p = base();
    p.instance.event = static_cast<std::uint8_t>(diagctx::EventKind::Child);
    p.instance.cell = cell;
    p.instance.generation = generation;
    p.instance.childCell = childCell;
    p.instance.childGeneration = childGeneration;
    p.instance.image = image;
    return p;
}
// Bridge `bridge` starts with `member` in it and ends the way `how` says; an end may name the
// report the worker minted for it (`reportId`).
inline void endedBridge(Inventory& inventory, std::uint16_t bridge, diagctx::BridgeHow how,
                        std::int32_t status, const Packet& member, std::string_view reportId = {}) {
    REQUIRE(inventory.apply(bridgeEvent(bridge)));
    REQUIRE(inventory.apply(member));
    auto end = bridgeEvent(bridge, how, status);
    setText(end, 3, reportId);
    REQUIRE(inventory.apply(end));
}
// An inventory of that one bridge, whose one member is `name` (`how` None: still running).
inline Inventory withEnded(std::uint16_t bridge, diagctx::BridgeHow how, std::int32_t status,
                           std::string_view name = "Reverb", std::string_view reportId = {}) {
    Inventory inventory;
    endedBridge(inventory, bridge, how, status, addIn(bridge, 0, bridge, name), reportId);
    return inventory;
}
}  // namespace supple::diagnostics::detail::test

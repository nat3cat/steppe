// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "../src/images.h"
#include "run_file.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/scope.h"

using namespace supple::diagctx;

namespace {
void announceClap(std::uint32_t cell, InstanceState state, const Identity& identity,
                  std::uint64_t image = 0) {
    announce(cell, InstanceKind::Clap, InstanceOrigin::Foreign, InstanceMode::InProcess, state,
             image, identity);
}
std::string text(const PluginRecord& plugin, std::size_t field) {
    return {plugin.text[field], plugin.length[field]};
}
bool same(const PluginRecord& a, const PluginRecord& b) {
    return std::memcmp(&a, &b, sizeof(a)) == 0;
}
}  // namespace

TEST_CASE("each closed set of a plug-in's entry has a name for every value") {
    for (int i = 1; i < static_cast<int>(InstanceKind::Count_); ++i)
        CHECK(instanceKindName(static_cast<InstanceKind>(i)) != nullptr);
    for (int i = 1; i < static_cast<int>(InstanceOrigin::Count_); ++i)
        CHECK(instanceOriginName(static_cast<InstanceOrigin>(i)) != nullptr);
    for (int i = 1; i < static_cast<int>(InstanceMode::Count_); ++i)
        CHECK(instanceModeName(static_cast<InstanceMode>(i)) != nullptr);
    for (int i = 1; i < static_cast<int>(InstanceState::Count_); ++i)
        CHECK(instanceStateName(static_cast<InstanceState>(i)) != nullptr);
    CHECK(instanceKindName(InstanceKind::None) == nullptr);
    CHECK(instanceStateName(InstanceState::Count_) == nullptr);
}

TEST_CASE("the record has each plug-in as it is now, and keeps the ones that went") {
    const testing::RunFileOnDisk disk;
    const auto cell = acquireCell();
    REQUIRE(cell != kNoCell);
    // One that is there before the file is: written when the file comes.
    announceClap(cell, InstanceState::Loading,
                 {"Reverb", std::string(kMaxText + 20, 'V'), "1.2", "com.acme.reverb"});
    const auto before = announced(cell);
    CHECK(before.ordinal != 0);
    CHECK(text(before, 0) == "Reverb");
    CHECK(text(before, 1) == std::string(kMaxText, 'V'));  // cut
    setRunFile(disk.file());
    CHECK(same(disk.read()->plugins[cell], before));
    announceState(cell, InstanceState::Active);
    CHECK(disk.read()->plugins[cell].state == InstanceState::Active);
    // Described again: the same plug-in, with new facts.
    announceClap(cell, InstanceState::Inactive, {"Reverb II", {}, {}, "com.acme.reverb"});
    auto now = disk.read();
    CHECK(now->plugins[cell].ordinal == before.ordinal);
    CHECK(text(now->plugins[cell], 0) == "Reverb II");
    CHECK(text(now->plugins[cell], 1).empty());
    announceRemove(cell);
    now = disk.read();
    CHECK(now->plugins[cell].ordinal == 0);
    const auto* gone = std::find_if(std::begin(now->retired), std::end(now->retired),
                                    [&](const auto& p) { return p.ordinal == before.ordinal; });
    REQUIRE(gone != std::end(now->retired));
    CHECK(gone->state == InstanceState::Destroyed);
    CHECK(text(*gone, 0) == "Reverb II");
    releaseCell(cell);
}

TEST_CASE("a cell's next plug-in is another one, whether or not the last one said it went") {
    const auto cell = acquireCell();
    announceClap(cell, InstanceState::Active, {"First", {}, {}, {}});
    const auto first = announced(cell);
    releaseCell(cell);
    // Another generation of the same cell.
    std::uint32_t again = acquireCell();
    std::vector<std::uint32_t> others;
    while (again != cell && again != kNoCell) {
        others.push_back(again);
        again = acquireCell();
    }
    REQUIRE(again == cell);
    announceClap(cell, InstanceState::Loading, {"Second", {}, {}, {}});
    CHECK(announced(cell).ordinal > first.ordinal);
    CHECK(announced(cell).generation != first.generation);
    announceRemove(cell);
    for (const auto other : others) releaseCell(other);
    releaseCell(cell);
}

TEST_CASE("the last plug-ins that went are kept and the rest are counted") {
    const testing::RunFileOnDisk disk;
    setRunFile(disk.file());
    const auto cell = acquireCell();
    for (std::size_t i = 0; i < kRetiredPlugins + 5; ++i) {
        announceClap(cell, InstanceState::Active, {std::to_string(i), {}, {}, {}});
        announceRemove(cell);
    }
    const auto record = disk.read();
    CHECK(record->pluginsForgotten >= 5);
    std::size_t found = 0;
    for (std::size_t i = 5; i < kRetiredPlugins + 5; ++i)
        found += std::any_of(std::begin(record->retired), std::end(record->retired),
                             [&](const auto& p) { return text(p, 0) == std::to_string(i); });
    CHECK(found == kRetiredPlugins);
    releaseCell(cell);
}

TEST_CASE("a cell that is none, and a state or an end nobody announced, change nothing") {
    announceClap(kNoCell, InstanceState::Active, {"x", {}, {}, {}});
    announceClap(kMaxInstances, InstanceState::Active, {"x", {}, {}, {}});
    CHECK(announced(kNoCell).ordinal == 0);
    const auto cell = acquireCell();
    announceState(cell, InstanceState::Active);
    announceRemove(cell);
    CHECK(announced(cell).ordinal == 0);
    releaseCell(cell);
}

TEST_CASE("a plug-in has the build of the binary its address is in") {
    detail::listImages();
    const auto here = reinterpret_cast<std::uint64_t>(&announceClap);
    const auto* image = detail::imageAt(here);
    REQUIRE(image != nullptr);
    const auto cell = acquireCell();
    announceClap(cell, InstanceState::Active, {}, here);
    const auto known = announced(cell).build;
    CHECK(known.length == image->build.length);
    CHECK(std::memcmp(known.bytes, image->build.bytes, sizeof(known.bytes)) == 0);
    announceClap(cell, InstanceState::Active, {}, 0);
    CHECK(announced(cell).build.length == 0);
    announceRemove(cell);
    releaseCell(cell);
}

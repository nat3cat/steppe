// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// Helpers the diagnostics tests share: a diagnostics folder of a test's own, and the records and
// reports of made-up runs in it.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

#include "../src/private_files.h"
#include "../src/report.h"
#include "../src/run_file.h"
#include "../src/storage.h"
#include "supple/base/files.h"
#include "supple/diagnostics/reports.h"
#include "supple/json/json.h"

namespace supple::diagnostics::detail::test {

// A private diagnostics folder under a fresh temporary directory, removed with everything in it.
struct Root {
    std::filesystem::path path;
    Root() {
        path = std::filesystem::temp_directory_path() / requireValue(newIncident()) / "app" /
               "diagnostics";
        REQUIRE(prepareDirectory(path));
    }
    ~Root() {
        std::error_code ec;
        std::filesystem::remove_all(path.parent_path().parent_path(), ec);
    }
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;
};

// `id` in the last two of an incident's 32 hex digits, zeros before.
inline std::string incident(unsigned id) {
    std::string text(32, '0');
    text[30] = "0123456789abcdef"[(id >> 4) & 15];
    text[31] = "0123456789abcdef"[id & 15];
    return text;
}
// An incident's file: its report, or `.run`, `.ack` or `.settled`.
inline std::filesystem::path file(const Root& root, unsigned id, const char* extension = ".json") {
    return root.path / (incident(id) + extension);
}
inline bool has(const Root& root, unsigned id, const char* extension = ".json") {
    return std::filesystem::exists(file(root, id, extension));
}
// Dates a file `ago` before now. Tests order files by setting their times; none waits for a clock.
inline void age(const Root& root, unsigned id, std::filesystem::file_time_type::duration ago,
                const char* extension = ".json") {
    std::filesystem::last_write_time(file(root, id, extension),
                                     std::filesystem::file_time_type::clock::now() - ago);
}
inline json::Value readJson(const std::filesystem::path& path) {
    auto text = readTextFile(path);
    REQUIRE(text);
    return requireValue(json::parse(*text));
}
// Replaces the text of a file that is there (publishing alone never replaces one).
inline void overwrite(const Root& root, unsigned id, const std::string& text,
                      const char* extension = ".json") {
    REQUIRE(privateRemove(file(root, id, extension)));
    REQUIRE(privatePublish(file(root, id, extension), text));
}
template <class Edit>
void rewrite(const Root& root, unsigned id, Edit edit) {
    auto value = readJson(file(root, id));
    edit(value);
    overwrite(root, id, json::writeCanonical(value) + "\n");
}
inline unsigned count(const Root& root, const char* extension = ".json") {
    unsigned n = 0;
    for (const auto& e : std::filesystem::directory_iterator(root.path))
        n += e.path().extension() == extension;
    return n;
}

// ---- The records of runs ------------------------------------------------------------------

using Record = std::unique_ptr<diagctx::RunRecord>;
inline Record run(unsigned id, diagctx::RunRole role = diagctx::RunRole::Fixture) {
    auto record = std::make_unique<diagctx::RunRecord>();
    record->header = runHeader(incident(id), role);
    return record;
}
inline void setText(diagctx::PluginRecord& plugin, std::size_t field, std::string_view text) {
    const auto n = std::min(text.size(), diagctx::kMaxText);
    std::memset(plugin.text[field], 0, diagctx::kMaxText);
    if (n) std::memcpy(plugin.text[field], text.data(), n);
    plugin.length[field] = static_cast<std::uint8_t>(n);
}
inline diagctx::BuildId build(std::initializer_list<std::uint8_t> bytes) {
    diagctx::BuildId id{};
    id.length = static_cast<std::uint8_t>(bytes.size());
    std::copy(bytes.begin(), bytes.end(), id.bytes);
    return id;
}
// An active CLAP from elsewhere, in this process, in `cell`.
inline diagctx::PluginRecord& addPlugin(diagctx::RunRecord& record, std::uint32_t cell,
                                        std::string_view name = "Gain",
                                        std::string_view vendor = "Acme") {
    diagctx::PluginRecord& plugin = record.plugins[cell];
    plugin.ordinal = cell + 1;
    plugin.cell = cell;
    plugin.kind = diagctx::InstanceKind::Clap;
    plugin.origin = diagctx::InstanceOrigin::Foreign;
    plugin.mode = diagctx::InstanceMode::InProcess;
    plugin.state = diagctx::InstanceState::Active;
    setText(plugin, 0, name);
    setText(plugin, 1, vendor);
    setText(plugin, 2, "1.2");
    setText(plugin, 3, "com.acme.gain");
    return plugin;
}
// A crash with one thread and one frame, in the program itself.
inline diagctx::CrashRecord& crashed(diagctx::RunRecord& record) {
    diagctx::CrashRecord& crash = record.crash;
    crash.begin = crash.end = diagctx::kCrashMagic;
    crash.cause = diagctx::CrashCause::Signal;
    crash.code = 11;
    crash.registers = 1;
    crash.threadCount = crash.frameCount = crash.moduleCount = 1;
    crash.threads[0].role = diagctx::ThreadRole::Model;
    crash.modules[0] = build({0xaa, 0xbb});
    crash.frames[0].offset = 0x1234;
    return crash;
}
inline void inside(diagctx::ThreadRecord& thread, diagctx::Entry entry, std::uint16_t cell) {
    thread.entry = entry;
    thread.cell = cell;
}
// What `record`'s process left behind when it ended.
inline void leave(const Root& root, const diagctx::RunRecord& record) {
    auto kept = OpenRun::create(root.path, record.header);
    REQUIRE(kept);
    REQUIRE(diagctx::writeRun(kept->file(), 0, &record, sizeof(record)));
}
// A run of which no report can be made.
inline void leaveDamaged(const Root& root, unsigned id, Role role = Role::Fixture) {
    REQUIRE(writeSampleUnreportedRun(incident(id), root.path, role));
}
// The report of a run that ended unexpectedly.
inline void report(const Root& root, unsigned id, Role role = Role::Fixture) {
    REQUIRE(writeSampleReport(incident(id), root.path, role));
}

}  // namespace supple::diagnostics::detail::test

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Reports for tests and command examples, made the way a real one is: from a run's record.
#include <cstring>
#include <memory>
#include <string_view>

#include "private_files.h"
#include "report.h"
#include "run_file.h"
#include "storage.h"
#include "supple/diagnostics/reports.h"

namespace supple::diagnostics {

namespace fs = std::filesystem;
using namespace detail;

namespace {

std::unique_ptr<diagctx::RunRecord> sampleRecord(const std::string& incident, Role role) {
    auto record = std::make_unique<diagctx::RunRecord>();
    record->header = runHeader(incident, role == Role::Gui      ? diagctx::RunRole::Gui
                                         : role == Role::Engine ? diagctx::RunRole::Engine
                                                                : diagctx::RunRole::Fixture);
    return record;
}

Status save(const std::string& incident, const fs::path& directory,
            const diagctx::RunRecord& record) {
    SUPPLE_TRY(prepareDirectory(directory));
    SUPPLE_TRY(privatePublish(directory / (incident + ".json"),
                              json::writeCanonical(reportFrom(record)) + "\n"));
    return prune(directory);
}

int nibble(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool parseHex(std::string_view text, diagctx::BuildId& out) {
    if (text.size() % 2 != 0 || text.size() > 2 * diagctx::kMaxBuildId) return false;
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int high = nibble(text[i]), low = nibble(text[i + 1]);
        if (high < 0 || low < 0) return false;
        out.bytes[i / 2] = static_cast<std::uint8_t>(high * 16 + low);
    }
    out.length = static_cast<std::uint8_t>(text.size() / 2);
    return true;
}

}  // namespace

Status writeSampleReport(const std::string& incident, const fs::path& directory, Role role) {
    if (!isIncident(incident)) return noReport(incident);
    return save(incident, directory, *sampleRecord(incident, role));
}

Status writeSampleUnreportedRun(const std::string& incident, const fs::path& directory, Role role) {
    if (!isIncident(incident)) return noReport(incident);
    SUPPLE_TRY(prepareDirectory(directory));
    auto header = sampleRecord(incident, role)->header;
    auto run = OpenRun::create(directory, header);
    if (!run) return run.error();
    // Damaged: it is not of the incident its name says.
    std::memset(header.incident, 0, sizeof(header.incident));
    return diagctx::writeRun(run->file(), 0, &header, sizeof(header)) ? okStatus()
                                                                      : Status(noReport(incident));
}

Status writeSampleCrash(const std::string& incident, const std::string& plugin,
                        const std::string& vendor, const fs::path& directory,
                        const SampleCrashPlugin& extra, Role role) {
    if (!isIncident(incident)) return noReport(incident);
    const auto record = sampleRecord(incident, role);
    diagctx::PluginRecord& entry = record->plugins[4];
    entry.ordinal = 1;
    entry.cell = 4;
    entry.kind = diagctx::InstanceKind::Clap;
    entry.origin = diagctx::InstanceOrigin::Foreign;
    entry.mode = diagctx::InstanceMode::InProcess;
    entry.state = diagctx::InstanceState::Active;
    const std::string_view texts[diagctx::kTextFields]{plugin, vendor, extra.version, extra.id};
    for (std::size_t i = 0; i < diagctx::kTextFields; ++i) {
        if (texts[i].size() > diagctx::kMaxText) return noReport(incident);
        std::memcpy(entry.text[i], texts[i].data(), texts[i].size());
        entry.length[i] = static_cast<std::uint8_t>(texts[i].size());
    }
    if (!parseHex(extra.buildId, entry.build)) return noReport(incident);
    diagctx::CrashRecord& crash = record->crash;
    crash.begin = crash.end = diagctx::kCrashMagic;
    crash.cause = diagctx::CrashCause::Signal;
    crash.code = 11;
    crash.registers = 1;
    crash.threadCount = crash.moduleCount = crash.frameCount = 1;
    crash.modules[0] = entry.build;
    crash.frames[0].offset = 0x100;
    return save(incident, directory, *record);
}

}  // namespace supple::diagnostics

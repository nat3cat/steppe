// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// sync.get and sync.set: external sync, how this machine is wired (ADR-0070).
#include "commands/command_helpers.h"
#include "supple/product.h"

namespace supple::engine {

schema::Schema<SyncReport> syncStatusSchema() {
    return schema::object<SyncReport>("sync_status")
        .field("source", &SyncReport::source)
        .field("input", &SyncReport::input)
        .field("present", &SyncReport::present)
        .field("running", &SyncReport::running)
        .field("locked", &SyncReport::locked)
        .field("state", &SyncReport::state)
        .field("bpm", &SyncReport::bpm)
        .field("timecode", &SyncReport::timecode)
        .field("rate", &SyncReport::rate)
        .field("chase_rate", &SyncReport::chaseRate)
        .field("error_ms", &SyncReport::errorMs)
        .field("locate_ms", &SyncReport::locateMs)
        .field("ltc_output", &SyncReport::ltcOutput)
        .field("warnings", &SyncReport::warnings)
        .build();
}

namespace {

struct SyncInfo {
    json::Value settings;
    SyncReport status;
};

schema::Schema<SyncInfo> syncInfoSchema() {
    return schema::object<SyncInfo>("sync_info")
        .field("settings", &SyncInfo::settings)
        .field("status", &SyncInfo::status, syncStatusSchema())
        .build();
}

SyncInfo syncInfo(EngineApp& app) {
    return {syncSettingsJson(app.sync().settings()), app.sync().report()};
}

std::string settingsDoc() {
    return std::string(
               "source: off, midi_clock, mtc or ltc. midi_input: the MIDI input port the "
               "master's clock or MTC arrives on (its name, or a part of it). ltc_input: the "
               "device input channel carrying LTC (1-based). follow_tempo (midi_clock): chase "
               "the master's tempo with the live playrate (pitch preserved); off follows "
               "Start, Continue, Stop and Song Position only. offset_ms: positive plays ") +
           std::string(product::kName) +
           " that much behind the master. on_loss: stop, or freewheel for freewheel_frames "
           "timecode frames, when the signal stops. ltc_output: write LTC of the transport (the "
           "project's timecode) to ltc_output_channel, replacing whatever a master plays there, at "
           "ltc_level_db.";
}

void addSyncGet(cmd::Registry& registry) {
    Command<NoArgs, SyncInfo> c("sync.get", Kind::Query);
    c.summary = "Show external sync settings and what the engine hears from the master.";
    c.description = settingsDoc() +
                    " status: present (the signal arrives), running, locked, state (idle, "
                    "acquiring, relocating, chasing, locked), the master's bpm (midi_clock) "
                    "or timecode and rate (mtc, ltc), chase_rate (the live playrate the "
                    "chase applies on top of the saved one) and error_ms.";
    c.tags = {"transport", "sync"};
    c.result = syncInfoSchema();
    c.examples = {{"Off", j("{}"),
                   j(R"({"settings": {"source": "off", "midi_input": "", "ltc_input": 1,
                              "follow_tempo": true, "offset_ms": 0.0, "on_loss": "stop",
                              "freewheel_frames": 25, "ltc_output": false,
                              "ltc_output_channel": 3, "ltc_level_db": -18.0},
                              "status": "<any>"})"),
                   "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<SyncInfo> { return syncInfo(app(ctx)); };
    addChecked(registry, std::move(c));
}

// The members to change, checked here and laid over the current settings when the command runs.
schema::Schema<json::Value> changeSchema() {
    return {"sync_settings",
            [](const json::Value& v, json::Value& out, schema::DecodeCtx& ctx,
               const std::string& path) {
                if (auto checked = parseSyncSettings(v); !checked) {
                    const Error& e = checked.error();
                    ctx.error(e.code, e.message, path + e.path, e.hint);
                    return false;
                }
                out = v;
                return true;
            },
            [](const json::Value& v) { return v; }, syncSettingsSchema()};
}

Result<SyncInfo> setSync(const json::Value& change, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    auto next = parseSyncSettings(change, app.sync().settings());
    if (!next) return std::move(next).error();
    SUPPLE_TRY(app.sync().set(*next));
    auto info = syncInfo(app);
    for (const auto& w : info.status.warnings) ctx.warn("sync.warning", w, "");
    return info;
}

void addSyncSet(cmd::Registry& registry) {
    Command<json::Value, SyncInfo> c("sync.set", Kind::Action);
    c.summary = "Set external sync (MIDI clock, MTC, LTC) and LTC output; returns them.";
    c.description = settingsDoc() +
                    " Omitted members keep their values. Machine settings: not an undo step, "
                    "not saved in the project (the app keeps them with its preferences).";
    c.tags = {"transport", "sync"};
    c.args = changeSchema();
    c.result = syncInfoSchema();
    c.examples = {{"Chase MTC from a MIDI interface",
                   j(R"({"source": "mtc", "midi_input": "Interface"})"),
                   j(R"({"settings": {"source": "mtc", "midi_input": "Interface",
                              "ltc_input": 1, "follow_tempo": true, "offset_ms": 0.0,
                              "on_loss": "stop", "freewheel_frames": 25,
                              "ltc_output": false, "ltc_output_channel": 3,
                              "ltc_level_db": -18.0}, "status": "<any>"})"),
                   "empty"}};
    c.run = setSync;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerSyncCommands(cmd::Registry& registry) {
    addSyncGet(registry);
    addSyncSet(registry);
}

}  // namespace supple::engine

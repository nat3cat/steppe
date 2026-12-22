// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The bus Host of a sandbox: its transactions, its log, its events, and the example fixtures.
#include <chrono>
#include <fstream>
#include <utility>

#include "command_helpers.h"
#include "supple/base/files.h"
#include "supple/commands/dsp.h"
#include "supple/notation/notation.h"

namespace supple::sandbox {

namespace fs = std::filesystem;

SandboxHost::SandboxHost(std::unique_ptr<Session> session, fs::path commandLog,
                         ExamplePlugins examples)
    : session_(std::move(session)),
      commandLog_(std::move(commandLog)),
      examples_(std::move(examples)) {
    scripts_ = std::make_unique<lua::Runtime>();  // commands attach later
}

std::vector<std::pair<std::string, json::Value>> SandboxHost::takeEvents() {
    return std::exchange(events_, {});
}

void SandboxHost::attachCommands(cmd::Dispatcher& dispatcher) {
    if (!scripts_) scripts_ = std::make_unique<lua::Runtime>();
    scripts_->setCommands(dispatcher.registry(), dispatcher);
}

cmd::Context SandboxHost::makeContext(const cmd::Origin& origin) {
    session_->adoptBackgroundRenders();  // e.g. an optimizer's best candidate
    cmd::Context ctx(origin);
    ctx.provide<Session>(*session_);
    if (scripts_) ctx.provide<lua::Runtime>(*scripts_);
    return ctx;
}

void SandboxHost::stopJobs() { session_->stopJobs(); }

Result<std::uint64_t> SandboxHost::beginTransaction(const cmd::Origin&, std::string_view) {
    SUPPLE_TRY(session_->begin());
    openTxn_ = nextTxn_++;
    return openTxn_;
}

Status SandboxHost::commitTransaction(std::uint64_t id) {
    if (id != openTxn_) return Error("sandbox.transaction", "no such open transaction");
    session_->commit();
    openTxn_ = 0;
    return okStatus();
}

Status SandboxHost::rollbackTransaction(std::uint64_t id) {
    if (id != openTxn_) return Error("sandbox.transaction", "no such open transaction");
    auto result = session_->rollback();
    openTxn_ = 0;
    return result;
}

Result<std::function<Status()>> SandboxHost::invocationSavepoint() {
    if (!session_->inTransaction()) return std::function<Status()>{};
    auto report = [this](const Error& error) {
        emit("sandbox.savepoint_failed", cmd::encodeError(error));
    };
    auto saved = session_->invocationSavepoint();
    if (!saved) {
        report(saved.error());
        return saved.error();
    }
    const auto eventCount = events_.size();
    auto restoreEvents = scripts_ ? scripts_->eventSavepoint() : std::function<void()>{};
    return std::function<Status()>([this, restore = std::move(*saved), eventCount,
                                    restoreEvents = std::move(restoreEvents), report] {
        auto result = restore();
        if (events_.size() > eventCount) events_.resize(eventCount);
        if (restoreEvents) restoreEvents();
        if (!result) report(result.error());
        return result;
    });
}

json::Value toJson(const cmd::LogRecord& r) {
    static constexpr const char* kOrigins[] = {"ui",   "lua",      "mcp",  "rpc",
                                               "test", "internal", "agent"};
    auto v = json::Value::object({{"seq", r.seq}, {"time_ms", r.time_ms}});
    auto o = json::Value::object({{"type", kOrigins[static_cast<int>(r.origin.type)]}});
    if (!r.origin.client.empty()) o["client"] = r.origin.client;
    if (!r.origin.agent.empty()) o["agent"] = r.origin.agent;
    v["origin"] = std::move(o);
    v["command"] = r.command;
    v["version"] = r.version;
    v["args"] = r.args;
    v["ok"] = r.ok;
    if (!r.ok) v["error"] = r.errorCode;
    if (r.ok) v["result"] = r.resultDigest;
    v["duration_us"] = r.duration_us;
    return v;
}

void SandboxHost::log(cmd::LogRecord record) {
    if (commandLog_.empty()) return;
    std::ofstream out(commandLog_, std::ios::app);
    out << json::writeCompact(toJson(record)) << '\n';
}

void SandboxHost::emit(std::string_view topic, json::Value payload) {
    // Scripts see the event once the emitting command has finished.
    if (scripts_) scripts_->event(topic, payload);
    events_.emplace_back(std::string(topic), std::move(payload));
}

void SandboxHost::commandFinished() {
    if (scripts_) scripts_->deliver();
}

bool SandboxHost::actionTransactional(std::string_view command) const {
    return command == "render";  // a rolled-back render is deleted
}

std::uint64_t SandboxHost::clockMs() const {
    if (fixedClock_) return fixedClock_;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

void SandboxHost::setupFixture(cmd::Dispatcher& dispatcher, std::string_view fixture) {
    if (fixture == "empty") return;
    if (fixture == "job_running") {  // the bus's own job.* examples
        (void)dispatcher.jobs().create();
        return;
    }
    // gain/gain.cpp in the DSP script library; dsp_player: and the script
    // player on the plugin path (the harness gives it); dsp_player_editor:
    // a player built with its editor.
    if (fixture == "dsp_script" || fixture.starts_with("dsp_player")) {
        (void)writeFileAtomic(session_->scriptDir() / "gain" / "gain.cpp", dsp_commands::kGain);
        return;
    }
    Session& s = *session_;
    (void)s.load(examples_.instrument);
    (void)s.load(examples_.effect);
    if (fixture == "synth_with_preset") {
        (void)s.patchMerge("in_2", obj(R"({"params": {"gain": -3}})"));
        const std::string tags[] = {"soft"};
        (void)s.presetSave("in_2", "Quiet", tags);
        (void)s.patchMerge("in_2", obj(R"({"params": {"gain": 0}})"));
    }
    if (fixture == "synth_and_render") {
        auto seq = notation::compile("voice lead; 1: A4:q r:q r:h");
        if (seq) {
            RenderInput in;
            in.notes = std::move(seq->sequence);
            (void)s.render(in);
        }
    }
}

}  // namespace supple::sandbox

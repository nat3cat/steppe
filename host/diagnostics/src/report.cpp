// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "report.h"

#include <supple/json/utf8.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <vector>

#include "supple/diagctx/scope.h"

namespace supple::diagnostics::detail {

using namespace diagctx;

namespace {

template <std::size_t N>
std::string fixedText(const char (&text)[N]) {
    return cleanText(std::string_view(text, ::strnlen(text, N)));
}

std::string hex(const BuildId& id) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < std::min<std::size_t>(id.length, kMaxBuildId); ++i) {
        out += kDigits[id.bytes[i] >> 4];
        out += kDigits[id.bytes[i] & 0xf];
    }
    return out;
}

const char* roleName(RunRole role) {
    switch (role) {
        case RunRole::Gui:
            return "gui";
        case RunRole::Engine:
            return "engine";
        case RunRole::Bridge:
            return "bridge";
        case RunRole::Fixture:
        case RunRole::None:
        case RunRole::Count_:
            break;
    }
    return "fixture";
}

const char* moduleFormat(const std::string& platform) {
    return platform == "windows" ? "pe" : platform == "macos" ? "macho" : "elf";
}

const char* stopName(WalkStop stop) {
    switch (stop) {
        case WalkStop::Depth:
            return "depth";
        case WalkStop::Unreadable:
            return "unreadable";
        case WalkStop::BadFramePointer:
            return "bad_frame_pointer";
        case WalkStop::Cycle:
            return "cycle";
        case WalkStop::End:
        case WalkStop::Count_:
            break;
    }
    return "end";
}

// What every report has, with nothing collected yet.
json::Value emptyReport(std::string incident, std::string role, json::Value build,
                        std::string platform, std::string architecture) {
    auto report = json::Value::object({{"schema", kReportSchema},
                                       {"incident", std::move(incident)},
                                       {"role", std::move(role)},
                                       {"build", std::move(build)},
                                       {"platform", std::move(platform)},
                                       {"architecture", std::move(architecture)},
                                       {"kind", "unexpected_exit"},
                                       {"native_fatal_status", false},
                                       {"code", 0},
                                       {"cause", 0},
                                       {"complete", false},
                                       {"terminal_context", false}});
    for (const char* list : {"unavailable", "threads", "plugins", "commands"})
        report[list] = json::Value::array();
    report["attribution"] =
        json::Value::object({{"confidence", "unknown"}, {"plugin", json::Value()}});
    auto dropped = json::Value::object();
    for (const char* count : {"threads", "unregistered_threads", "plugins", "commands", "cells",
                              "messages", "untracked"})
        dropped[count] = 0;
    report["dropped"] = std::move(dropped);
    return report;
}

// The record's crash, or null: it has none, or one that was not written whole.
const CrashRecord* crashOf(const RunRecord& record) {
    const CrashRecord& crash = record.crash;
    const bool whole = record.header.version == kRunVersion && crash.begin == kCrashMagic &&
                       crash.end == kCrashMagic && crash.frameCount <= kMaxFrames &&
                       crash.moduleCount <= kMaxFrames && crash.threadCount >= 1 &&
                       crash.threadCount <= kMaxCrashThreads &&
                       crash.commandCount <= kMaxCommandEntries;
    return whole ? &crash : nullptr;
}

// What the bridge's host said of its end, nothing in another build's record.
RunEnd endOf(const RunRecord& record) {
    return record.header.version == kRunVersion ? record.ended : RunEnd{};
}
bool died(const RunEnd& end) {
    return end.how == BridgeHow::Signal || end.how == BridgeHow::Exception;
}

// The plug-ins the run met and still knew of, by ordinal.
std::vector<const PluginRecord*> pluginsOf(const RunRecord& record) {
    std::vector<const PluginRecord*> plugins;
    if (record.header.version != kRunVersion) return plugins;
    const auto add = [&](const PluginRecord& plugin) {
        if (plugin.ordinal != 0 && instanceKindName(plugin.kind) &&
            instanceOriginName(plugin.origin) && instanceModeName(plugin.mode) &&
            instanceStateName(plugin.state))
            plugins.push_back(&plugin);
    };
    // The retired first: one that was being retired as the run ended is in both.
    for (const auto& plugin : record.retired) add(plugin);
    for (const auto& plugin : record.plugins) add(plugin);
    std::stable_sort(plugins.begin(), plugins.end(),
                     [](const auto* a, const auto* b) { return a->ordinal < b->ordinal; });
    plugins.erase(
        std::unique(plugins.begin(), plugins.end(),
                    [](const auto* a, const auto* b) { return a->ordinal == b->ordinal; }),
        plugins.end());
    return plugins;
}

bool isLibrary(const PluginRecord& plugin) {
    return plugin.kind == InstanceKind::ClapLibrary || plugin.kind == InstanceKind::Vst3Library;
}
bool isAlive(const PluginRecord& plugin) { return plugin.state != InstanceState::Destroyed; }

// The plug-in whose entry the thread was inside.
const PluginRecord* pluginOf(const ThreadRecord& thread,
                             const std::vector<const PluginRecord*>& plugins) {
    if (!entryName(thread.entry)) return nullptr;
    const PluginRecord* found = nullptr;
    for (const auto* plugin : plugins)
        if (plugin->cell == thread.cell && plugin->generation == thread.generation) found = plugin;
    return found;
}

struct Attribution {
    const char* confidence = "unknown";
    const PluginRecord* plugin = nullptr;
};

// Which plug-in the crash points at, and how strongly.
Attribution attribute(const CrashRecord& crash, const std::vector<const PluginRecord*>& plugins) {
    const PluginRecord* byEntry = pluginOf(crash.threads[0], plugins);
    // 1. The failing instruction is in the binary of a listed plug-in: its code was running,
    // whatever the table says. Several instances of one binary are told apart by the entry the
    // thread was in, then by there being only one that is still alive.
    const std::int32_t module = crash.frameCount != 0 ? crash.frames[0].module : -1;
    if (module >= 0 && static_cast<std::uint32_t>(module) < crash.moduleCount &&
        crash.modules[module].length != 0) {
        const std::string build = hex(crash.modules[module]);
        std::vector<const PluginRecord*> all, instances, live;
        for (const auto* plugin : plugins) {
            if (plugin->build.length == 0 || hex(plugin->build) != build) continue;
            all.push_back(plugin);
            if (isLibrary(*plugin)) continue;
            instances.push_back(plugin);
            if (isAlive(*plugin)) live.push_back(plugin);
        }
        if (!all.empty()) {
            Attribution result{"fault_in_image", nullptr};
            const auto& group = !live.empty() ? live : !instances.empty() ? instances : all;
            if (std::find(all.begin(), all.end(), byEntry) != all.end())
                result.plugin = byEntry;
            else if (group.size() == 1)
                result.plugin = group.front();
            return result;
        }
    }
    // 2. The host says the failing thread was inside an entry of that plug-in.
    if (byEntry) return {"active_token", byEntry};
    // 3. Another thread was inside one: activity, not blame.
    std::vector<const PluginRecord*> others;
    for (std::uint32_t t = 1; t < crash.threadCount; ++t)
        if (const auto* plugin = pluginOf(crash.threads[t], plugins);
            plugin && std::find(others.begin(), others.end(), plugin) == others.end())
            others.push_back(plugin);
    if (!others.empty())
        return {"concurrent_activity", others.size() == 1 ? others.front() : nullptr};
    // 4. The model had been running commands.
    if (crash.commandCount != 0) return {"recent_command", nullptr};
    return {};
}

json::Value threadsJson(const CrashRecord& crash) {
    auto threads = json::Value::array();
    for (std::uint32_t t = 0; t < crash.threadCount; ++t) {
        const ThreadRecord& thread = crash.threads[t];
        const char* role = threadRoleName(thread.role);
        const bool fault = t == 0;
        auto item = json::Value::object({{"ordinal", static_cast<std::int64_t>(t)},
                                         {"role", fault  ? "fault"
                                                  : role ? role
                                                         : "other"}});
        if (fault && role) item["registered"] = role;
        if (role && thread.ordinal != 0) item["worker"] = static_cast<std::int64_t>(thread.ordinal);
        if (const char* entry = entryName(thread.entry)) item["entry"] = entry;
        auto frames = json::Value::array();
        if (fault) {
            item["state"] = "walked";
            item["stop"] = stopName(crash.stop);
            for (std::uint32_t f = 0; f < crash.frameCount; ++f) {
                const FrameRecord& frame = crash.frames[f];
                auto entry = json::Value::object({{"module", json::Value()}, {"return", f != 0}});
                if (frame.module >= 0 &&
                    static_cast<std::uint32_t>(frame.module) < crash.moduleCount) {
                    char offset[24];
                    std::snprintf(offset, sizeof(offset), "0x%llx",
                                  static_cast<unsigned long long>(frame.offset));
                    entry["module"] = static_cast<std::int64_t>(frame.module);
                    entry["offset"] = std::string(offset);
                }
                frames.push_back(std::move(entry));
            }
        } else {
            item["state"] = "unavailable";
            item["reason"] = "not_collected";
        }
        item["frames"] = std::move(frames);
        threads.push_back(std::move(item));
    }
    return threads;
}

json::Value pluginsJson(const std::vector<const PluginRecord*>& plugins, const CrashRecord* crash,
                        const char* format) {
    auto list = json::Value::array();
    for (const auto* plugin : plugins) {
        auto item = json::Value::object({{"id", static_cast<std::int64_t>(plugin->ordinal)},
                                         {"kind", instanceKindName(plugin->kind)},
                                         {"origin", instanceOriginName(plugin->origin)},
                                         {"mode", instanceModeName(plugin->mode)},
                                         {"state", instanceStateName(plugin->state)}});
        if (plugin->bridge != 0) item["bridge"] = static_cast<std::int64_t>(plugin->bridge);
        if (plugin->build.length != 0)
            item["build"] = json::Value::object({{"format", format}, {"id", hex(plugin->build)}});
        const char* const keys[kTextFields]{"name", "vendor", "version", "plugin_id"};
        for (std::size_t i = 0; i < kTextFields; ++i)
            if (const std::size_t n = std::min<std::size_t>(plugin->length[i], kMaxText); n != 0)
                item[keys[i]] = cleanText(std::string_view(plugin->text[i], n));
        auto executing = json::Value::array();
        for (std::uint32_t t = 0; crash && t < crash->threadCount; ++t)
            if (pluginOf(crash->threads[t], plugins) == plugin)
                executing.push_back(
                    json::Value::object({{"entry", entryName(crash->threads[t].entry)},
                                         {"thread", static_cast<std::int64_t>(t)},
                                         {"match", t == 0 ? "thread" : "other_thread"}}));
        if (executing.size() != 0) item["executing"] = std::move(executing);
        list.push_back(std::move(item));
    }
    return list;
}

json::Value commandsJson(const CrashRecord& crash) {
    auto commands = json::Value::array();
    for (std::uint32_t i = 0; i < crash.commandCount; ++i) {
        const CommandRecord& command = crash.commands[i];
        const char* origin = commandOriginName(command.origin);
        const char* state = commandStateName(command.state);
        if (!origin || !state) continue;
        commands.push_back(json::Value::object(
            {{"seq", static_cast<std::int64_t>(command.seq)},
             {"name", cleanText(std::string_view(
                          command.name, std::min<std::size_t>(command.length, kMaxCommandName)))},
             {"origin", origin},
             {"state", state}}));
    }
    return commands;
}

// What the report leaves out, in words.
std::vector<std::string> limitsOf(const RunRecord& record, const CrashRecord* crash) {
    std::vector<std::string> limits;
    if (!crash) {
        limits.push_back(
            "the process ended without describing it: it was killed, the power went, or it "
            "failed in a way no handler sees");
        if (record.header.version != kRunVersion)
            limits.push_back("the run was another build's: only its header could be read");
        return limits;
    }
    limits.push_back(
        "frames are best effort: optimized or foreign code can omit frame pointers, so the walk "
        "can stop early");
    if (crash->threadCount > 1)
        limits.push_back("only the failing thread's stack was read; the others list what they did");
    if (crash->commandCount != 0)
        limits.push_back("commands are the last 64 the model thread began");
    if (crash->commandsDropped != 0)
        limits.push_back("some commands began off the model thread and are not listed");
    if (crash->threadsOmitted != 0 || crash->threadsUnregistered != 0)
        limits.push_back("some threads are missing: there were more than the record holds");
    if (crash->pluginsUntracked != 0)
        limits.push_back("some plug-ins are missing: there were more than the record holds");
    if (crash->entriesUnplaced != 0 || crash->scopeOverflow != 0)
        limits.push_back("some plug-in entries were open on a thread that could not be told");
    if (record.pluginsForgotten != 0)
        limits.push_back("plug-ins that went before the last 64 are not listed");
    return limits;
}

}  // namespace

std::string cleanText(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t n = json::utf8SequenceLength(text, i);
        const bool control =
            c < 0x20 || c == 0x7f ||
            (n == 2 && c == 0xc2 && static_cast<unsigned char>(text[i + 1]) < 0xa0);
        if (n == 0 || control)
            out += '?';
        else
            out.append(text.substr(i, n));
        i += std::max<std::size_t>(n, 1);
    }
    return out;
}

bool endedBadly(const RunRecord& record) {
    return record.header.role != RunRole::Bridge || crashOf(record) || died(endOf(record));
}

std::string deathKey(const RunRecord* record, const RunEnd& end) {
    std::vector<std::string> alive;
    if (record)
        for (const auto* plugin : pluginsOf(*record)) {
            if (!isAlive(*plugin)) continue;
            std::string text = hex(plugin->build);
            for (std::size_t i = 0; i < kTextFields; ++i)
                text += '\x1f' + std::string(plugin->text[i],
                                             std::min<std::size_t>(plugin->length[i], kMaxText));
            alive.push_back(std::move(text));
        }
    std::sort(alive.begin(), alive.end());
    alive.erase(std::unique(alive.begin(), alive.end()), alive.end());
    std::string key =
        std::to_string(static_cast<unsigned>(end.how)) + ':' + std::to_string(end.status);
    for (const auto& plugin : alive) key += '\x1e' + plugin;
    return key;
}

json::Value reportFrom(const RunRecord& record) {
    const RunHeader& header = record.header;
    const std::string platform = fixedText(header.platform);
    auto build = json::Value::object({{"version", fixedText(header.buildVersion)},
                                      {"commit", fixedText(header.commit)},
                                      {"dirty", header.dirty != 0}});
    auto report = emptyReport(fixedText(header.incident), roleName(header.role), std::move(build),
                              platform, fixedText(header.architecture));
    const CrashRecord* crash = crashOf(record);
    const auto plugins = pluginsOf(record);
    const char* format = moduleFormat(platform);
    report["plugins"] = pluginsJson(plugins, crash, format);
    for (auto& limit : limitsOf(record, crash)) report["unavailable"].push_back(std::move(limit));
    auto& dropped = report["dropped"];
    if (header.version == kRunVersion)
        dropped["plugins"] = static_cast<std::int64_t>(record.pluginsForgotten);
    Attribution attribution;
    const RunEnd end = endOf(record);
    const auto status = static_cast<std::int64_t>(static_cast<std::uint32_t>(end.status));
    if (crash) {
        report["kind"] = "crash";
        report["native_fatal_status"] = true;
        // std::terminate has no code of its own; a bridge's host still saw one.
        report["code"] = crash->code != 0 ? static_cast<std::int64_t>(crash->code) : status;
        report["cause"] = static_cast<std::int64_t>(crash->cause);
        report["terminal_context"] = crash->registers != 0;
        auto modules = json::Value::array();
        for (std::uint32_t m = 0; m < crash->moduleCount; ++m)
            modules.push_back(json::Value::object(
                {{"format", format},
                 {"id", crash->modules[m].length != 0 ? json::Value(hex(crash->modules[m]))
                                                      : json::Value()}}));
        report["modules"] = std::move(modules);
        report["threads"] = threadsJson(*crash);
        report["commands"] = commandsJson(*crash);
        const auto count = [&](const char* key, std::uint64_t n) {
            dropped[key] = static_cast<std::int64_t>(n);
        };
        count("threads", crash->threadsOmitted);
        count("unregistered_threads", crash->threadsUnregistered);
        count("commands", crash->commandsDropped);
        count("cells", std::uint64_t{crash->entriesUnplaced} + crash->scopeOverflow);
        count("untracked", crash->pluginsUntracked);
        attribution = attribute(*crash, plugins);
    } else if (died(end)) {
        report["native_fatal_status"] = true;
        report["code"] = status;
    }
    if (header.role == RunRole::Bridge) {
        report["kind"] = "bridge_exit";
        if (crash) report["capture"] = "bridge";  // its own account, not only the host's
    }
    const std::string_view confidence = attribution.confidence;
    if (header.role == RunRole::Bridge && confidence != "fault_in_image" &&
        confidence != "active_token") {
        // A bridge's process is there for its plug-ins: a single one is named for its end.
        attribution = {"bridge_exit", nullptr};
        std::size_t live = 0;
        for (const auto* plugin : plugins)
            if (isAlive(*plugin) && !isLibrary(*plugin)) {
                ++live;
                attribution.plugin = plugin;
            }
        if (live != 1) attribution.plugin = nullptr;
    }
    report["attribution"] = json::Value::object(
        {{"confidence", attribution.confidence},
         {"plugin", attribution.plugin
                        ? json::Value(static_cast<std::int64_t>(attribution.plugin->ordinal))
                        : json::Value()}});
    return report;
}

json::Value reportFromMarker(const std::string& text) {
    const auto marker = json::parse(text);
    if (!marker || !marker->isObject()) return {};
    const auto field = [&](const char* key) {
        const auto* value = marker->find(key);
        return value && value->isString() ? cleanText(value->asString()) : std::string();
    };
    const auto* build = marker->find("build");
    if (field("schema") != "supple.crash-run/1.0" || !build || !build->isObject()) return {};
    auto report = emptyReport(field("incident"), field("role"), *build, field("platform"),
                              field("architecture"));
    report["unavailable"].push_back("the run was an earlier build's, which left no record of it");
    return report;
}

}  // namespace supple::diagnostics::detail

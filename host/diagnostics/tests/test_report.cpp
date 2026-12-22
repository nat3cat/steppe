// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a report says, from the record a run left: the threads, the plug-ins, the commands, and
// which plug-in the crash points at.
#include <doctest/doctest.h>

#include <cstring>
#include <random>
#include <string>

#include "support.h"

using namespace supple;
using namespace supple::diagnostics::detail;
using namespace supple::diagnostics::detail::test;
using supple::diagctx::BridgeHow;
using supple::diagctx::Entry;
using supple::diagctx::RunRole;

namespace {
std::string str(const json::Value& object, const char* key) {
    const auto* v = object.find(key);
    return v && v->isString() ? v->asString() : std::string();
}
const json::Value& item(const json::Value& report, const char* list, std::size_t i) {
    REQUIRE(report.find(list) != nullptr);
    REQUIRE(report.find(list)->size() > i);
    return report.find(list)->asArray()[i];
}
struct Blame {
    std::string level;
    std::string plugin;  // the name of the plug-in the report points at, empty: none
    bool operator==(const Blame&) const = default;
};
std::ostream& operator<<(std::ostream& out, const Blame& blame) {
    return out << blame.level << " " << blame.plugin;
}
Blame blame(const diagctx::RunRecord& record) {
    const auto report = reportFrom(record);
    const auto& attribution = *report.find("attribution");
    Blame result{str(attribution, "confidence"), {}};
    if (const auto* id = attribution.find("plugin"); id && id->isInt())
        for (const auto& plugin : report.find("plugins")->asArray())
            if (plugin.find("id")->asInt() == id->asInt()) result.plugin = str(plugin, "name");
    return result;
}
bool mentions(const json::Value& report, std::string_view text) {
    for (const auto& limit : report.find("unavailable")->asArray())
        if (limit.asString().find(text) != std::string::npos) return true;
    return false;
}
}  // namespace

TEST_CASE("a run that left no crash is an unexpected exit, and says it knows no more") {
    auto record = run(1, RunRole::Gui);
    addPlugin(*record, 4, "Reverb");
    const auto report = reportFrom(*record);
    CHECK(str(report, "schema") == kReportSchema);
    CHECK(str(report, "incident") == incident(1));
    CHECK(str(report, "role") == "gui");
    CHECK(str(report, "kind") == "unexpected_exit");
    CHECK_FALSE(report.find("native_fatal_status")->asBool());
    CHECK_FALSE(report.find("complete")->asBool());
    CHECK(report.find("threads")->size() == 0);
    CHECK(str(item(report, "plugins", 0), "name") == "Reverb");  // what it had loaded is known
    CHECK(mentions(report, "without describing it"));
    CHECK(blame(*record) == Blame{"unknown", ""});
}

TEST_CASE("a crash has its thread, its frames as modules and offsets, and its commands") {
    auto record = run(1);
    auto& crash = crashed(*record);
    crash.frameCount = 3;
    crash.frames[1] = {0x77, -1, 0};  // in no image that was listed
    crash.frames[2] = {0x99, 0, 0};
    crash.stop = diagctx::WalkStop::Unreadable;
    crash.threadCount = 2;
    crash.threads[1].role = diagctx::ThreadRole::AudioLive;
    crash.threads[1].ordinal = 3;
    crash.commandCount = 1;
    crash.commands[0].seq = 7;
    crash.commands[0].origin = diagctx::CommandOrigin::Mcp;
    crash.commands[0].state = diagctx::CommandState::Begun;
    crash.commands[0].length = 9;
    std::memcpy(crash.commands[0].name, "track.add", 9);
    const auto report = reportFrom(*record);
    CHECK(str(report, "kind") == "crash");
    CHECK(report.find("code")->asInt() == 11);
    CHECK(report.find("terminal_context")->asBool());
    CHECK(str(item(report, "modules", 0), "id") == "aabb");
    const auto& fault = item(report, "threads", 0);
    CHECK(str(fault, "role") == "fault");
    CHECK(str(fault, "registered") == "model");
    CHECK(str(fault, "state") == "walked");
    CHECK(str(fault, "stop") == "unreadable");
    const auto& frames = *fault.find("frames");
    REQUIRE(frames.size() == 3);
    CHECK(frames.at(0).find("module")->asInt() == 0);
    CHECK(str(frames.at(0), "offset") == "0x1234");
    CHECK_FALSE(frames.at(0).find("return")->asBool());
    CHECK(frames.at(1).find("module")->isNull());
    CHECK(frames.at(1).find("offset") == nullptr);
    CHECK(frames.at(2).find("return")->asBool());
    const auto& other = item(report, "threads", 1);
    CHECK(str(other, "role") == "audio_live");
    CHECK(other.find("worker")->asInt() == 3);
    CHECK(str(other, "state") == "unavailable");
    CHECK(str(item(report, "commands", 0), "name") == "track.add");
    CHECK(str(item(report, "commands", 0), "origin") == "mcp");
    CHECK(str(item(report, "commands", 0), "state") == "begun");
    CHECK(blame(*record) == Blame{"recent_command", ""});
}

TEST_CASE("what there was no room for is counted and said") {
    auto record = run(1);
    auto& crash = crashed(*record);
    crash.threadsUnregistered = 1;
    crash.threadsOmitted = 2;
    crash.pluginsUntracked = 3;
    crash.scopeOverflow = 4;
    crash.entriesUnplaced = 5;
    crash.commandsDropped = 6;
    record->pluginsForgotten = 7;
    const auto report = reportFrom(*record);
    const auto& dropped = *report.find("dropped");
    CHECK(dropped.find("unregistered_threads")->asInt() == 1);
    CHECK(dropped.find("threads")->asInt() == 2);
    CHECK(dropped.find("untracked")->asInt() == 3);
    CHECK(dropped.find("cells")->asInt() == 9);
    CHECK(dropped.find("commands")->asInt() == 6);
    CHECK(dropped.find("plugins")->asInt() == 7);
    CHECK(mentions(report, "some threads are missing"));
    CHECK(mentions(report, "plug-ins that went before the last 64"));
}

TEST_CASE("a plug-in's own text arrives printable") {
    auto record = run(1);
    auto& plugin = addPlugin(*record, 0);
    setText(plugin, 0, std::string("Re\x1b[31mverb\0x", 13));
    setText(plugin, 1, "Caf\xc3\xa9 \xff \xc2\x85");  // an accent, a stray byte, a C1 control
    setText(plugin, 2, "");
    const auto report = reportFrom(*record);
    CHECK(str(item(report, "plugins", 0), "name") == "Re?[31mverb?x");
    CHECK(str(item(report, "plugins", 0), "vendor") == "Caf\xc3\xa9 ? ?");
    CHECK(item(report, "plugins", 0).find("version") == nullptr);
}

TEST_CASE("a fault in a plug-in's binary points at the plug-in") {
    const auto theirs = build({1, 2, 3, 4});
    auto record = run(1);
    auto& crash = crashed(*record);
    crash.modules[0] = theirs;
    CHECK(blame(*record) == Blame{"unknown", ""});  // nobody's binary
    auto& library = addPlugin(*record, 0, "");
    library.kind = diagctx::InstanceKind::ClapLibrary;
    library.build = theirs;
    addPlugin(*record, 1, "Bystander").build = build({9});
    CHECK(blame(*record) == Blame{"fault_in_image", ""});  // the library alone: named by its id
    auto& reverb = addPlugin(*record, 2, "Reverb");
    reverb.build = theirs;
    CHECK(blame(*record) == Blame{"fault_in_image", "Reverb"});
    // Two of one binary: the one the thread was in, else nobody in particular.
    auto& delay = addPlugin(*record, 3, "Delay");
    delay.build = theirs;
    CHECK(blame(*record) == Blame{"fault_in_image", ""});
    inside(crash.threads[0], Entry::Process, 3);
    CHECK(blame(*record) == Blame{"fault_in_image", "Delay"});
    // An entry of a plug-in in another binary does not outweigh where the fault was.
    inside(crash.threads[0], Entry::Process, 1);
    CHECK(blame(*record) == Blame{"fault_in_image", ""});
    // One of the two went before the crash.
    delay.state = diagctx::InstanceState::Destroyed;
    CHECK(blame(*record) == Blame{"fault_in_image", "Reverb"});
}

TEST_CASE("without a fault in its binary, a plug-in is named by the entry a thread was in") {
    auto record = run(1);
    auto& crash = crashed(*record);
    addPlugin(*record, 1, "Reverb");
    addPlugin(*record, 2, "Delay");
    crash.threadCount = 3;
    inside(crash.threads[1], Entry::Process, 2);
    CHECK(blame(*record) == Blame{"concurrent_activity", "Delay"});  // activity, not blame
    inside(crash.threads[2], Entry::Process, 1);
    CHECK(blame(*record) == Blame{"concurrent_activity", ""});
    inside(crash.threads[0], Entry::State, 1);
    CHECK(blame(*record) == Blame{"active_token", "Reverb"});
    const auto report = reportFrom(*record);
    const auto& executing = *item(report, "plugins", 0).find("executing");
    REQUIRE(executing.size() == 2);
    CHECK(str(executing.at(0), "entry") == "state");
    CHECK(str(executing.at(0), "match") == "thread");
    CHECK(str(executing.at(1), "match") == "other_thread");
    // The cell was given to another plug-in since: the entry is not this one's.
    record->plugins[1].generation = 5;
    CHECK(blame(*record) == Blame{"concurrent_activity", "Delay"});
}

TEST_CASE("a bridge's report names the one plug-in it was there for") {
    auto record = run(1, RunRole::Bridge);
    addPlugin(*record, 1, "Reverb");
    record->ended = {BridgeHow::Signal, {}, 9};
    CHECK(blame(*record) == Blame{"bridge_exit", "Reverb"});
    const auto report = reportFrom(*record);
    CHECK(str(report, "role") == "bridge");
    CHECK(str(report, "kind") == "bridge_exit");
    CHECK(report.find("capture") == nullptr);  // the host's word alone
    CHECK(report.find("native_fatal_status")->asBool());
    CHECK(report.find("code")->asInt() == 9);
    addPlugin(*record, 2, "Delay");
    CHECK(blame(*record) == Blame{"bridge_exit", ""});
    // Its own account of a crash outweighs that.
    inside(crashed(*record).threads[0], Entry::Process, 2);
    CHECK(blame(*record) == Blame{"active_token", "Delay"});
    CHECK(str(reportFrom(*record), "kind") == "bridge_exit");
    CHECK(str(reportFrom(*record), "capture") == "bridge");
}

TEST_CASE("a record of another build is read as far as its header") {
    auto record = run(1);
    crashed(*record);
    addPlugin(*record, 1);
    record->header.version = diagctx::kRunVersion + 1;
    const auto report = reportFrom(*record);
    CHECK(str(report, "kind") == "unexpected_exit");
    CHECK(report.find("plugins")->size() == 0);
    CHECK(mentions(report, "another build's"));
    // What stands where this build keeps the end of a bridge says nothing of one.
    auto bridge = run(2, RunRole::Bridge);
    bridge->ended.how = BridgeHow::Signal;
    bridge->ended.status = 11;
    CHECK(endedBadly(*bridge));
    bridge->header.version = diagctx::kRunVersion + 1;
    CHECK_FALSE(endedBadly(*bridge));
    const auto other = reportFrom(*bridge);
    CHECK(other.find("code")->asInt() == 0);
    CHECK_FALSE(other.find("native_fatal_status")->asBool());
}

TEST_CASE("the same plug-ins ending the same way are one death, and any other is another") {
    const auto key = [](const diagctx::RunRecord* record, int status = 11,
                        BridgeHow how = BridgeHow::Signal) {
        diagctx::RunEnd end{};
        end.how = how;
        end.status = status;
        return deathKey(record, end);
    };
    auto first = run(1, RunRole::Bridge), again = run(2, RunRole::Bridge);
    addPlugin(*first, 1, "Reverb");
    addPlugin(*first, 2, "Delay");
    // In another order, with one of them twice, and one that had gone before.
    addPlugin(*again, 3, "Delay");
    addPlugin(*again, 5, "Reverb");
    addPlugin(*again, 6, "Reverb").state = diagctx::InstanceState::Inactive;
    addPlugin(*again, 7, "Gate").state = diagctx::InstanceState::Destroyed;
    CHECK(key(first.get()) == key(again.get()));
    CHECK(key(first.get()) != key(first.get(), 6));
    CHECK(key(first.get()) != key(first.get(), 11, BridgeHow::Exception));
    addPlugin(*again, 8, "Gate");
    CHECK(key(first.get()) != key(again.get()));
    // Another build of a plug-in is another plug-in.
    const auto before = key(first.get());
    first->plugins[1].build = build({0xaa});
    CHECK(key(first.get()) != before);
    // Without a record, the end alone.
    CHECK(key(nullptr) == key(nullptr));
    CHECK(key(nullptr) != key(nullptr, 6));
    CHECK(key(nullptr) != before);
}

TEST_CASE("a crash that was not written whole is none") {
    auto record = run(1);
    auto& crash = crashed(*record);
    CHECK(str(reportFrom(*record), "kind") == "crash");
    const auto spoil = [&](auto edit) {
        const auto whole = crash;
        edit();
        CHECK(str(reportFrom(*record), "kind") == "unexpected_exit");
        crash = whole;
    };
    spoil([&] { crash.begin = 0; });
    spoil([&] { crash.end = 0; });
    spoil([&] { crash.frameCount = diagctx::kMaxFrames + 1; });
    spoil([&] { crash.moduleCount = diagctx::kMaxFrames + 1; });
    spoil([&] { crash.threadCount = 0; });
    spoil([&] { crash.threadCount = diagctx::kMaxCrashThreads + 1; });
    spoil([&] { crash.commandCount = diagctx::kMaxCommandEntries + 1; });
}

// A plug-in can write over the memory a record is made from, and over the file.
TEST_CASE("a record of arbitrary bytes makes a report, or none, and nothing worse") {
    std::mt19937 random(1);
    for (int pass = 0; pass < 300; ++pass) {
        auto record = run(1, pass % 2 ? RunRole::Bridge : RunRole::Gui);
        crashed(*record);
        addPlugin(*record, 1);
        auto* bytes = reinterpret_cast<unsigned char*>(record.get());
        // The parts that are read one by one, and now and then anywhere.
        const std::size_t end = pass % 3 == 0 ? sizeof(diagctx::RunRecord)
                                              : offsetof(diagctx::RunRecord, plugins) +
                                                    4 * sizeof(diagctx::PluginRecord);
        for (int n = 0; n < 400; ++n)
            bytes[offsetof(diagctx::RunRecord, ended) +
                  random() % (end - offsetof(diagctx::RunRecord, ended))] =
                static_cast<unsigned char>(random());
        record->crash.begin = record->crash.end = diagctx::kCrashMagic;
        record->crash.frameCount %= 200;
        record->crash.threadCount %= 200;
        const auto report = reportFrom(*record);
        CHECK(json::parse(json::writeCanonical(report)));
    }
}

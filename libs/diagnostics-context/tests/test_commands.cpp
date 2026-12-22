// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <atomic>
#include <string>
#include <string_view>
#include <thread>

#include "bounded.h"
#include "supple/diagctx/commands.h"
#include "supple/diagctx/scope.h"
#include "supple/diagctx/table.h"

using namespace supple::diagctx;

namespace {
struct Fresh {
    Fresh() { detail::resetCommandsForTests(); }
    ~Fresh() { detail::resetCommandsForTests(); }
};
struct Read {
    CommandRecord commands[kMaxCommandEntries];
    std::uint32_t count;
    Read() : count(readCommands(commands)) {}
    std::string name(std::uint32_t i) const { return {commands[i].name, commands[i].length}; }
};
}  // namespace

TEST_CASE("command origins and states have the report's names") {
    CHECK(commandOriginName(CommandOrigin::Script) == std::string("script"));
    CHECK(commandOriginName(CommandOrigin::None) == nullptr);
    CHECK(commandStateName(CommandState::Ended) == std::string("ended"));
    CHECK(commandStateName(CommandState::Count_) == nullptr);
    for (std::uint8_t i = 1; i < kCommandOriginCount; ++i)
        CHECK(commandOriginName(static_cast<CommandOrigin>(i)) != nullptr);
}

TEST_CASE("a command is noted when it begins and marked when it ends") {
    const Fresh fresh;
    {
        CommandScope outer("batch", CommandOrigin::Mcp);
        const Read during;
        REQUIRE(during.count == 1);
        CHECK(during.commands[0].seq == 1);
        CHECK(during.name(0) == "batch");
        CHECK(during.commands[0].origin == CommandOrigin::Mcp);
        CHECK(during.commands[0].state == CommandState::Begun);
        {
            CommandScope inner("track.set", CommandOrigin::Script);
        }
        const Read nested;  // in order, the inner one ended and the outer still open
        REQUIRE(nested.count == 2);
        CHECK(nested.commands[0].state == CommandState::Begun);
        CHECK(nested.name(1) == "track.set");
        CHECK(nested.commands[1].state == CommandState::Ended);
    }
    CHECK(Read().commands[0].state == CommandState::Ended);
}

TEST_CASE("a command without a name is not noted, and a long name is cut") {
    const Fresh fresh;
    {
        CommandScope unregistered("", CommandOrigin::Ui);
    }
    CHECK(Read().count == 0);
    {
        CommandScope exact(std::string(kMaxCommandName, 'a'), CommandOrigin::Ui);
    }
    {
        CommandScope longer(std::string(kMaxCommandName + 9, 'b'), CommandOrigin::Ui);
    }
    const Read read;
    REQUIRE(read.count == 2);
    CHECK(read.name(0) == std::string(kMaxCommandName, 'a'));
    CHECK(read.name(1) == std::string(kMaxCommandName, 'b'));
}

TEST_CASE("the ring keeps the last 64 commands in order") {
    const Fresh fresh;
    for (int i = 1; i <= 300; ++i) CommandScope(std::to_string(i), CommandOrigin::Script);
    const Read read;
    REQUIRE(read.count == kMaxCommandEntries);
    for (std::uint32_t i = 0; i < read.count; ++i) {
        CHECK(read.commands[i].seq == 300 - 63 + i);
        CHECK(read.name(i) == std::to_string(300 - 63 + i));
        CHECK(read.commands[i].state == CommandState::Ended);
    }
}

TEST_CASE("a command that outlives its entry leaves the overwriting entries alone") {
    const Fresh fresh;
    const auto first = beginCommand("first", CommandOrigin::Rpc);
    for (std::uint32_t i = 0; i + 1 < kMaxCommandEntries; ++i)
        CommandScope("inner", CommandOrigin::Script);
    const auto open = beginCommand("open", CommandOrigin::Script);  // takes the first one's slot
    CHECK(open == first + kMaxCommandEntries);
    endCommand(first);
    const Read read;
    REQUIRE(read.count == kMaxCommandEntries);
    CHECK(read.name(63) == "open");
    CHECK(read.commands[63].state == CommandState::Begun);
    endCommand(0);  // no entry: nothing happens
}

TEST_CASE("only the thread that began the first command may write the ring") {
    const Fresh fresh;
    CHECK(beginCommand("a", CommandOrigin::Ui) == 1);
    std::uint64_t other = 99;
    std::thread([&] { other = beginCommand("b", CommandOrigin::Ui); }).join();
    CHECK(other == 0);
    CHECK(commandsDropped() == 1);
    CHECK(Read().count == 1);
    CHECK(beginCommand("c", CommandOrigin::Ui) == 2);  // the owner goes on
}

TEST_CASE("the Model thread owns the ring, whoever began a command first") {
    const Fresh fresh;
    // A thread that dispatches before the model thread has registered stands in. It stays
    // alive: a finished thread's token (the address of its thread-local) can be reused.
    std::atomic<bool> begun{false}, done{false};
    std::uint64_t standIn = 0, standInAgain = 99;
    std::thread stand([&] {
        standIn = beginCommand("early", CommandOrigin::Test);
        begun.store(true);
        testing::waitFor([&] { return done.load(); }, "the model thread to be done");
        standInAgain = beginCommand("late", CommandOrigin::Test);
    });
    testing::waitFor([&] { return begun.load(); }, "the stand-in's command");
    CHECK(standIn == 1);
    std::uint64_t model = 0, again = 0, other = 99;
    std::thread([&] {
        REQUIRE(registerThread(ThreadRole::Model));
        model = beginCommand("one", CommandOrigin::Ui);
        again = beginCommand("two", CommandOrigin::Ui);
        // While it is registered nobody else is given the ring.
        std::thread([&] { other = beginCommand("no", CommandOrigin::Ui); }).join();
    }).join();
    done.store(true);
    stand.join();
    CHECK(model == 2);
    CHECK(again == 3);
    CHECK(other == 0);
    CHECK(standInAgain == 0);
    CHECK(commandsDropped() == 2);
    CHECK(Read().count == 3);
}

TEST_CASE("a reader beside the writer gets whole entries only") {
    const Fresh fresh;
    std::atomic<bool> stop{false}, writing{false};
    std::thread writer([&] {
        // Each name is one letter, over and over: a torn copy would mix two.
        for (std::uint64_t i = 0; !stop.load(); ++i) {
            CommandScope(std::string(kMaxCommandName, static_cast<char>('a' + i % 26)),
                         CommandOrigin::Script);
            writing.store(true);
        }
    });
    testing::waitFor([&] { return writing.load(); }, "the writer");
    std::uint64_t mixed = 0, disordered = 0;
    for (int pass = 0; pass < 2000; ++pass) {
        const Read read;
        for (std::uint32_t i = 0; i < read.count; ++i) {
            const std::string name = read.name(i);
            mixed += name != std::string(kMaxCommandName, name.empty() ? '?' : name[0]);
            disordered += i > 0 && read.commands[i].seq <= read.commands[i - 1].seq;
        }
    }
    stop.store(true);
    writer.join();
    CHECK(mixed == 0);
    CHECK(disordered == 0);
}

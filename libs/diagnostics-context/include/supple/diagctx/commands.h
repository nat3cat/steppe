// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The last commands the model thread began, for a crash report.
//
// The command dispatcher notes each registered command as it begins and marks it when it
// ends: its registered name, who asked for it, and whether it is done. Not noted, ever:
// arguments, results, error text, labels, paths, script text, client or agent names,
// durations. An unregistered name never enters, so a caller cannot put text of its own into
// a report through here.
//
// One writer: the thread registered as Model. Until one has registered, the first thread to
// begin a command stands in for it (a program or a test that dispatches off the model
// thread); the Model thread takes the ring from it with its first command, and from then on
// a command begun on any other thread is only counted. Writing is a few relaxed and release
// stores: no lock, no allocation.
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace supple::diagctx {

enum class CommandOrigin : std::uint8_t {
    None = 0,
    Ui,
    Script,
    Mcp,
    Rpc,
    Test,
    Internal,
    Agent,
    Count_
};
enum class CommandState : std::uint8_t { None = 0, Begun, Ended, Count_ };
constexpr std::uint8_t kCommandOriginCount = static_cast<std::uint8_t>(CommandOrigin::Count_);
constexpr std::uint8_t kCommandStateCount = static_cast<std::uint8_t>(CommandState::Count_);
// The report strings ("ui", "script", "begun", ...); nullptr for None or out of range.
const char* commandOriginName(CommandOrigin origin) noexcept;
const char* commandStateName(CommandState state) noexcept;

constexpr std::size_t kMaxCommandEntries = 64, kMaxCommandName = 64;  // a longer name is cut

// Notes that the command `name` begins; its sequence number, or 0 when it was not noted
// (another thread owns the ring).
std::uint64_t beginCommand(std::string_view name, CommandOrigin origin) noexcept;
// Marks it ended, if the ring still holds it (a command that nests more than 64 deep or
// wide overwrites its own entry, which is then left as it was).
void endCommand(std::uint64_t seq) noexcept;

class CommandScope {
  public:
    // An empty name (a command nobody registered) is not noted.
    CommandScope(std::string_view name, CommandOrigin origin) noexcept
        : seq_(name.empty() ? 0 : beginCommand(name, origin)) {}
    ~CommandScope() { endCommand(seq_); }
    CommandScope(const CommandScope&) = delete;
    CommandScope& operator=(const CommandScope&) = delete;

  private:
    std::uint64_t seq_;
};

// One noted command, as the crash record holds it.
struct CommandRecord {
    std::uint64_t seq;  // ascending
    CommandOrigin origin;
    CommandState state;
    std::uint8_t length;
    char name[kMaxCommandName];
    std::uint8_t reserved[5];
};
static_assert(sizeof(CommandRecord) == 80);
// Copies the ring, oldest first, and returns how many it held. An entry that is being
// written meanwhile is left out. Async-signal-safe.
std::uint32_t readCommands(CommandRecord (&out)[kMaxCommandEntries]) noexcept;
// Commands begun on a thread that did not own the ring.
std::uint32_t commandsDropped() noexcept;

namespace detail {
// Tests only: forgets the owner and clears the ring.
void resetCommandsForTests() noexcept;
}  // namespace detail

}  // namespace supple::diagctx

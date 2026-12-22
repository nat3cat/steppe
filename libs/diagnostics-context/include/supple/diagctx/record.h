// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The record a run leaves of itself (ADR-0083).
//
// A run keeps one private file, `<incident>.run`, open for as long as it lives. The file is a
// RunRecord, byte for byte: the header is written when the run starts, a plug-in's entry when
// it is made, changes state or goes (inventory.h), the crash by the fault handler (crash.h).
// An orderly end removes the file, so one that nobody holds is a run that ended badly, and
// the next reader of the folder makes its report from it (host/diagnostics).
//
// Everything is a plain integer or bounded text: no pointer, address, path, thread id or
// memory of the process. A frame is a module's build id and an offset in it. The file is
// read on the machine that wrote it.
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "supple/diagctx/commands.h"
#include "supple/diagctx/scope.h"
#include "supple/diagctx/table.h"

namespace supple::diagctx {

// The closed sets of a plug-in's entry; None is an empty one.
enum class InstanceKind : std::uint8_t {
    None = 0,
    Clap,
    Vst3,
    ClapLibrary,  // a loaded CLAP binary (one entry for the library, one for each instance)
    Vst3Library,
    Count_
};
enum class InstanceOrigin : std::uint8_t {
    None = 0,
    Foreign,
    Host,
    Stock,
    Library,
    Project,
    Count_
};
enum class InstanceMode : std::uint8_t { None = 0, InProcess, Bridged, Count_ };
enum class InstanceState : std::uint8_t { None = 0, Loading, Active, Inactive, Destroyed, Count_ };
// How a bridge process ended, as the host classified it when it saw the end. Host: the host
// killed it or shut it down, so its status says nothing about the plug-in. Exit: it ended by
// itself with an exit status. Signal and Exception: the system ended it (POSIX signal;
// Windows exception status).
enum class BridgeHow : std::uint8_t { None = 0, Exit, Signal, Exception, Host, Count_ };
// The report strings ("clap", "foreign", "in_process", "loading", ...); nullptr for None or out
// of range.
const char* instanceKindName(InstanceKind kind) noexcept;
const char* instanceOriginName(InstanceOrigin origin) noexcept;
const char* instanceModeName(InstanceMode mode) noexcept;
const char* instanceStateName(InstanceState state) noexcept;

constexpr std::size_t kTextFields = 4;  // of a plug-in: name, vendor, version, id
constexpr std::size_t kMaxText = 64;    // bytes of each; more is cut

// Every struct below is zero when nothing was written, and padding is spelled out: the file
// has holes, which read as zeros.

// The header keeps its layout in every version, so that a run of another build still gets its
// report; the rest is read only when `version` is this build's.
constexpr char kRunMagic[8] = {'s', 'u', 'p', 'p', 'l', 'r', 'u', 'n'};
constexpr std::uint32_t kRunVersion = 1;
enum class RunRole : std::uint8_t { None = 0, Gui, Engine, Fixture, Bridge, Count_ };
struct RunHeader {
    char magic[8];
    std::uint32_t version;
    RunRole role;
    std::uint8_t dirty;  // the build had local changes
    std::uint8_t reserved[2];
    char incident[32];                  // the report's id: lowercase hex, as in the file's name
    char buildVersion[32], commit[64];  // the build, ended by a zero unless full
    char platform[16], architecture[16];
};
static_assert(sizeof(RunHeader) == 176);

// How a bridge process ended, written by the host that saw it: a bridge that no handler ran
// in has nothing else to say about its end.
struct RunEnd {
    BridgeHow how;
    std::uint8_t reserved[3];
    std::int32_t status;
};

constexpr std::size_t kMaxBuildId = 32;
struct BuildId {
    std::uint8_t length;  // 0: the image has none
    std::uint8_t bytes[kMaxBuildId];
};

struct PluginRecord {
    std::uint32_t ordinal;     // counts the plug-ins the run met, from 1; 0: an empty slot
    std::uint16_t generation;  // of the table's cell: ties an open entry to this plug-in
    std::uint16_t bridge;      // the bridge process it runs in, 0: this one
    InstanceKind kind;
    InstanceOrigin origin;
    InstanceMode mode;
    InstanceState state;
    std::uint8_t length[kTextFields];  // of name, vendor, version, id
    char text[kTextFields][kMaxText];
    BuildId build;
    std::uint8_t reserved[3];
    std::uint32_t cell;
};
static_assert(sizeof(PluginRecord) == 312);

enum class CrashCause : std::uint8_t { None = 0, Signal, Exception, Terminate, Abort, Count_ };
// Why the walk of the failing thread's stack ended.
enum class WalkStop : std::uint8_t {
    End = 0,          // the chain ended
    Depth,            // kMaxFrames reached with the chain still going
    Unreadable,       // memory at the frame pointer could not be read
    BadFramePointer,  // misaligned, below the stack pointer, or a huge jump
    Cycle,            // frame pointers did not strictly increase
    Count_
};
constexpr std::size_t kMaxFrames = 128, kMaxCrashThreads = 128;
struct FrameRecord {
    std::uint64_t offset;  // in the module, 0 without one
    std::int32_t module;   // index into CrashRecord::modules, -1: in no image that was listed
    std::uint32_t reserved;
};
struct ThreadRecord {
    ThreadRole role;  // None: a thread nobody registered
    Entry entry;      // the plug-in entry it was inside, None: none
    std::uint16_t ordinal;
    std::uint16_t cell, generation;  // of the plug-in, with an entry
};

// What the fault handler writes, with one system call. `begin` and `end` are both kCrashMagic
// only when all of it was written.
constexpr std::uint32_t kCrashMagic = 0x48535243;  // "CRSH"
struct CrashRecord {
    std::uint32_t begin;
    CrashCause cause;
    WalkStop stop;
    std::uint8_t registers;  // the handler was given the failing thread's own registers
    std::uint8_t reserved;
    std::uint32_t code;  // the signal's number, or on Windows an NT status
    std::uint32_t frameCount, moduleCount, threadCount, commandCount;
    // Counted because there was no room for them: threads and plug-ins the table turned away,
    // threads beyond this list, scopes and open entries tied to no thread, commands begun off
    // the model thread.
    std::uint32_t threadsUnregistered, pluginsUntracked, threadsOmitted, scopeOverflow,
        entriesUnplaced, commandsDropped;
    std::uint32_t reserved2;
    FrameRecord frames[kMaxFrames];          // the failing thread's, innermost first
    BuildId modules[kMaxFrames];             // the images the frames are in
    ThreadRecord threads[kMaxCrashThreads];  // the failing one first, then the registered ones
    CommandRecord commands[kMaxCommandEntries];
    std::uint32_t reserved3;
    std::uint32_t end;
};

constexpr std::size_t kRetiredPlugins = 64;  // the last ones that went are kept
struct RunRecord {
    RunHeader header;
    RunEnd ended;
    std::uint32_t pluginsForgotten;  // went before the last kRetiredPlugins
    std::uint32_t reserved;
    CrashRecord crash;
    PluginRecord plugins[kMaxInstances];  // by cell of the table
    PluginRecord retired[kRetiredPlugins];
};
static_assert(std::is_trivially_copyable_v<RunRecord> && std::is_standard_layout_v<RunRecord>);
static_assert(offsetof(RunRecord, crash) % 8 == 0 && offsetof(RunRecord, plugins) % 8 == 0);

// The open run file: a descriptor on POSIX, a handle on Windows; -1: none.
using RunFile = std::intptr_t;
// Writes `bytes` at `offset`, all or nothing in one call. Async-signal-safe.
bool writeRun(RunFile file, std::size_t offset, const void* data, std::size_t bytes) noexcept;

}  // namespace supple::diagctx

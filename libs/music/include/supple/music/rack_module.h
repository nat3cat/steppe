// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// Rack modules exported from music code (docs/specs/music-components.md#exported-modules).
// `module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})`
// in a score only declares an export: evaluating the score records it and
// changes nothing else. rackModule() turns one declaration into the source
// of an ordinary custom rack module; it writes no file and installs nothing.
#pragma once

#include <supple/base/result.h>
#include <supple/music/music.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace supple::music {

inline constexpr const char* kModuleExportCode = "music.module";
// At most this many module() declarations in one program.
inline constexpr std::size_t kMaxModuleExports = 16;

// The rack's signal conventions (rack.md#signals), one per port factory.
enum class PortKind { Audio, Cv, Pitch, Gate, Unipolar, Phase };
std::string_view portKindName(PortKind kind);  // "audio", "cv", ...
std::optional<PortKind> portKindNamed(std::string_view name);

// One input port: a process() parameter of the component, in order.
struct RackModulePort {
    std::string input;  // the process() parameter, the port's display name
    std::string key;    // its patch key: the parameter in snake_case
    PortKind kind = PortKind::Audio;
    double normal = 0;  // what it reads with no cable
    std::string help;   // empty: a generated sentence
    bool operator==(const RackModulePort&) const = default;
};

// One module() declaration, as music code recorded it.
struct ModuleExport {
    std::string name;       // display name, ModuleInfo.name
    std::string slug;       // lower-case form: library name and default id's last label
    std::string component;  // the struct name of the exported component
    std::vector<RackModulePort> inputs;
    PortKind output = PortKind::Audio;
    std::string outputKey = "out";  // "output" when an input's key is "out", and so on
    std::string outputHelp;         // empty: a generated sentence
    std::string description;        // empty: a generated sentence
    int line = 0;                   // the module() call's line in the program
    // The component's size, as music.trace reports it.
    std::size_t states = 0, instructions = 0, delays = 0;
    std::string canonical;  // the component's canonical text
    bool operator==(const ModuleExport&) const = default;
};

// Every module() declaration of a compiled program, in call order.
std::vector<ModuleExport> moduleExports(const Program& program);

// `<vendor id>.music-module.<slug>`.
std::string defaultRackModuleId(std::string_view slug);

struct RackModuleOptions {
    std::string id;  // empty: defaultRackModuleId(slug)
};

struct RackModule {
    ModuleExport exported;
    std::string id;
    std::string source;  // a whole module file: #include <supple/script.h>, struct ... : Module
};

// The rack module for the export called `name` (empty: the program's only
// export). Pure: the same program, name and options give the same bytes.
// Errors are music.module with path /export or /id.
Result<RackModule> rackModule(const Program& program, std::string_view name = {},
                              const RackModuleOptions& options = {});

}  // namespace supple::music

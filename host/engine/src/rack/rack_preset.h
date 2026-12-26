// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A rack preset (rack.md#modules-as-files): a group of modules and the cables among them,
// saved apart from any project as canonical JSON. What belongs to a project
// stays out: a Notes module's source track, MIDI learn, envelopes, sends and
// the channels an Out feeds.
#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "supple/base/result.h"
#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {
class EngineApp;

struct RackPreset {
    static constexpr std::string_view kSchema = "supple.rack-preset/1.0";

    struct Module {
        std::string type, version, label;
        double x = 0, y = 0;  // from the group's top-left corner
        std::optional<json::Value> params;
        bool bypass = false;
        std::optional<std::string> device;
        std::optional<json::Value> fx;  // a plugin module's, an fx_presets.h entry
    };
    struct End {
        std::size_t module = 0;  // an index into `modules`
        std::string port;
        bool plugin = false;  // `port` is a parameter of the module's plug-in
        bool operator==(const End&) const = default;
    };
    struct Cable {
        End from, to;
        std::optional<double> amount;
        std::string color;
        // Where a parameter that only its envelope moves stands without the cable, in the
        // envelope's unit: the plug-in's saved state holds the value the cable gave it.
        std::optional<double> base;
    };
    // The source of a module of the user's, with its name in the library.
    struct Source {
        std::string name, source;
    };

    std::string name, description;
    // Whether its rack kept parallel paths in time (Rack::align). A file that
    // doesn't say was made by ear without it.
    bool align = false;
    std::vector<Module> modules;
    std::vector<Cable> cables;
    std::map<std::string, Source> sources;  // by module type

    // Checks the document's shape, not its types or plug-ins. `label` names it
    // in errors (a file name).
    static Result<RackPreset> parse(std::string_view text, const std::string& label);
    static Result<RackPreset> read(const std::filesystem::path& file);
    json::Value toJson() const;
};

// The modules `ids`, all of one rack, and the cables among them. Plug-in
// modules give the state they hold now; one that cannot report it keeps the
// model's, with a warning in `unread`.
Result<RackPreset> rackPresetOf(EngineApp& app, const model::Session& s,
                                const std::vector<model::Id>& ids,
                                std::vector<schema::Warning>& unread);

// The patches that ship with the app. One that does not read is left out.
const std::vector<RackPreset>& factoryRackPresets();
const RackPreset* factoryRackPreset(std::string_view name);

struct RackPresetLoad {
    const RackPreset& preset;
    model::Id rack;
    // The preset's Out and In modules are the rack's own ones, in order, as far
    // as it has them; else each is a new module.
    bool join = true;
    std::optional<double> x, y;  // default: right of the rack's modules
    // The preset is one that a step recorded.
    bool recorded = false;
};
// Adds a preset to a rack in the open transaction: the ids of the new modules
// and cables, the modules installed in the library and the warnings. An error
// leaves the session as it was. `record` gets the preset as a step records it
// for a merge: with the states of its plug-ins as recordEffects() gives them,
// and without the sources, whose modules are installed by then.
Result<json::Value> loadRackPreset(EngineApp& app, const RackPresetLoad& load,
                                   RackPreset* record = nullptr);

}  // namespace supple::engine

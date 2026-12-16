// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "supple/cmd/bus.h"
#include "supple/sandbox/render.h"

namespace supple::dsp_commands {

// A short-lived view of the caller's library. Lookup and rescan stay lazy:
// checking source and reading a script must never open a plug-in.
struct Host {
    template <class App>
    Host(App& app, sandbox::RenderSettings render, std::filesystem::path output)
        : scriptDir(app.scriptDir()),
          outputDir(std::move(output)),
          settings(render),
          identity(app.options().identity),
          findPlugin([&app](std::string_view id) { return app.findPlugin(id); }),
          rescan([&app] { return app.plugins(true); }) {}

    std::filesystem::path scriptDir, outputDir;
    sandbox::RenderSettings settings;
    const host::HostIdentity& identity;
    std::function<Result<host::PluginInfo>(std::string_view)> findPlugin;
    std::function<Result<std::span<const host::PluginInfo>>()> rescan;
};

using Access = Host (*)(cmd::Context&);
void registerCommands(cmd::Registry&, Access, const std::string& exampleEffect, cmd::Exposure);
extern const char* const kGain;

// An instrument produced by a host compiler. Validate on a worker before
// offering the script. Installation on the model thread never overwrites a
// user's edits. True means the player listed the new instrument.
Status checkInstrument(const std::string& source, const std::string& id);
Result<bool> installInstrument(const Host& host, const std::string& name, const std::string& source,
                               const std::string& id);

struct Replacement {
    std::string before, after;
};
Result<std::string> applyEdits(std::string text, const std::vector<Replacement>& edits,
                               const std::string& code = "dsp.edit",
                               const std::string& getter = "dsp.get");

}  // namespace supple::dsp_commands

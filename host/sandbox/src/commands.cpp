// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/sandbox/commands.h"

#include "analysis_commands.h"
#include "command_helpers.h"
#include "optimize_commands.h"
#include "supple/commands/dsp.h"

namespace supple::sandbox {

void registerCommands(cmd::Registry& registry, const ExamplePlugins& ex) {
    // One line per command group (the name before the first '.'), as the agent index shows it.
    registry.describeGroup("analyze", "Analyze a render or audio file: loudness, spectrum, pitch.");
    registry.describeGroup("compare", "Compare two renders or files by their descriptors.");
    registry.describeGroup("dsp", "DSP scripts: write, check, test, preview and export.");
    registry.describeGroup("masking", "Estimate where one sound masks another.");
    registry.describeGroup("optimize", "Tune parameters toward a reference sound or a target.");
    registry.describeGroup("param", "Read and set plug-in parameters in physical units.");
    registry.describeGroup("patch", "An instance's patch document: get, set, merge.");
    registry.describeGroup("plugin",
                           "The plug-ins the sandbox can load: list, load, remove, describe.");
    registry.describeGroup("preset", "User presets and factory patches: list, load, save.");
    registry.describeGroup("profile", "Score a render against a target descriptor profile.");
    registry.describeGroup("render", "Render notes, a MIDI file or audio through the chain.");
    registry.describeGroup("script", "Run a Lua script on the command bus.");
    registry.describeGroup("session", "The sandbox session: settings, chain, instances; reset.");
    lua::registerScriptCommands(registry);
    registerPluginCommands(registry, ex);
    registerParamCommands(registry);
    registerPresetCommands(registry, ex);
    registerRenderCommands(registry);
    registerSessionCommands(registry);
    registerAnalysisCommands(registry);
    registerOptimizeCommands(registry);
    dsp_commands::registerCommands(
        registry,
        [](cmd::Context& ctx) {
            auto& session = ctx.service<Session>();
            const auto& settings = session.settings();
            return dsp_commands::Host{
                .scriptDir = session.scriptDir(),
                .outputDir = session.options().workdir / "renders",
                .settings = {.sampleRate = settings.sampleRate,
                             .blockSize = settings.blockSize,
                             .tailLimitSeconds = settings.tailLimitSeconds},
                .identity = session.options().identity,
                .findPlugin = [&session](std::string_view id) { return session.findPlugin(id); },
                .rescan = [&session] { return session.plugins(host::Rescan::Changed); }};
        },
        ex.effect, cmd::Exposure::McpTool);
}

}  // namespace supple::sandbox

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Every command of the engine, registered by family, and the line that says what
// each group is for.
#include "commands/command_helpers.h"
#include "render/analysis_commands.h"
#include "render/freeze_commands.h"
#include "render/render_commands.h"
#include "supple/commands/dsp.h"
#include "supple/engine/app.h"

namespace supple::engine {

void registerRouteCommands(cmd::Registry& registry);
void registerRouteMatrixCommand(cmd::Registry& registry);
void registerLogCommands(cmd::Registry& registry);
void registerCrashReportCommands(cmd::Registry& registry);
void registerRulerCommands(cmd::Registry& registry);
void registerModulationCommands(cmd::Registry& registry);
void registerModulateCommand(cmd::Registry& registry);
void registerContextCommands(cmd::Registry& registry);
void registerPluginCommands(cmd::Registry& registry);
void registerGroupCommands(cmd::Registry& registry);
void registerMidiCommands(cmd::Registry& registry);
void registerMidiFileQuery(cmd::Registry& registry);
void registerMusicCommands(cmd::Registry& registry);
void registerFxPresetCommands(cmd::Registry& registry);
void registerFxChainCommands(cmd::Registry& registry);
void registerTrackDuplicateCommand(cmd::Registry& registry);
void registerTrackTemplateCommands(cmd::Registry& registry);
void registerProjectTemplateCommands(cmd::Registry& registry);
void registerTakeCommands(cmd::Registry& registry);
void registerTakeBakeCommand(cmd::Registry& registry);
void registerItemApplyFxCommand(cmd::Registry& registry);
void registerRecordCommands(cmd::Registry& registry);
void registerAudioQuantizeCommand(cmd::Registry& registry);
void registerTakeHitsCommands(cmd::Registry& registry);
void registerTakeStretchCommands(cmd::Registry& registry);
void registerRecordingLinkCommands(cmd::Registry& registry);
void registerConsolidateCommands(cmd::Registry& registry);
void registerMediaCollectCommands(cmd::Registry& registry);
void registerMediaLocateCommand(cmd::Registry& registry);
void registerExportCommands(cmd::Registry& registry);
void registerMixCommands(cmd::Registry& registry);
void registerHealCommands(cmd::Registry& registry);
void registerCompCommands(cmd::Registry& registry);
void registerSyncCommands(cmd::Registry& registry);
void registerLearnCommands(cmd::Registry& registry);
void registerRackCommands(cmd::Registry& registry);
void registerRackClipCommands(cmd::Registry& registry);
void registerRackLevelCommands(cmd::Registry& registry);
void registerModuleCommands(cmd::Registry& registry);
void registerMidiPortCommands(cmd::Registry& registry);
void registerRackProbe(cmd::Registry& registry);
void registerRackCapture(cmd::Registry& registry);
void registerRackLinks(cmd::Registry& registry);
void registerProjectCommands(cmd::Registry& registry);
void registerProjectSetCommand(cmd::Registry& registry);
void registerProjectPluginsCommand(cmd::Registry& registry);
void registerProjectRecoverCommands(cmd::Registry& registry);
void registerTempoCommands(cmd::Registry& registry);
void registerTrackCommands(cmd::Registry& registry);
void registerTrackSetCommand(cmd::Registry& registry);
void registerItemCommands(cmd::Registry& registry);
void registerItemImport(cmd::Registry& registry);
void registerClipImport(cmd::Registry& registry);
void registerItemPaste(cmd::Registry& registry);
void registerMidiTextCommands(cmd::Registry& registry);
void registerFxCommands(cmd::Registry& registry);
void registerFxValueCommands(cmd::Registry& registry);
void registerFxDescribeCommand(cmd::Registry& registry);
void registerHistoryCommands(cmd::Registry& registry);
void registerBranchCommands(cmd::Registry& registry);
void registerEnvelopeCommands(cmd::Registry& registry);
void registerAutomationItemCommands(cmd::Registry& registry);
void registerAutomationMoveCommands(cmd::Registry& registry);
void registerDeviceCommands(cmd::Registry& registry);
void registerEngineStatusCommand(cmd::Registry& registry);
void registerTransportCommands(cmd::Registry& registry);
void registerPlayrateCommands(cmd::Registry& registry);
void registerAuditionCommands(cmd::Registry& registry);
void registerSceneCommands(cmd::Registry& registry);
void registerClipCommands(cmd::Registry& registry);
void registerSceneSectionCommands(cmd::Registry& registry);
void registerSceneCaptureCommand(cmd::Registry& registry);
void registerLaunchCommands(cmd::Registry& registry);

// One line per command group (the name before the first '.'), as the agent index shows it. A
// group without a line, or a line without commands, fails the engine.tests case "every engine
// command group has its line, and every line a group".
void registerEngineGroups(cmd::Registry& registry) {
    registry.describeGroup("analyze",
                           "Analyze renders and tracks: compare, masking, loudness, spectra.");
    registry.describeGroup("arrangement", "Lay a song out from scenes, each for some bars.");
    registry.describeGroup("audio", "Audio items: quantize hits, detach or reset warping.");
    registry.describeGroup("audition",
                           "Audition a file or item: play it, stop it, see what is playing.");
    registry.describeGroup("autoitem",
                           "Automation items on envelopes: add, duplicate, set, pool, remove.");
    registry.describeGroup("branch", "Project branches: create, switch, diff, merge, render A/B.");
    registry.describeGroup("cable", "Cables inside a rack: connect outputs to inputs or knobs.");
    registry.describeGroup("chord",
                           "Chord points of the song context: set or remove one at a beat.");
    registry.describeGroup("clip", "Launcher clips in a scene's cells: add, set, move, duplicate.");
    registry.describeGroup("context",
                           "The song context (key, chord, section) at a beat: read and write.");
    registry.describeGroup("crash", "Crash reports and runs that ended unseen: list, read, clear.");
    registry.describeGroup("dsp",
                           "DSP scripts: write, check, test, preview and export as plug-ins.");
    registry.describeGroup("engine", "The audio engine: devices, inputs, start, stop and status.");
    registry.describeGroup("env", "Envelopes: automate a mixer or plug-in parameter with points.");
    registry.describeGroup("fx",
                           "Plug-ins on tracks and takes: add, set, parameters, patches, presets.");
    registry.describeGroup("group", "Track groups: members, links and targets.");
    registry.describeGroup("history", "Undo, redo and the list of recent versions.");
    registry.describeGroup("item",
                           "Items on tracks: add, import, set, move, split, paste, export.");
    registry.describeGroup("key", "Key points of the song context: set or remove one at a beat.");
    registry.describeGroup("launch",
                           "Launcher playback: launch scenes and clips, stop, capture, commit.");
    registry.describeGroup("log", "The recent command log: origin, arguments and outcome.");
    registry.describeGroup("marker", "Named markers in beats: add, list, set, remove.");
    registry.describeGroup("midi", "MIDI items and ports: edit notes and CCs, inputs and outputs.");
    registry.describeGroup("modulate",
                           "Modulate one parameter or mixer level with an LFO or follower.");
    registry.describeGroup("modulation", "Rack modulation routes: Mod Out to plug-in parameters.");
    registry.describeGroup("module", "Rack modules: add, edit, copy, fork, and their knobs.");
    registry.describeGroup("music",
                           "Music Code: Lua scores, instruments, MIDI, audio and automation.");
    registry.describeGroup("plugin",
                           "Find plug-ins by feature and inspect controls before adding one.");
    registry.describeGroup("project",
                           "The project: new, open, save, recover, templates and its settings.");
    registry.describeGroup("rack",
                           "Modular racks on channels: add, arrange, patch, levels, presets.");
    registry.describeGroup("record", "How a recording pass over an item is kept (take or items).");
    registry.describeGroup("region", "Named regions in beats: add, list, set, remove.");
    registry.describeGroup("render", "Render the mix or stems: presets, queue, dry run, regions.");
    registry.describeGroup("route", "Sends, sidechain keys and MIDI routes between tracks.");
    registry.describeGroup("scene", "Launcher scenes (columns): add, insert, move, capture, set.");
    registry.describeGroup("script",
                           "Run a Lua script that calls the same commands you can call here.");
    registry.describeGroup("session", "Describe the whole session as compact text.");
    registry.describeGroup("sync", "External sync settings (clock, MTC, LTC) and their status.");
    registry.describeGroup("take",
                           "Takes of an item: add, activate, bake, extract, hits, stretch.");
    registry.describeGroup("tempo", "The tempo map: replace its points.");
    registry.describeGroup("time", "Convert seconds, beats and bars to one another.");
    registry.describeGroup("timesig", "Meter changes by bar: set or remove.");
    registry.describeGroup("track",
                           "Mix channels, busses and the main master (tr_0). Add, arm or freeze.");
    registry.describeGroup("transport",
                           "Transport: play, stop, seek, record, loop, punch, metronome, rate.");
    registry.describeGroup("vca", "VCA faders: add, members, learn.");
}

void registerEngineCommands(cmd::Registry& registry) {
    registerEngineGroups(registry);
    // Each command is built in its own immediately-invoked lambda, so an
    // unoptimized build reuses one frame instead of stacking every command's
    // locals (Windows' 1 MB main stack overflowed).
    registerFreezeCommands(registry);
    registerRouteCommands(registry);
    registerRouteMatrixCommand(registry);
    registerLogCommands(registry);
    registerCrashReportCommands(registry);
    registerRulerCommands(registry);
    registerModulationCommands(registry);
    registerModulateCommand(registry);
    registerContextCommands(registry);
    registerPluginCommands(registry);
    registerGroupCommands(registry);
    registerMidiCommands(registry);
    registerMidiFileQuery(registry);
    registerMusicCommands(registry);
    registerFxPresetCommands(registry);
    registerFxChainCommands(registry);
    registerTrackDuplicateCommand(registry);
    registerTrackTemplateCommands(registry);
    registerProjectTemplateCommands(registry);
    registerTakeCommands(registry);
    registerTakeBakeCommand(registry);
    registerItemApplyFxCommand(registry);
    registerRecordCommands(registry);
    registerAudioQuantizeCommand(registry);
    registerTakeHitsCommands(registry);
    registerTakeStretchCommands(registry);
    registerRecordingLinkCommands(registry);
    registerConsolidateCommands(registry);
    registerMediaCollectCommands(registry);
    registerMediaLocateCommand(registry);
    registerExportCommands(registry);
    registerMixCommands(registry);
    registerHealCommands(registry);
    registerCompCommands(registry);
    registerSyncCommands(registry);
    registerLearnCommands(registry);
    dsp_commands::registerCommands(
        registry,
        [](cmd::Context& ctx) {
            auto& engine = ctx.service<EngineApp>();
            return dspHost(engine, engine.head().project->sampleRate);
        },
        "com.suppleaudio.test.gain", cmd::Exposure::McpExec);
    registerRackCommands(registry);
    registerRackClipCommands(registry);
    registerRackLevelCommands(registry);
    registerModuleCommands(registry);
    registerMidiPortCommands(registry);
    registerRackCapture(registry);
    registerRackProbe(registry);
    registerRackLinks(registry);
    lua::registerScriptCommands(registry);
    registerProjectCommands(registry);
    registerProjectSetCommand(registry);
    registerProjectPluginsCommand(registry);
    registerProjectRecoverCommands(registry);
    registerTempoCommands(registry);
    registerTrackCommands(registry);
    registerTrackSetCommand(registry);
    registerItemCommands(registry);
    registerItemImport(registry);
    registerClipImport(registry);
    registerItemPaste(registry);
    registerMidiTextCommands(registry);
    registerFxCommands(registry);
    registerFxValueCommands(registry);
    registerFxDescribeCommand(registry);
    registerRenderCommands(registry);
    registerEngineAnalysisCommands(registry);
    registerHistoryCommands(registry);
    registerBranchCommands(registry);
    registerEnvelopeCommands(registry);
    registerAutomationItemCommands(registry);
    registerAutomationMoveCommands(registry);
    registerDeviceCommands(registry);
    registerEngineStatusCommand(registry);
    registerTransportCommands(registry);
    registerPlayrateCommands(registry);
    registerAuditionCommands(registry);
    registerSceneCommands(registry);
    registerClipCommands(registry);
    registerSceneSectionCommands(registry);
    registerSceneCaptureCommand(registry);
    registerLaunchCommands(registry);
}

const cmd::Registry& engineCommands() {
    // Engine handlers take all session state from their dispatch context.
    static const cmd::Registry registry = [] {
        cmd::Registry r;
        registerEngineCommands(r);
        return r;
    }();
    return registry;
}

}  // namespace supple::engine

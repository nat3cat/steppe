// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's command catalogue (session-model §7) — the core set. Every
// command is a thin, typed wrapper: validate references with helpful errors,
// edit through the open EditTxn (edits) or read the view (queries), return
// IDs and the few fields an agent needs next.
#include <algorithm>
#include <map>

#include "analysis_commands.h"
#include "clip_launcher.h"
#include "command_helpers.h"
#include "freeze_commands.h"
#include "render_commands.h"
#include "supple/commands/dsp.h"
#include "supple/engine/app.h"
#include "supple/midi/midi.h"
#include "supple/model/context.h"
#include "supple/model/schemas.h"

namespace supple::engine {

void registerRouteCommands(cmd::Registry& registry);
void registerLogCommands(cmd::Registry& registry);
void registerCrashReportCommands(cmd::Registry& registry);
void registerRulerCommands(cmd::Registry& registry);
void registerModulationCommands(cmd::Registry& registry);
void registerContextCommands(cmd::Registry& registry);
void registerPluginCommands(cmd::Registry& registry);
void registerGroupCommands(cmd::Registry& registry);
void registerMidiCommands(cmd::Registry& registry);
void registerMusicCommands(cmd::Registry& registry);
void registerFxPresetCommands(cmd::Registry& registry);
void registerFxChainCommands(cmd::Registry& registry);
void registerTrackDuplicateCommand(cmd::Registry& registry);
void registerTrackTemplateCommands(cmd::Registry& registry);
void registerProjectTemplateCommands(cmd::Registry& registry);
void registerTakeCommands(cmd::Registry& registry);
void registerAudioCommands(cmd::Registry& registry);
void registerConsolidateCommands(cmd::Registry& registry);
void registerMediaCollectCommands(cmd::Registry& registry);
void registerExportCommands(cmd::Registry& registry);
void registerMixCommands(cmd::Registry& registry);
void registerHealCommands(cmd::Registry& registry);
void registerCompCommands(cmd::Registry& registry);
void registerSyncCommands(cmd::Registry& registry);
void registerLearnCommands(cmd::Registry& registry);
void registerControlLearnCommands(cmd::Registry& registry);
void registerRackCommands(cmd::Registry& registry);
void registerRackClipCommands(cmd::Registry& registry);
void registerRackLevelCommands(cmd::Registry& registry);
void registerModuleCommands(cmd::Registry& registry);
void registerMidiPortCommands(cmd::Registry& registry);
void registerRackProbe(cmd::Registry& registry);
void registerRackLinks(cmd::Registry& registry);
void registerProjectCommands(cmd::Registry& registry);
void registerTempoCommands(cmd::Registry& registry);
void registerTrackCommands(cmd::Registry& registry);
void registerTrackSetCommand(cmd::Registry& registry);
void registerItemCommands(cmd::Registry& registry);
void registerItemPaste(cmd::Registry& registry);
void registerFxCommands(cmd::Registry& registry);
void registerHistoryCommands(cmd::Registry& registry);
void registerEnvelopeCommands(cmd::Registry& registry);
void registerDeviceCommands(cmd::Registry& registry);
void registerTransportCommands(cmd::Registry& registry);
void registerAuditionCommands(cmd::Registry& registry);
void registerClipLauncherCommands(cmd::Registry& registry);
void registerSceneSectionCommands(cmd::Registry& registry);
void registerLaunchCommands(cmd::Registry& registry);

// Exposed to rack.probe (rack_probe.cpp).
Result<std::pair<model::MidiSource, double>> notationSource(const model::Session& s,
                                                            const std::string& text,
                                                            double atBeat) {
    return compileNotation(s, text, atBeat);
}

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
                           "Items on tracks: add, set, move, split, paste, consolidate, export.");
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
    registerLogCommands(registry);
    registerCrashReportCommands(registry);
    registerRulerCommands(registry);
    registerModulationCommands(registry);
    registerContextCommands(registry);
    registerPluginCommands(registry);
    registerGroupCommands(registry);
    registerMidiCommands(registry);
    registerMusicCommands(registry);
    registerFxPresetCommands(registry);
    registerFxChainCommands(registry);
    registerTrackDuplicateCommand(registry);
    registerTrackTemplateCommands(registry);
    registerProjectTemplateCommands(registry);
    registerTakeCommands(registry);
    registerAudioCommands(registry);
    registerConsolidateCommands(registry);
    registerMediaCollectCommands(registry);
    registerExportCommands(registry);
    registerMixCommands(registry);
    registerHealCommands(registry);
    registerCompCommands(registry);
    registerSyncCommands(registry);
    registerLearnCommands(registry);
    registerControlLearnCommands(registry);
    dsp_commands::registerCommands(
        registry,
        [](cmd::Context& ctx) {
            auto& engine = ctx.service<EngineApp>();
            return dsp_commands::Host(engine, {.sampleRate = engine.head().project->sampleRate},
                                      engine.rendersDir());
        },
        "com.suppleaudio.test.gain", cmd::Exposure::McpExec);
    registerRackCommands(registry);
    registerRackClipCommands(registry);
    registerRackLevelCommands(registry);
    registerModuleCommands(registry);
    registerMidiPortCommands(registry);
    registerRackProbe(registry);
    registerRackLinks(registry);
    lua::registerScriptCommands(registry);
    registerProjectCommands(registry);
    registerTempoCommands(registry);
    registerTrackCommands(registry);
    registerTrackSetCommand(registry);
    registerItemCommands(registry);
    registerItemPaste(registry);
    registerFxCommands(registry);
    registerRenderCommands(registry);
    registerEngineAnalysisCommands(registry);
    registerHistoryCommands(registry);
    registerEnvelopeCommands(registry);
    registerDeviceCommands(registry);
    registerTransportCommands(registry);
    registerAuditionCommands(registry);
    registerClipLauncherCommands(registry);
    registerSceneSectionCommands(registry);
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

// --- describe ----------------------------------------------------------------------------------

namespace {
std::string describeFx(const model::Session& s, Id id) {
    const auto& fx = *s.fx.find(id);
    return id.str() + " " + (fx.plugin.name.empty() ? fx.plugin.id : fx.plugin.name) +
           (fx.bypass ? " (bypassed)" : "");
}

// Use the saved patch, even when playback is stopped or a module is missing.
// Keep the graph itself in rack.get. One pass over cables covers all racks.
void describeRacks(const model::Session& s, std::string& out) {
    if (s.racks.empty()) return;
    struct Overview {
        std::size_t modules = 0, cables = 0;
        std::string names;
    };
    constexpr std::size_t shown = 10;
    std::map<Id, Overview> racks;
    for (const auto& e : s.cables)
        if (const auto rack = model::rackOfEnd(s, e.value->from)) ++racks[*rack].cables;
    for (const auto& e : s.modules) {
        const auto& m = *e.value;
        auto& row = racks[m.rack];
        if (++row.modules > shown) continue;
        std::string_view type = m.type;
        constexpr std::string_view prefix = "com.suppleaudio.rack.";
        if (type.starts_with(prefix)) type.remove_prefix(prefix.size());
        row.names += " · " + e.id.str() + " ";
        if (m.fx)
            row.names += describeFx(s, *m.fx);
        else if (m.label.empty())
            row.names += type;
        else {
            row.names += m.label;
            if (m.label != type) row.names += " (" + std::string(type) + ")";
        }
        if (m.bypass) row.names += " (bypassed)";
    }
    for (const auto& e : s.racks) {
        const auto& row = racks[e.id];
        out += "rack " + e.id.str() + " " + model::rackLabel(s, e.id) + " on " +
               e.value->track.str() + " · " + std::to_string(row.modules) +
               (row.modules == 1 ? " module · " : " modules · ") + std::to_string(row.cables) +
               (row.cables == 1 ? " cable" : " cables") + row.names;
        if (row.modules > shown)
            out += " · +" + std::to_string(row.modules - shown) + " more (rack.get)";
        out += "\n";
    }
}

std::string routeEnd(const model::RouteEnd& end, const char* fallback) {
    if (end.module) return end.module->str();
    if (end.fx) return end.fx->str();
    return end.track ? end.track->str() : fallback;
}
}  // namespace

std::string describeSession(const model::Session& s) {
    std::string out;
    const auto meter = s.timeMap->meterAt(1);
    const double endBeat = model::lastItemBeat(s);
    char head[256];
    std::snprintf(head, sizeof head, "Project \"%s\" · %g kHz · %g BPM %d/%d · %s%.1f s\n",
                  s.project->name.c_str(), s.project->sampleRate / 1000.0, s.timeMap->bpmAt(0),
                  meter.numerator, meter.denominator, s.racks.empty() ? "" : "arrangement ",
                  s.timeMap->secondsAt(endBeat));
    out += head;
    if (const auto keyId = model::keyPointAt(s, 0))
        if (const auto* key = s.context.find(*keyId)) {
            out.pop_back();  // the header's newline
            out += " · " + model::keyWords(*key) + "\n";
        }
    // Console summing (ADR-0106), when not the default Console 9 both ways.
    const auto encode = s.project->consoleEncode, decode = s.project->consoleDecode;
    if (encode != model::ConsoleAlgorithm::Console9 ||
        decode != model::ConsoleAlgorithm::Console9) {
        const auto name = [](model::ConsoleAlgorithm a) {
            return model::consoleAlgorithmSchema().encode(a).asString();
        };
        out += "console: encode " + name(encode) + " · decode " + name(decode) + "\n";
    }
    auto barOf = [&](double beat) {
        const auto bb = s.timeMap->barBeat(beat);
        char b[48];
        if (bb.beat == 1 && bb.fraction == 0)
            std::snprintf(b, sizeof b, "bar %d", bb.bar);
        else
            std::snprintf(b, sizeof b, "bar %d.%d", bb.bar, bb.beat);
        return std::string(b);
    };
    // The tempo and meter changes after the first, which the header omits.
    if (s.tempo.size() > 1) {
        std::vector<model::TempoPointObj> points;
        for (const auto& e : s.tempo) points.push_back(*e.value);
        std::sort(points.begin(), points.end(),
                  [](const auto& a, const auto& b) { return a.beat < b.beat; });
        out += "tempo:";
        for (std::size_t i = 1; i < points.size(); ++i) {
            char t[64];
            std::snprintf(t, sizeof t, " %s%s %g BPM%s", i > 1 ? "· " : "",
                          barOf(points[i].beat).c_str(), points[i].bpm,
                          points[i].ramp ? " (ramps on)" : "");
            out += t;
        }
        out += "\n";
    }
    if (s.meters.size() > 1) {
        std::vector<model::MeterObj> meters;
        for (const auto& e : s.meters) meters.push_back(*e.value);
        std::sort(meters.begin(), meters.end(),
                  [](const auto& a, const auto& b) { return a.bar < b.bar; });
        out += "meters:";
        for (std::size_t i = 1; i < meters.size(); ++i)
            out += std::string(i > 1 ? " · " : " ") + "bar " + std::to_string(meters[i].bar) + " " +
                   std::to_string(meters[i].numerator) + "/" +
                   std::to_string(meters[i].denominator);
        out += "\n";
    }
    std::function<void(Id, int)> walk = [&](Id id, int depth) {
        const model::Track& t = *s.tracks.find(id);
        {
            std::string line(static_cast<std::size_t>(2 * depth), ' ');
            line += id.str() + " " + (t.name.empty() ? "(unnamed)" : t.name);
            line += " [" + std::string(model::stripTypeName(t.type)) + "]";
            if (t.freeze) line += " [Frozen " + t.freeze->source.str() + "]";
            if (t.volumeDb != 0) {
                char v[32];
                std::snprintf(v, sizeof v, " · vol %+.1f dB", t.volumeDb);
                line += v;
            }
            if (t.pan != 0) line += " · pan " + std::to_string(static_cast<int>(t.pan));
            if (t.mute) line += " · muted";
            if (t.solo == model::Solo::On || t.solo == model::Solo::InPlace) line += " · solo";
            if (!t.inputChain.empty()) line += " · input fx:";
            for (Id f : t.inputChain) line += " " + describeFx(s, f);
            if (!t.chain.empty()) line += " · fx:";
            for (Id f : t.chain) line += " " + describeFx(s, f);
            out += line + "\n";
            for (const auto& e : s.items) {
                if (e.value->track != id) continue;
                const model::Item& it = *e.value;
                std::string il(static_cast<std::size_t>(2 * depth + 2), ' ');
                const double start = model::itemSpan(s, it).startBeat;
                const model::Take* take = it.activeTake ? s.takes.find(*it.activeTake) : nullptr;
                il += e.id.str() + (take && !take->name.empty() ? " \"" + take->name + "\"" : "") +
                      " " + barOf(start) + "–" + barOf(start + model::itemLengthBeats(s, it));
                if (model::itemTimebase(s, it) != model::Timebase::Beats)
                    il += model::itemTimebase(s, it) == model::Timebase::Time ? " [time]"
                                                                              : " [beats position]";
                if (take && take->source) {
                    if (take->source->kind == model::Kind::Midi) {
                        const model::MidiSource* m = s.midi.find(*take->source);
                        il += " (MIDI " + take->source->str() + ", " +
                              std::to_string(m ? m->sequence.notes.size() : 0) + " notes)";
                    } else {
                        const model::MediaSource* m = s.media.find(*take->source);
                        il += " (audio " + take->source->str();
                        // Generated media names encode a hash. The editable take identifies the
                        // score.
                        if (m && !take->music) il += " " + fs::path(m->path).filename().string();
                        il += ")";
                    }
                }
                if (take) {
                    if (take->music) il += " · Music Code " + it.activeTake->str();
                    if (take->rackCapture)
                        il += " · linked capture " + take->rackCapture->rack.str();
                    if (!take->chain.empty()) il += " · take fx:";
                    for (Id f : take->chain) il += " " + describeFx(s, f);
                    // A following take: how, and the first key it reads (ADR-0098).
                    if (take->follow != model::ClipFollow::None) {
                        il += std::string(" · follows ") +
                              (take->follow == model::ClipFollow::Chords ? "chords" : "key");
                        for (const model::ContextPoint& p : take->context)
                            if (p.type == model::ContextType::Key) {
                                std::string scale = p.scale;
                                std::replace(scale.begin(), scale.end(), '_', ' ');
                                il += " " + p.tonic + " " + scale;
                                break;
                            }
                    }
                    if (take->transients)
                        il += " · " + std::to_string(take->transients->positions.size()) + " hits";
                    if (!take->stretchMarkers.empty())
                        il += " · " + std::to_string(take->stretchMarkers.size()) + " warp anchors";
                }
                if (it.mute) il += " muted";
                out += il + "\n";
            }
            std::string routes;  // modulation into this track's FX or mix (ADR-0096)
            for (const auto& e : s.modulations) {
                const model::Modulation& m = *e.value;
                if (model::modulationTargetNode(s, m.target) != id) continue;
                char amount[32];
                std::snprintf(amount, sizeof amount, " %+g", m.depth);
                routes += " " + e.id.str() + " " + m.source.module.str() + "." + m.source.input +
                          "→" + m.target.object.str() + " " + m.target.param + amount +
                          (m.enabled ? "" : " (off)");
            }
            if (!routes.empty())
                out += std::string(static_cast<std::size_t>(2 * depth + 2), ' ') +
                       "modulation:" + routes + "\n";
        }
        for (Id c : t.children) walk(c, depth + 1);
    };
    for (Id master : s.project->masters) walk(master, 0);
    describeRacks(s, out);
    for (const auto& e : s.autoItems) {
        if (!e.value->music) continue;
        const auto& target = s.envelopes.find(e.value->envelope)->target;
        out += "Music Code automation " + e.id.str() + " " + e.value->envelope.str() + " " +
               target.object.str() + "." + target.param + " " + barOf(e.value->position) + "\n";
    }
    if (!s.routes.empty()) {
        out += "routes:";
        for (const auto& e : s.routes) {
            const model::Route& r = *e.value;
            out += " " + e.id.str() + " " + routeEnd(r.from, "in") + "→" + routeEnd(r.to, "out");
        }
        out += "\n";
    }
    if (!s.markers.empty()) {
        out += "markers:";
        for (const auto& e : s.markers)
            out +=
                " " + e.id.str() + " \"" + e.value->name + "\" " +
                barOf(e.value->timebase == model::Timebase::Time ? s.timeMap->beatAt(e.value->pos)
                                                                 : e.value->pos);
        out += "\n";
    }
    if (!s.regions.empty()) {
        out += "regions:";
        for (const auto& e : s.regions) {
            const auto beat = [&](double pos) {
                return e.value->timebase == model::Timebase::Time ? s.timeMap->beatAt(pos) : pos;
            };
            out += " " + e.id.str() + " \"" + e.value->name + "\" " + barOf(beat(e.value->start)) +
                   "–" + barOf(beat(e.value->end)) + (e.value->section ? "" : " (not a section)");
        }
        out += "\n";
    }
    if (!s.context.empty()) {
        // By beat: the points come in id order. The first points of a long list only.
        constexpr std::size_t kShown = 64;
        auto list = [&](model::ContextType type, const char* label) {
            std::vector<std::pair<double, Id>> rows;
            for (const auto& e : s.context)
                if (e.value->type == type) rows.push_back({e.value->beat, e.id});
            if (rows.empty()) return;
            std::sort(rows.begin(), rows.end());
            out += std::string("  ") + label + ":";
            for (std::size_t i = 0; i < rows.size() && i < kShown; ++i) {
                const model::ContextPoint& p = *s.context.find(rows[i].second);
                std::string what;
                if (type == model::ContextType::Key) {
                    what = model::keyWords(p);
                } else if (p.symbol.empty()) {
                    what = "(no chord)";
                } else {
                    what = p.symbol + (model::parseChordPoint(p) ? "" : "?");
                }
                out += std::string(i ? " ·" : "") + " " + barOf(rows[i].first) + " " + what;
            }
            if (rows.size() > kShown)
                out += " · … " + std::to_string(rows.size() - kShown) + " more";
            out += "\n";
        };
        out += "context:\n";
        list(model::ContextType::Key, "keys");
        list(model::ContextType::Chord, "chords");
    }
    out += describeScenes(s);  // clips never move the project length
    return out;
}

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Creating the script library entry and attaching an instance to a project
// are separate operations. Replaying the project never installs scripts.
#include <algorithm>
#include <cmath>
#include "commands/command_helpers.h"
#include "music/music_publish.h"
#include "project/media_files.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/commands/dsp.h"

namespace supple::engine::music_code {
using Value = json::Value;

midi::Turn NoteKnobs::copy(const music::Turn& turn) {
    auto& knob = knobs[turn.control];
    if (!knob) {
        const auto& c = score.controls[turn.control];
        knob = std::make_shared<const midi::Knob>(
            midi::Knob{voice.parameters.at(c.name), c.name, c.minimum, c.maximum});
    }
    // Preserve unused travel when the knob reaches a stop. More than
    // one complete turn can never be heard.
    const double width = knob->maximum - knob->minimum;
    return {knob, std::clamp(turn.amount, -width, width)};
}

Value keyboardInfo(const music::Keyboard& keyboard) {
    auto out = Value::object({{"gain", keyboard.gain},
                              {"voices", keyboard.voices},
                              {"dynamics", std::string(keyboard.response())},
                              {"articulation", keyboard.articulation}});
    if (keyboard.pressure) out["pressure"] = true;
    return out;
}

Result<Live> prepareLive(const music::Program& program, const std::string& name,
                         const std::string& target, bool copyNotes, double length) {
    auto voice = music::instrument(program, name);
    if (!voice) return voice.error();
    if (copyNotes && voice->usesOffset) {
        for (const auto& event : program.score().events)
            if (event.instrument == voice->name && event.gain > 0 && event.offset != 0)
                return Error("music.offset", "MIDI cannot carry the sample offset of each strike",
                             "/copy_notes",
                             "map slices with by_key or make an instrument without copying notes")
                    .withLoc({event.line, 1});
    }
    SUPPLE_TRY(dsp_commands::checkInstrument(voice->source, voice->id));
    Live live;
    live.instrument = std::move(*voice);
    live.target = target;
    if (const auto& material = live.instrument.material; material && target != "source") {
        if (material->seconds() > 600)
            return Error("music.input", "a live sample can be up to 600 seconds long", "/input",
                         "trim or consolidate a shorter interval for the keyboard");
        auto wav = audio::encodeWav(*material);
        if (!wav) return wav.error();
        live.material = std::move(*wav);
        live.materialHash = sha256Hex(live.material);
    }
    if ((target == "library" || target == "track" || target == "fx" || target == "rack") &&
        ((live.material.size() + 2) / 3) * 4 > (64u << 20))
        live.warnings.push_back(
            "This recording is too long for a portable instrument file. Trim it before sharing.");
    if (!copyNotes) return live;
    // A MIDI note has one velocity. Allocate it to the dimension which
    // varies in the phrase, and put the constant dimension on the patch.
    double peak = 0, quiet = 4, lowest = 1, highest = 0;
    std::vector<std::pair<std::int64_t, int>> edges;
    bool pan = false, fine = false;
    for (const auto& e : program.score().events) {
        if (e.instrument != live.instrument.name || e.gain == 0) continue;
        peak = std::max(peak, e.gain);
        quiet = std::min(quiet, e.gain);
        lowest = std::min(lowest, e.velocity);
        highest = std::max(highest, e.velocity);
        pan |= e.pan != 0;
        fine |= e.cents != 0;
        edges.emplace_back(e.start, 1);
        edges.emplace_back(e.end, -1);
    }
    if (edges.empty())
        return Error("music.empty", "this voice has no scored notes", "/copy_notes",
                     "pass the named voice directly to play or emit, or omit copy_notes");
    int count = 0, polyphony = 0;
    std::sort(edges.begin(), edges.end());
    for (const auto& edge : edges) polyphony = std::max(polyphony, count += edge.second);
    live.params["voice_limit"] = std::clamp(polyphony, live.instrument.keyboard.voices, 64);
    // A phrase often drives gain and timbre with the same touch. Keep
    // its absolute velocities, even when nobody played at full force.
    const bool varies = live.instrument.usesVelocity && lowest != highest;
    const bool articulation = varies && peak == quiet;
    const double loudest = peak * program.score().master;
    constexpr double kTolerance = 1.e-12;
    const bool both =
        varies && !articulation && loudest <= highest * (1 + kTolerance) &&
        std::all_of(program.score().events.begin(), program.score().events.end(),
                    [&](const music::Event& e) {
                        return e.instrument != live.instrument.name || e.gain == 0 ||
                               std::abs(e.gain / peak - e.velocity / highest) <= kTolerance;
                    });
    live.params["output_gain"] = std::min(1., both ? loudest / highest : loudest);
    if (polyphony > 64)
        live.warnings.push_back("More than 64 simultaneous voices. Older notes will be stolen.");
    if (loudest > 1) live.warnings.push_back("Copied levels scaled down so the loudest gain is 1.");
    if (fine) live.warnings.push_back("Piano-roll pitches are rounded to the nearest key.");
    if (pan) live.warnings.push_back("Per-note pan stays in the audio score.");
    if (live.instrument.usesVelocity) {
        live.params["key_dynamics"] = both ? "both" : articulation ? "articulation" : "level";
        if (!articulation && !both) {
            live.params["articulation"] = highest;
            if (lowest != highest)
                live.warnings.push_back(
                    "Both level and articulation vary. MIDI carries level and the instrument uses "
                    "the strongest articulation.");
        }
    }
    auto& phrase = live.phrase.emplace().sequence;
    phrase.length = std::llround(phrase.ppq * length);
    NoteKnobs knobs{live.instrument, program.score()};
    int soft = 0;
    for (const auto& e : program.score().events) {
        if (e.instrument != live.instrument.name || e.gain == 0) continue;
        const auto tick = std::llround(e.beat * phrase.ppq);
        const auto end = std::llround((e.beat + e.duration) * phrase.ppq);
        if (tick == end || end > phrase.length)
            return Error("music.timing", "a hit cannot be represented at 960 PPQ", "/copy_notes",
                         "lengthen the event or create the instrument without copying notes")
                .withLoc({e.line, 1});
        const double asked = 127 * (articulation || both ? e.velocity : e.gain / peak);
        const auto v = std::clamp(std::lround(asked), 1L, 127L);
        // MIDI velocity zero means note-off. A very soft hit can sound
        // markedly different even after rounding to the closest strike.
        constexpr double kOneDb = 1.1220184543019633;
        if (double(v) > asked * kOneDb || asked > double(v) * kOneDb) ++soft;
        phrase.notes.push_back({tick, end - tick, 0, static_cast<std::uint8_t>(e.pitch),
                                static_cast<std::uint8_t>(v), 0});
        for (const auto& t : e.turns)
            if (t.amount != 0) phrase.notes.back().turns.push_back(knobs.copy(t));
    }
    const auto hits = phrase.notes.size();
    phrase.canonicalize();
    if (hits != phrase.notes.size())
        live.warnings.push_back("Identical MIDI notes merged. " + std::to_string(hits) +
                                " strikes became " + std::to_string(phrase.notes.size()) +
                                (phrase.notes.size() == 1 ? " note." : " notes.") +
                                " Layer unisons inside the voice to keep them.");
    if (soft)
        live.warnings.push_back("MIDI velocity rounding changes the touch of " +
                                std::to_string(soft) +
                                (soft == 1 ? " soft strike." : " soft strikes."));
    return live;
}

namespace {
Result<fs::path> materialFile(const Live& live, const fs::path& library) {
    auto file = library / live.instrument.script / ("material-" + live.materialHash + ".wav");
    if (!detail::resolvedInside(library, file))
        return Error("music.library", "the recording would leave the script library", "/input",
                     "check the instrument folder");
    return file;
}

Status sameMaterial(const Live& live, const fs::path& file) {
    std::error_code ec;
    if (fs::is_regular_file(fs::symlink_status(file, ec)) &&
        fs::file_size(file, ec) == live.material.size()) {
        auto digest = sha256File(file);
        if (digest && *digest == "sha256:" + live.materialHash) return {};
    }
    return Error("music.library", "the instrument's saved recording has changed", "/input",
                 "keep the edited file under a different name before reinstalling");
}
}  // namespace

Status stageMaterial(Live& live, const fs::path& library) {
    if (live.material.empty()) return {};
    std::error_code ec;
    fs::create_directories(library, ec);  // a new studio has none
    auto file = materialFile(live, library);
    if (!file) return std::move(file).error();
    if (fs::exists(fs::symlink_status(*file, ec))) {
        const auto stamp = FileStamp::of(*file);
        SUPPLE_TRY(sameMaterial(live, *file));
        live.installed = stamp;
        return {};
    }
    // Beside the script's folder, which is made with the script.
    auto staged = StagedFile::write(
        *file, library / (live.instrument.script + "." + uniqueFileTag() + ".tmp"), live.material);
    if (!staged) return std::move(staged).error();
    live.recording = std::move(*staged);
    return {};
}

Result<fs::path> saveMaterial(const Live& live, const fs::path& library) {
    auto file = materialFile(live, library);
    if (!file) return file;
    if (live.installed && FileStamp::of(*file) == live.installed) return file;
    // Another window can have installed or removed it since.
    const auto placed =
        live.recording ? live.recording->place() : writeFileNew(*file, live.material);
    if (placed) return file;
    if (placed.error().code != "file.exists") return placed.error();
    SUPPLE_TRY(sameMaterial(live, *file));
    return file;
}

Result<Value> publishLive(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                          const Request& work, Live&& live) {
    auto& voice = live.instrument;
    Value out = Value::object({{"instrument", voice.name},
                               {"plugin", voice.id},
                               {"script", voice.script},
                               {"parameters", Value::object()}});
    for (const auto& [name, key] : voice.parameters) out["parameters"][name] = key;
    auto keyboard = keyboardInfo(voice.keyboard);
    if (live.phrase) {
        keyboard["gain"] = live.params["output_gain"];
        keyboard["voices"] = live.params["voice_limit"];
        if (voice.usesVelocity) {
            keyboard["dynamics"] = live.params["key_dynamics"];
            if (auto* value = live.params.find("articulation")) keyboard["articulation"] = *value;
        }
    }
    out["keyboard"] = std::move(keyboard);
    if (!voice.mappedKeys.empty()) {
        auto keys = Value::array();
        for (int key : voice.mappedKeys) keys.push_back(key);
        out["mapped_keys"] = std::move(keys);
    }
    if (voice.usesOffset) out["live_offset"] = 0.;
    if (voice.material) {
        out["requires_material"] = true;
        out["material_seconds"] = voice.material->seconds();
        out["material_rate"] = voice.material->sampleRate;
    }
    if (live.target == "source") {
        out["source"] = std::move(voice.source);
        return out;
    }
    SUPPLE_TRY(current(host, work));
    if (live.file) {
        SUPPLE_TRY(publishVoiceFile(*live.file));
        out["path"] = live.file->path;
        out["voice_hash"] = live.file->hash;
        out["bytes"] = static_cast<std::int64_t>(live.file->bytes.size());
        if (voice.material) out["includes_recording"] = true;
        return out;
    }
    if (live.target == "fx")
        SUPPLE_TRY(checkRevision(host.view(), work.installed->fx, live.compatible, live.displaced));
    if (live.target == "rack") SUPPLE_TRY(checkRack(host.view(), live.rack));
    const auto path = host.scriptDir() / voice.script / (voice.script + ".cpp");
    std::error_code ec;
    fs::create_directories(host.scriptDir(), ec);
    if (ec || !detail::resolvedInside(host.scriptDir(), path))
        return Error("music.library", "cannot install inside the script library", "/target",
                     "check the library location and write permissions");
    const dsp_commands::Host owner = dspHost(host, work.snapshot.project->sampleRate);
    auto listed = dsp_commands::installInstrument(owner, voice.script, voice.source, voice.id);
    if (!listed) return listed.error();
    if (voice.material) {
        auto file = saveMaterial(live, host.scriptDir());
        if (!file) return file.error();
        out["properties"] = Value::object({{"material", file->string()}});
        out["sample_input"] = sampleSelector(voice.script, live.materialHash);
    }
    bool editable = false;
    if (!live.origin.empty()) {
        auto saved = storeOrigin(host.scriptDir(), voice, live.origin);
        if (!saved && live.target == "fx") return saved.error();
        editable = static_cast<bool>(saved);
        if (!saved)
            live.warnings.push_back("The instrument was installed without editable source. " +
                                    saved.error().message);
    }
    out["editable"] = editable;
    if (!live.warnings.empty()) {
        out["warnings"] = Value::array();
        for (const auto& warning : live.warnings) out["warnings"].push_back(warning);
    }
    out["listed"] = *listed;
    out["path"] = path.string();
    if (live.target == "library") return out;
    if (!*listed)
        return Error("music.player", "saved " + voice.script + " but the instrument is not listed",
                     "/target",
                     "add Script Player to the plug-in search path, rescan and try again");
    if (live.target == "fx") {
        SUPPLE_TRY(reviseInstrument(host, bus, origin, work, live, out));
        return out;
    }
    if (live.target == "rack") {
        SUPPLE_TRY(installRack(bus, origin, live, out));
        return out;
    }
    return bus.transact("Make playable instrument", origin, [&]() -> Result<Value> {
        auto track = bus.execute({"track.add", Value::object({{"name", voice.name}}), origin});
        if (!track) return track.error();
        out["track"] = (*track)["track"];
        auto args = Value::object({{"track", out["track"]}, {"plugin", voice.id}});
        if (live.phrase || voice.material) {
            args["patch"] = Value::object({{"params", live.params}});
            if (voice.material)
                args["patch"]["properties"] = Value::object({{"material", out["sample_input"]}});
        }
        auto fx = bus.execute({"fx.add", std::move(args), origin});
        if (!fx) return fx.error();
        out["fx"] = (*fx)["fx"];
        if (live.phrase) {
            Commit notes;
            notes.track = *Id::parse(out["track"].asString());
            notes.name = voice.name;
            notes.position = work.position;
            notes.midi = std::move(live.phrase);
            notes.recipe = work.recipe;
            notes.recipe.outputHash = midiHash(*notes.midi);
            notes.notesOnly = true;
            auto item = commit(bus, origin, notes);
            if (!item) return item.error();
            out["item"] = (*item)["item"];
            out["take"] = (*item)["take"];
            out["notes"] = static_cast<std::int64_t>(notes.midi->sequence.notes.size());
        }
        return out;
    });
}

}  // namespace supple::engine::music_code

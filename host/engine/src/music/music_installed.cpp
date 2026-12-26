// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Turn the settings of one generated instrument back into an independent
// score. No user or project string supplies a file to open. The directory
// and its three possible filenames come from checked content digests.
#include "music/music_material.h"
#include "music/music_voice_file.h"
#include "plugins/fx_presets.h"
#include "project/media_files.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/engine/music.h>
#include <supple/product.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace supple::engine::music_code {
namespace {
using Value = json::Value;
Error unavailable(std::string message) {
    return Error(
        "music.instrument", std::move(message), "/fx",
        "reinstall the original voice from its score or instrument file, or open the score itself");
}
Error changedPatch() {
    return Error("music.instrument", "the instrument settings no longer match this voice", "/fx",
                 "check the plug-in and its knob values, then try again");
}
bool hexDigest(std::string_view value, std::size_t length) {
    return value.size() == length &&
           value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}
bool scriptDirectory(const fs::path& library, const fs::path& folder) {
    std::error_code ec;
    return fs::is_directory(fs::symlink_status(folder, ec)) &&
           detail::resolvedInside(library, folder);
}
bool ordinary(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(file, ec));
}
constexpr std::string_view kOrigin = "-- supple.music-voice/1.0 seed=";
Result<VoiceFile> parseOrigin(std::string_view text) {
    if (!text.starts_with(kOrigin))
        return unavailable("this instrument was saved by a different version");
    text.remove_prefix(kOrigin.size());
    const auto end = text.find('\n');
    if (end == text.npos || end > 10 || text.size() - end - 1 > music::kSourceBytes)
        return unavailable("invalid instrument source header");
    VoiceFile file;
    auto read = std::from_chars(text.data(), text.data() + end, file.seed);
    if (read.ec != std::errc{} || read.ptr != text.data() + end || file.seed < 0)
        return unavailable("invalid instrument seed");
    file.source = text.substr(end + 1);
    return file;
}
Result<std::string> originText(const fs::path& folder) {
    const auto path = folder / "voice.lua";
    if (ordinary(path)) {
        auto code = readTextFile(path, music::kSourceBytes + 128);
        if (code) return code;
    }
    return unavailable("no independent source was saved with this instrument");
}

// A patch can point anywhere on disk. Accept only the exact recording
// installed by the music commands with this instrument. Read the bytes
// once, then validate the hash and float WAV header before decoding.
struct Recording {
    fs::path path;
    std::string digest;
    std::uintmax_t size = 0;
    fs::file_time_type time{};
};
Error moved() {
    return Error("music.input", "the instrument's recording is missing or its library has moved",
                 "/fx",
                 "relink its original library sample or supply the new recording from a score");
}
Result<Recording> recordingAt(const fs::path& folder, const std::string& digest) {
    const auto audioFile = folder / ("material-" + digest + ".wav");
    if (!ordinary(audioFile)) return moved();
    std::error_code ec;
    const auto size = fs::file_size(audioFile, ec);
    if (ec || size > music::kMaterialFrames * 8 + 4096) return moved();
    const auto time = fs::last_write_time(audioFile, ec);
    if (ec) return moved();
    return Recording{audioFile, digest, size, time};
}
Result<Recording> libraryRecording(const fs::path& folder, const Value& patch) {
    if (!patch.isObject()) return Recording{};
    const auto* props = patch.find("properties");
    const auto* location = props && props->isObject() ? props->find("material") : nullptr;
    if (!location) return Recording{};
    if (!location->isString()) return moved();
    const auto& path = location->asString();
    if (auto stored = materialDigest(folder.filename().string(), path); !stored.empty())
        return recordingAt(folder, stored);
    constexpr std::string_view extension = ".wav";
    if (path.size() < 64 + extension.size()) return moved();
    const auto digest = path.substr(path.size() - extension.size() - 64, 64);
    if (!hexDigest(digest, 64)) return moved();
    if (path.find('\0') != path.npos) return moved();
    const fs::path claimed = std::u8string(path.begin(), path.end());
    std::error_code ec;
    if (!claimed.is_absolute() || claimed.filename() != ("material-" + digest + ".wav") ||
        (claimed.parent_path() != folder && !fs::equivalent(claimed.parent_path(), folder, ec)))
        return moved();
    return recordingAt(folder, digest);
}
Status readRecording(VoiceFile& file, const Recording& sample,
                     const std::function<bool()>& cancelled) {
    const auto& audioFile = sample.path;
    const auto& digest = sample.digest;
    auto info = audio::inspect(audioFile);
    if (!info || info->container != audio::Container::Wav || !info->floatSamples ||
        info->bitsPerSample != 32 || info->frames < 1 || info->frames > music::kMaterialFrames ||
        info->channels < 1 || info->channels > 2 || info->truncated)
        return moved();
    auto data = readFile(audioFile, music::kMaterialFrames * 8 + 4096);
    std::error_code ec;
    if (!data || data->size() != sample.size || fs::last_write_time(audioFile, ec) != sample.time ||
        ec)
        return moved();
    auto st = loadVoiceAudio(file, std::move(*data),
                             {"music-" + digest + ".wav", "sha256:" + digest, "wav",
                              info->sampleRate, info->channels, info->frames},
                             cancelled);
    if (!st && st.error().code != "job.cancelled") return moved();
    return st;
}

Status settings(music::Context& context, music::Keyboard& keyboard, const music::Instrument& voice,
                const Value& patch) {
    const auto* params = patch.find("params");
    if (!params || !params->isObject()) return changedPatch();
    if (params->size() != voice.parameters.size() + (voice.usesVelocity ? 4u : 2u))
        return changedPatch();
    // Read by semantic key. Two display names can sanitize to the same
    // spelling and receive different suffixes in the generated script.
    for (const auto& [name, key] : voice.parameters) {
        const auto* value = params->find(key);
        if (!value || !value->isNumber()) return changedPatch();
        context.controls[name] = value->asDouble();
    }
    const auto* gain = params->find("output_gain");
    const auto* count = params->find("voice_limit");
    if (!gain || !gain->isNumber() || !count || !count->isNumber()) return changedPatch();
    keyboard.gain = gain->asDouble();
    const auto voices = count->asDouble();
    if (!(voices >= 1 && voices <= 64 && std::trunc(voices) == voices)) return changedPatch();
    keyboard.voices = static_cast<int>(voices);
    if (voice.usesVelocity) {
        const auto* mode = params->find("key_dynamics");
        const auto* touch = params->find("articulation");
        if (!mode || !mode->isString() || !touch || !touch->isNumber()) return changedPatch();
        if (*mode == "level")
            keyboard.dynamics = music::Keyboard::Dynamics::Level;
        else if (*mode == "articulation")
            keyboard.dynamics = music::Keyboard::Dynamics::Articulation;
        else if (*mode != "both")
            return changedPatch();
        keyboard.articulation = touch->asDouble();
    }
    return {};
}

// The internal modulation matrix is part of the patch. A static setting
// cannot stand in for it. Metadata like notes and tags is deliberately
// omitted from extraction, just like comments in the score.
Status readable(const Value& patch) {
    if (!patch.isObject()) return changedPatch();
    for (const auto& field : patch.asObject()) {
        const auto& key = field.key;
        if (key == "routes") {
            if (!field.value.isObject() || field.value.size())
                return Error(
                    "music.instrument", "this patch uses internal modulation routes", "/fx",
                    "save a plug-in preset to keep the routes, or use a voice without them");
        } else if (key == "properties") {
            if (!field.value.isObject()) return changedPatch();
            for (const auto& property : field.value.asObject())
                if (property.key != "material") return changedPatch();
        } else if (key != "params" && key != "schema" && key != "name" && key != "author" &&
                   key != "tags" && key != "notes")
            return Error("music.instrument", "unknown instrument setting " + key, "/fx",
                         "save the full plug-in preset to preserve this setting");
    }
    return {};
}

}  // namespace

// A playing plug-in reports the last value sent by automation, including
// just after stop. Keep the stored base for those parameters. The other
// knobs can still be ahead of the model while a gesture is in flight.
Status restoreKnobBases(EngineApp& app, const model::Session& s, Id id,
                        const model::FxInstance& base, Value& patch,
                        std::vector<std::string>* warnings) {
    std::set<std::string> automated;
    for (const auto& row : s.envelopes) {
        const auto& env = *row.value;
        if (env.target.object == id && env.active && !model::hostControl(env.target))
            automated.insert(env.target.param);
    }
    if (warnings && !automated.empty())
        warnings->push_back(
            "The voice uses its saved knob settings. Automation stays on the track.");
    if (const auto* live = app.instanceOf(id); live && live->info().id == base.plugin.id)
        for (const auto& [param, key] : app.instances().automatedKeys(id)) automated.insert(key);
    if (!automated.empty()) {
        if (patch.isObject()) {
            Value defaults;
            const auto* saved = base.patch ? &*base.patch : nullptr;
            if (!saved) {
                auto values = app.fx().mergedPatch(base, Value::object(), false);
                if (!values) return values.error();
                defaults = std::move(*values);
                saved = &defaults;
            }
            auto* params = patch.find("params");
            const auto* stored = saved->find("params");
            if (!stored || !params || !params->isObject() || !stored->isObject())
                return changedPatch();
            for (const auto& key : automated) {
                const auto* value = stored->find(key);
                if (!value || !params->find(key)) return changedPatch();
                patch["params"][key] = *value;
            }
        }
    }
    if (!warnings) return {};
    for (const auto& m : s.modulations)
        if (m.value->target.object == id && m.value->enabled) {
            warnings->push_back("External modulation stays in the project.");
            break;
        }
    if (base.wet != 100 || base.oversampling != 1 || base.bypass || base.parallel)
        warnings->push_back("Mix, bypass and oversampling settings stay on the track.");
    return {};
}

Result<Installed> captureInstrument(EngineApp& app, Id fx) {
    const auto s = app.view();
    const auto* present = s.fx.find(fx);
    const auto prefix = std::string(product::kVendorId) + ".music.";
    if (!present || !isMusicInstrument(present->plugin))
        return Error("music.instrument", "this effect is not a generated music instrument", "/fx",
                     "choose the fx returned by music.instrument with target track");
    auto effect = *present;
    std::shared_ptr<const model::Blob> blob;
    SUPPLE_TRY(detail::captureLiveState(app, fx, effect, blob));
    if (effect.state || (effect.patch && !effect.patch->isObject())) return changedPatch();
    // An untouched instrument can have no patch in the model. Its defaults
    // are already in the independent voice. No player is needed to read it.
    auto patch = effect.patch ? std::move(*effect.patch) : Value();
    if (patch.isObject()) SUPPLE_TRY(readable(patch));
    std::vector<std::string> warnings;
    SUPPLE_TRY(restoreKnobBases(app, s, fx, *present, patch, &warnings));
    auto hash = "sha256:" + sha256Hex(effect.plugin.id + "\n" + json::writeCanonical(patch));
    const auto script = "music_" + effect.plugin.id.substr(prefix.size());
    const auto* recording = materialLocation(patch);
    return Installed{fx,
                     scriptHome(app.plugins().scriptFolders(), script,
                                recording && recording->isString()
                                    ? materialDigest(script, recording->asString())
                                    : std::string()),
                     script,
                     effect.plugin.id,
                     std::move(hash),
                     std::move(patch),
                     std::move(warnings)};
}

fs::path scriptHome(std::span<const fs::path> folders, const std::string& script,
                    std::string_view recording) {
    if (!recording.empty())
        for (const auto& folder : folders)
            if (ordinary(folder / script / (script + ".cpp")) &&
                ordinary(folder / script / ("material-" + std::string(recording) + ".wav")))
                return folder;
    for (const auto& folder : folders)
        if (ordinary(folder / script / (script + ".cpp"))) return folder;
    return folders.empty() ? fs::path() : folders.front();
}

// Validate on the worker before publishing. The same graph may have more
// than one spelling, for instance when two key maps have the same zeros.
Result<std::string> prepareOrigin(const fs::path& library, const music::Instrument& voice,
                                  std::string code, const std::function<bool()>& cancelled) {
    auto text = std::string(kOrigin) + std::to_string(voice.randomSeed.value_or(1)) + "\n" + code;
    const auto folder = library / voice.script;
    if (scriptDirectory(library, folder) && ordinary(folder / "voice.lua")) {
        auto existing = originText(folder);
        if (!existing) return existing.error();
        text = std::move(*existing);
    }
    auto file = parseOrigin(text);
    if (!file) return file.error();
    file->sound = voice.material;
    auto original = validateVoice(*file, cancelled);
    if (!original && original.error().code == "job.cancelled") return original.error();
    if (!original || original->source != voice.source)
        return unavailable("the saved voice does not recreate the generated script");
    return text;
}

Status storeOrigin(const fs::path& library, const music::Instrument& voice,
                   const std::string& code) {
    const auto folder = library / voice.script;
    if (!scriptDirectory(library, folder))
        return unavailable("cannot save the independent source here");
    auto saved = writeFileNew(folder / "voice.lua",
                              {reinterpret_cast<const std::uint8_t*>(code.data()), code.size()});
    if (saved || saved.error().code != "file.exists") return saved;
    auto stored = originText(folder);
    if (!stored || *stored != code) return unavailable("the existing voice source has changed");
    return {};
}

std::string sampleSelector(const std::string& script, std::string_view digest) {
    return "sample:" + script.substr(6) + ":" + std::string(digest);
}

Result<std::shared_ptr<const VoiceFile>> readSample(VoiceCache& cache,
                                                    std::span<const fs::path> folders,
                                                    std::string_view selector,
                                                    const std::function<bool()>& cancelled) {
    if (selector.size() != 104 || !selector.starts_with("sample:") ||
        !hexDigest(selector.substr(7, 32), 32) || selector[39] != ':' ||
        !hexDigest(selector.substr(40), 64))
        return Error("music.input", "invalid installed sample reference", "/input",
                     "use input.selector from music.check or sample_input from music.instrument");
    const auto script = "music_" + std::string(selector.substr(7, 32));
    const auto library = scriptHome(folders, script, selector.substr(40));
    const auto folder = library / script;
    const auto missing = [] {
        return Error("music.input", "the installed sample has moved or changed", "/input",
                     "restore its original WAV in the script library or select another recording");
    };
    if (!scriptDirectory(library, folder)) return missing();
    auto sample = recordingAt(folder, std::string(selector.substr(40)));
    if (!sample) return missing();
    VoiceFile file;
    file.hash = std::string(selector) + ":" + std::to_string(sample->size) + ":" +
                std::to_string(static_cast<long long>(sample->time.time_since_epoch().count()));
    if (auto saved = cachedVoice(cache, file.hash)) return saved;
    if (auto read = readRecording(file, *sample, cancelled); !read) {
        if (read.error().code == "job.cancelled") return read.error();
        return missing();
    }
    return rememberVoice(cache, std::move(file));
}

namespace {
struct Definition {
    VoiceFile file;
    std::string script;
    Recording sample;
};

Result<Definition> definitionOf(const fs::path& library, const std::string& name) {
    const auto folder = library / name;
    if (!scriptDirectory(library, folder))
        return unavailable("cannot find the installed instrument");
    auto code = originText(folder);
    if (!code) return code.error();
    const auto script = folder / (name + ".cpp");
    if (!ordinary(script)) return unavailable("cannot find this instrument's generated script");
    auto dsp = readTextFile(script, 1u << 20);
    if (!dsp) return unavailable("cannot read this instrument's generated script");
    auto document = parseOrigin(*code);
    if (!document) return document.error();
    document->hash = sha256Hex(*code);
    return Definition{std::move(*document), std::move(*dsp), {}};
}

bool readsMaterial(const Definition& definition) {
    return definition.script.find("\n    AudioFile material = audioFile(\"Material\")") !=
           std::string::npos;
}

Result<Definition> identify(const Installed& installed) {
    auto definition = definitionOf(installed.library, installed.script);
    if (!definition) return definition.error();
    auto& file = definition->file;
    auto sample = libraryRecording(installed.library / installed.script, installed.patch);
    if (!sample) return sample.error();
    // Always read the two short sources. Reuse the validated graph and WAV
    // for repeat key presses while the exact patch and sample are unchanged.
    file.hash = "instance:" + installed.hash + file.hash + sha256Hex(definition->script) + ":" +
                std::to_string(sample->size) + ":" +
                std::to_string(static_cast<long long>(sample->time.time_since_epoch().count()));
    definition->sample = std::move(*sample);
    return definition;
}

Result<music::Instrument> rebuild(Definition& definition, const Installed& installed,
                                  const std::function<bool()>& cancelled) {
    auto& file = definition.file;
    if (!definition.sample.path.empty())
        SUPPLE_TRY(readRecording(file, definition.sample, cancelled));
    if (definition.sample.path.empty() && readsMaterial(definition))
        return Error("music.material", "this sampler has no recording assigned",
                     "/properties/material",
                     "choose a recording in the score and make the sampler playable again");
    // Rebuild the installed defaults first. Only the reachable, extracted
    // voice can reach the second compile with today's playing settings.
    auto voice = validateVoice(file, cancelled);
    if (!voice && voice.error().code == "job.cancelled") return voice.error();
    if (!voice || voice->id != installed.plugin || voice->source != definition.script)
        return unavailable("the instrument source and the installed script no longer agree");
    return voice;
}
}  // namespace

// Only an explicit request to read or apply a word gets here. Words
// belong to the installed definition, independently of today's settings,
// modulation routes and sample. Rebuild its exact ID and script in the
// score sandbox. A sampler needs a buffer to compile against, but the
// generated player reads it at playback. Never open a recording for this.
Result<PlayerWords> installedWords(std::span<const fs::path> folders,
                                   const model::PluginRef& plugin) {
    if (!isMusicInstrument(plugin)) return unavailable("choose a generated music instrument");
    const auto script = "music_" + plugin.id.substr(plugin.id.size() - 32);
    auto definition = definitionOf(scriptHome(folders, script), script);
    if (!definition) return definition.error();
    if (readsMaterial(*definition)) {
        auto dummy = std::make_shared<audio::AudioData>();
        dummy->channels = {{0.f}, {0.f}};
        definition->file.sound = std::move(dummy);
    }
    PlayerWords words;
    const WordLookup lookup{definition->script, words};
    auto voice = validateVoice(definition->file, {}, nullptr, &lookup);
    if (!voice || voice->id != plugin.id)
        return unavailable("the instrument source and the installed script no longer agree");
    return words;
}

// Collection keeps the original defaults. Baking in the values of a
// particular player would give the same instrument a different plug-in ID.
Result<Export> collectVoice(const fs::path& path, const Installed& installed,
                            const std::function<bool()>& cancelled) {
    auto definition = identify(installed);
    if (!definition) return definition.error();
    auto voice = rebuild(*definition, installed, cancelled);
    if (!voice) return voice.error();
    auto& file = definition->file;
    return encodeVoiceFile(path.string(), *voice, std::move(file.source), file.seed, file.wav,
                           cancelled);
}

Result<std::shared_ptr<const VoiceFile>> readInstrument(VoiceCache& cache,
                                                        const Installed& installed,
                                                        const std::function<bool()>& cancelled) {
    auto definition = identify(installed);
    if (!definition) return definition.error();
    auto& file = definition->file;
    if (auto saved = cachedVoice(cache, file.hash)) return saved;
    auto voice = rebuild(*definition, installed, cancelled);
    if (!voice) return voice.error();
    if (!installed.patch.isObject()) return rememberVoice(cache, std::move(file));
    const time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, file.seed, {}};
    context.allowInstrumentOnly = true;
    context.input = file.sound;
    auto keyboard = voice->keyboard;
    SUPPLE_TRY(settings(context, keyboard, *voice, installed.patch));
    auto program = music::compile(file.source, context, cancelled);
    if (!program) {
        if (program.error().code == "job.cancelled") return program.error();
        return changedPatch();
    }
    auto adjusted = music::voiceSource(*program, file.instrument, keyboard);
    if (!adjusted) return adjusted.error();
    file.source = std::move(*adjusted);
    return rememberVoice(cache, std::move(file));
}

}  // namespace supple::engine::music_code

namespace supple::engine {
bool isMusicInstrument(const model::PluginRef& plugin) {
    const auto prefix = std::string(product::kVendorId) + ".music.";
    return plugin.format == "clap" && plugin.id.starts_with(prefix) &&
           plugin.id.size() == prefix.size() + 32 &&
           plugin.id.find_first_not_of("0123456789abcdef", prefix.size()) == std::string::npos;
}
bool sameInstrument(EngineApp& app, model::Id fx, std::string_view hash) {
    auto captured = music_code::captureInstrument(app, fx);
    return captured && captured->hash == hash;
}
}  // namespace supple::engine

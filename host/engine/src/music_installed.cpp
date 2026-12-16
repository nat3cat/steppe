// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Turn the settings of one generated instrument back into an independent
// score. No user or project string supplies a file to open. The directory
// and its three possible filenames come from checked content digests.
#include "fx_presets.h"
#include "media_files.h"
#include "music_voice_file.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/product.h>
#include <algorithm>
#include <cmath>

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
Result<std::string> originText(const fs::path& folder) {
    const auto path = folder / "voice.lua";
    if (ordinary(path)) {
        auto code = readTextFile(path, 65536);
        if (code) return code;
    }
    return unavailable("no independent source was saved with this instrument");
}

// A patch can point anywhere on disk. Accept only the exact recording
// installed by the music commands with this instrument. Read the bytes
// once, then validate the hash and float WAV header before decoding.
Status recording(VoiceFile& file, const fs::path& folder, const Value& patch,
                 const std::function<bool()>& cancelled) {
    const auto* props = patch.find("properties");
    const auto* location = props && props->isObject() ? props->find("material") : nullptr;
    if (!location) return {};
    auto moved = [] {
        return Error("music.input", "the instrument is using a different or missing recording",
                     "/fx",
                     "relink its original library sample or supply the new recording from a score");
    };
    if (!location->isString()) return moved();
    const auto& path = location->asString();
    constexpr std::string_view extension = ".wav";
    if (path.size() < 64 + extension.size()) return moved();
    const auto digest = path.substr(path.size() - extension.size() - 64, 64);
    if (!hexDigest(digest, 64)) return moved();
    const auto audioFile = folder / ("material-" + digest + ".wav");
    if (audioFile.string() != path || !ordinary(audioFile)) return moved();
    auto info = audio::inspect(audioFile);
    if (!info || info->container != audio::Container::Wav || !info->floatSamples ||
        info->bitsPerSample != 32 || info->frames < 1 || info->frames > 12000000 ||
        info->channels < 1 || info->channels > 2 || info->truncated)
        return moved();
    auto data = readFile(audioFile, 12000000u * 8 + 4096);
    if (!data) return moved();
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
}  // namespace

Result<Installed> captureInstrument(EngineApp& app, Id fx) {
    const auto* present = app.view().fx.find(fx);
    const auto prefix = std::string(product::kVendorId) + ".music.";
    if (!present || present->plugin.format != "clap" || !present->plugin.id.starts_with(prefix) ||
        !hexDigest(std::string_view(present->plugin.id).substr(prefix.size()), 32))
        return Error("music.instrument", "this effect is not a generated music instrument", "/fx",
                     "choose the fx returned by music.instrument with target track");
    auto effect = *present;
    std::shared_ptr<const model::Blob> blob;
    SUPPLE_TRY(detail::captureLiveState(app, fx, effect, blob));
    if (effect.state || (effect.patch && !effect.patch->isObject())) return changedPatch();
    // An untouched instrument can have no patch in the model. Its defaults
    // are already in the independent voice. No player is needed to read it.
    auto patch = effect.patch ? std::move(*effect.patch) : Value();
    auto hash = "sha256:" + sha256Hex(effect.plugin.id + "\n" + json::writeCanonical(patch));
    return Installed{fx,
                     app.scriptDir(),
                     "music_" + effect.plugin.id.substr(prefix.size()),
                     effect.plugin.id,
                     std::move(hash),
                     std::move(patch)};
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

Result<std::shared_ptr<const VoiceFile>> readInstrument(const Installed& installed,
                                                        const std::function<bool()>& cancelled) {
    const auto folder = installed.library / installed.script;
    if (!scriptDirectory(installed.library, folder))
        return unavailable("cannot find the installed instrument");
    auto code = originText(folder);
    if (!code) return code.error();
    const auto script = folder / (installed.script + ".cpp");
    if (!ordinary(script)) return unavailable("cannot find this instrument's generated script");
    auto dsp = readTextFile(script, 1u << 20);
    if (!dsp) return unavailable("cannot read this instrument's generated script");
    VoiceFile file;
    file.source = std::move(*code);
    if (installed.patch.isObject()) SUPPLE_TRY(recording(file, folder, installed.patch, cancelled));
    // Rebuild the installed defaults first. Only the reachable, extracted
    // voice can reach the second compile with today's playing settings.
    auto voice = validateVoice(file, cancelled);
    if (!voice && voice.error().code == "job.cancelled") return voice.error();
    if (!voice || voice->id != installed.plugin || voice->source != *dsp)
        return unavailable("the instrument source and the installed script no longer agree");
    if (!installed.patch.isObject()) return std::make_shared<const VoiceFile>(std::move(file));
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
    return std::make_shared<const VoiceFile>(std::move(file));
}

}  // namespace supple::engine::music_code

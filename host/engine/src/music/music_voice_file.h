// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/music.h>
#include <memory>
#include <optional>
#include <span>
#include "commands/command_helpers.h"
#include "project/staged_file.h"

namespace supple::engine::music_code {
// A control can keep its spelling but acquire a different suffix when a
// second knob has the same normalized key. A connection needs all three
// of its name, key and range to survive a revision.
struct Knob {
    std::string name;
    double minimum, maximum;
    bool operator==(const Knob&) const = default;
};
using Panel = std::map<std::string, Knob>;
Panel instrumentPanel(const music::Instrument& voice, const music::Score& score);

// The live player understands semantic knob keys. Keep the same spelling,
// limits and saturation in a copied phrase and in a later word on the roll.
struct NoteKnobs {
    const music::Instrument& voice;
    const music::Score& score;
    std::map<std::size_t, std::shared_ptr<const midi::Knob>> knobs = {};
    midi::Turn copy(const music::Turn& turn);
};

// The one of `folders` a generated instrument is read from: the first with its script and, when
// `recording` names one, that recording too. The library (the first folder) when none has them.
fs::path scriptHome(std::span<const fs::path> folders, const std::string& script,
                    std::string_view recording = {});
struct PlayerWords {
    std::string instrument;
    std::map<std::string, std::vector<midi::Turn>> words;
};
Result<PlayerWords> installedWords(std::span<const fs::path> folders,
                                   const model::PluginRef& plugin);

struct VoiceFile {
    std::string hash, instrument, source;
    int seed = 1;
    std::shared_ptr<const audio::AudioData> sound;
    std::vector<std::uint8_t> wav;
    model::MediaSource media;
    Panel panel;
    std::vector<int> mappedKeys;
};
// The dispatcher captures the settings once. Only the worker reads the
// generated script, the matching standalone voice and its local sample.
struct Installed {
    Id fx;
    fs::path library;
    std::string script, plugin, hash;
    json::Value patch;
    std::vector<std::string> warnings;
};
// Restore the underlying settings of automated knobs in a captured patch.
// Include warnings when reading a voice separately from its track.
Status restoreKnobBases(EngineApp& app, const model::Session& s, Id id,
                        const model::FxInstance& base, json::Value& patch,
                        std::vector<std::string>* warnings = nullptr);
Result<Installed> captureInstrument(EngineApp& app, Id fx);
Result<std::string> prepareOrigin(const fs::path& library, const music::Instrument& voice,
                                  std::string code, const std::function<bool()>& cancelled);
Status storeOrigin(const fs::path& library, const music::Instrument& voice,
                   const std::string& code);
struct VoiceCache;
std::shared_ptr<const VoiceFile> cachedVoice(VoiceCache& cache, std::string_view key);
std::shared_ptr<const VoiceFile> rememberVoice(VoiceCache& cache, VoiceFile&& file);
Result<std::shared_ptr<const VoiceFile>> readInstrument(VoiceCache& cache,
                                                        const Installed& installed,
                                                        const std::function<bool()>& cancelled);
// An installed sample outlives revisions and the effect that installed it.
// Its selector names just the script directory and the immutable WAV.
std::string sampleSelector(const std::string& script, std::string_view digest);
Result<std::shared_ptr<const VoiceFile>> readSample(VoiceCache& cache,
                                                    std::span<const fs::path> folders,
                                                    std::string_view selector,
                                                    const std::function<bool()>& cancelled);
// Looking up definitions requires an exact script match in place of the
// sound check. A stand-in recording may not be playable.
struct WordLookup {
    std::string_view script;
    PlayerWords& result;
};
// Rebuild a voice from its code. The caller compares the script with the
// installed one; nothing in an installed text is trusted.
Result<music::Instrument> validateVoice(VoiceFile& file, const std::function<bool()>& cancelled,
                                        const music::Instrument* original = nullptr,
                                        const WordLookup* lookup = nullptr);
Status loadVoiceAudio(VoiceFile& file, std::vector<std::uint8_t> wav,
                      const model::MediaSource& media, const std::function<bool()>& cancelled);
std::shared_ptr<VoiceCache> makeVoiceCache();

struct Export {
    std::string path, bytes, hash;
    std::string name;
    double seconds = 0;
    std::optional<StagedFile> staged;
};
Result<Export> collectVoice(const fs::path& path, const Installed& installed,
                            const std::function<bool()>& cancelled);
Result<Export> encodeVoiceFile(const std::string& path, const music::Instrument& voice,
                               std::string source, int seed, std::span<const std::uint8_t> wav,
                               const std::function<bool()>& cancelled);
// On the worker: writes the file, to wait beside its place or in `folder`.
Status stageVoiceFile(Export& file, std::shared_ptr<PendingFolder> folder = nullptr);
// Gives a staged file its name.
Status publishVoiceFile(const Export& file);
Result<std::shared_ptr<const VoiceFile>> readVoiceFile(VoiceCache& cache, const std::string& path,
                                                       const std::optional<std::string>& expected,
                                                       const std::function<bool()>& cancelled);
}  // namespace supple::engine::music_code

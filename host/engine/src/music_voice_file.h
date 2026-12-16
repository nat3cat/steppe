// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/music.h>
#include "command_helpers.h"

namespace supple::engine::music_code {
struct VoiceFile {
    std::string hash, instrument, source;
    int seed = 1;
    std::shared_ptr<const audio::AudioData> sound;
    std::vector<std::uint8_t> wav;
    model::MediaSource media;
};
struct VoiceCache;
std::shared_ptr<VoiceCache> makeVoiceCache();

struct Export {
    std::string path, bytes, hash;
};
Result<Export> encodeVoiceFile(const std::string& path, const music::Instrument& voice,
                               std::string source, int seed, std::span<const std::uint8_t> wav,
                               const std::function<bool()>& cancelled);
Status publishVoiceFile(const Export& file);
Result<std::shared_ptr<const VoiceFile>> readVoiceFile(VoiceCache& cache, const std::string& path,
                                                       const std::optional<std::string>& expected,
                                                       const std::function<bool()>& cancelled);
}  // namespace supple::engine::music_code

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Metadata helpers shared by the writers (metadata.cpp).
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "supple/audio/audio_file.h"

namespace supple::audio::detail {
// The chunks of a WAV before its fmt chunk (bext) and after its audio, which
// ends on an even byte (LIST INFO, cue, adtl).
std::vector<std::uint8_t> wavFront(const FileMetadata& metadata);
std::vector<std::uint8_t> wavBehind(const FileMetadata& metadata);
// The blocks after a FLAC's STREAMINFO: VORBIS_COMMENT and PICTURE, or none.
Result<std::vector<std::uint8_t>> flacTagBlocks(const FileTags& tags);
// "audio.encode" unless the channels are equally long.
Status checkLengths(const AudioData& data);
}  // namespace supple::audio::detail

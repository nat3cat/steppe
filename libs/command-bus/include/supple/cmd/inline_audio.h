// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Inline audio for audio-capable agents (ADR-0105, command-bus.md §4.3).
// A render command asked for `include_audio` names the files an MCP adapter
// attaches as `type: "audio"` content blocks: its result carries
// `inline_audio: [{path, mime_type, bytes}]`, never the audio itself, so the
// result stays small for every other client and the base64 payload is made
// once, by the adapter, from the file. Main/worker threads only.
#pragma once

#include <supple/json/json.h>

#include <cstddef>
#include <filesystem>
#include <span>
#include <string_view>

namespace supple::cmd {
class Context;

// What one result may name in all: the raw bytes of its files (base64 adds a
// third, so about 21.4 MiB on the wire, well inside the 64 MiB MCP output
// budget beside the text and structured copies of the result) and the files.
inline constexpr std::size_t kInlineAudioMaxBytes = std::size_t{16} << 20;
inline constexpr std::size_t kInlineAudioMaxFiles = 8;

// The MIME type of an audio file the adapter attaches, by extension (either
// case): audio/wav (.wav), audio/mpeg (.mp3), audio/ogg (.ogg), audio/flac
// (.flac), audio/aiff (.aif, .aiff). Empty for anything else.
std::string_view audioMimeType(const std::filesystem::path& path);

// Adds `inline_audio` to `result` (an object) for `files`, in order, while
// they fit the budgets above; a file that does not fit, and every file after
// it, goes to `inline_audio_omitted: [{path, bytes?, reason}]` instead, with
// one warning `render.inline_audio` (reason `too_large`, `too_many` or
// `unreadable`) at `warningPath`. The descriptors' sizes are the files' at
// this moment.
void addInlineAudio(json::Value& result, std::span<const std::filesystem::path> files, Context& ctx,
                    std::string_view warningPath = "/include_audio");
}  // namespace supple::cmd

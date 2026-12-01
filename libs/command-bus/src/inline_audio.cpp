// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/cmd/bus.h>
#include <supple/cmd/inline_audio.h>

#include <cctype>
#include <string>

namespace supple::cmd {

std::string_view audioMimeType(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    for (auto& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (extension == ".wav") return "audio/wav";
    if (extension == ".mp3") return "audio/mpeg";
    if (extension == ".ogg") return "audio/ogg";
    if (extension == ".flac") return "audio/flac";
    if (extension == ".aif" || extension == ".aiff") return "audio/aiff";
    return {};
}

void addInlineAudio(json::Value& result, std::span<const std::filesystem::path> files, Context& ctx,
                    std::string_view warningPath) {
    json::Value attached = json::Value::array();
    json::Value omitted = json::Value::array();
    std::size_t total = 0;
    std::string reason;
    for (const auto& file : files) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        const auto mime = audioMimeType(file);
        if (reason.empty()) {
            if (ec || mime.empty())
                reason = "unreadable";
            else if (attached.size() >= kInlineAudioMaxFiles)
                reason = "too_many";
            else if (size > kInlineAudioMaxBytes - total)
                reason = "too_large";
        }
        json::Value entry = json::Value::object();
        entry["path"] = file.string();
        if (!ec) entry["bytes"] = static_cast<std::int64_t>(size);
        if (!reason.empty()) {
            entry["reason"] = reason;
            omitted.push_back(std::move(entry));
            continue;
        }
        entry["mime_type"] = std::string(mime);
        total += static_cast<std::size_t>(size);
        attached.push_back(std::move(entry));
    }
    result["inline_audio"] = std::move(attached);
    if (!omitted.size()) return;
    const auto count = std::to_string(omitted.size());
    if (reason == "too_many")
        ctx.warn("render.inline_audio",
                 count + " file(s) not attached: at most " + std::to_string(kInlineAudioMaxFiles) +
                     " files per result; read the rest by path, or render fewer files",
                 std::string(warningPath), reason);
    else if (reason == "too_large")
        ctx.warn("render.inline_audio",
                 count + " file(s) not attached: inline audio is at most " +
                     std::to_string(kInlineAudioMaxBytes >> 20) +
                     " MiB per result; use preview: true or a shorter range (start_bar, bars)",
                 std::string(warningPath), reason);
    else
        ctx.warn("render.inline_audio",
                 count + " file(s) not attached: not a readable audio file; read it by path",
                 std::string(warningPath), reason);
    result["inline_audio_omitted"] = std::move(omitted);
}
}  // namespace supple::cmd

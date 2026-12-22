// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render commands' replies as the dialog lists them: the files a render
// will write, and those it wrote.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "supple/json/value.h"

namespace supple::gui {

// "WAV", "Ogg Vorbis"; an unknown format as it is.
std::string formatLabel(const std::string& format);
std::string fileName(const std::string& path);
std::string filesText(std::size_t count);  // "1 file", "3 files"

// render.dry-run's files, a line each: "song.wav  (12.00 s)  WAV + MP3  exists".
struct RenderPreview {
    std::string lines;
    std::size_t files = 0;  // to be written: those skipped are not counted
};
RenderPreview renderPreview(const json::Value& reply);

// What a render, or a whole queue, wrote and skipped.
struct RenderedFiles {
    std::string lines;               // a line each, with its loudness and other formats
    std::vector<json::Value> files;  // the engine's entry for each file written
    std::vector<std::string> paths;
};
RenderedFiles renderedFiles(const json::Value& reply);

}  // namespace supple::gui

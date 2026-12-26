// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_replies.h"

#include <cstdio>
#include <filesystem>
#include <utility>

#include "supple/json/get.h"

namespace supple::gui {
namespace {

template <class... Args>
std::string formatted(const char* format, Args... args) {
    char text[64];
    std::snprintf(text, sizeof text, format, args...);
    return text;
}

void addLine(std::string& lines, const std::string& line) {
    if (!lines.empty()) lines += '\n';
    lines += line;
}

std::string fileLine(const json::Value& file) {
    return fileName(json::text(file, "path")) +
           formatted("  (%.2f s)", json::number(file, "seconds"));
}

// A file written: its loudness, then its other formats with their checks, and what went
// wrong beside it.
std::string writtenLine(const json::Value& file) {
    std::string line = fileLine(file);
    if (const json::Value* analysis = file.find("analysis"))
        if (const json::Value* loudness = analysis->find("loudness"))
            for (const auto& [key, unit] :
                 {std::pair{"integrated_lufs", "LUFS"}, std::pair{"true_peak_dbtp", "dBTP"}})
                if (const json::Value* v = loudness->find(key); v && v->isNumber())
                    line += formatted("  %.1f %s", v->asDouble(), unit);
    for (const json::Value& output : json::items(file, "outputs")) {
        line += "\n    " + fileName(json::text(output, "path"));
        if (const json::Value* checks = output.find("checks"))
            for (const auto& [key, unit] :
                 {std::pair{"loudness", "LUFS"}, std::pair{"true_peak", "dBTP"}})
                if (const json::Value* c = checks->find(key))
                    line += formatted("  %s %.1f %s", json::flag(*c, "ok") ? "ok" : "FAIL",
                                      json::number(*c, "measured", -1000), unit);
    }
    for (const json::Value& warning : json::items(file, "warnings"))
        if (warning.isString()) line += "\n    " + warning.asString();
    return line;
}

}  // namespace

std::string formatLabel(const std::string& format) {
    for (const auto& [name, label] : {std::pair{"wav", "WAV"},
                                      {"aiff", "AIFF"},
                                      {"flac", "FLAC"},
                                      {"mp3", "MP3"},
                                      {"vorbis", "Ogg Vorbis"}})
        if (format == name) return label;
    return format;
}

std::string fileName(const std::string& path) {
    return std::filesystem::path(path).filename().string();
}

std::string filesText(std::size_t count) {
    return std::to_string(count) + (count == 1 ? " file" : " files");
}

RenderPreview renderPreview(const json::Value& reply) {
    RenderPreview out;
    for (const json::Value& file : json::items(reply, "files")) {
        std::string formats;
        for (const json::Value& output : json::items(file, "outputs"))
            formats += (formats.empty() ? "" : " + ") + formatLabel(json::text(output, "format"));
        const bool skip = json::flag(file, "skip");
        addLine(out.lines, fileLine(file) + "  " + formats +
                               (skip                         ? "  exists: skipped"
                                : json::flag(file, "exists") ? "  exists"
                                                             : ""));
        if (!skip) ++out.files;
    }
    if (out.lines.empty()) out.lines = "no files";
    return out;
}

RenderedFiles renderedFiles(const json::Value& reply) {
    RenderedFiles out;
    std::string skipped;
    auto add = [&](const json::Value& file) {
        const std::string path = json::text(file, "path");
        if (path.empty()) return;
        out.paths.push_back(path);
        out.files.push_back(file);
        addLine(out.lines, writtenLine(file));
    };
    auto addRender = [&](const json::Value& render) {
        for (const json::Value& file : json::items(render, "files")) add(file);
        for (const json::Value& file : json::items(render, "skipped"))
            addLine(skipped, fileName(json::text(file, "path")) + "  skipped (" +
                                 json::text(file, "reason") + ")");
    };
    if (reply.find("renders")) {  // a queue's
        for (const json::Value& render : json::items(reply, "renders")) addRender(render);
    } else if (!reply.find("files")) {
        add(reply);  // a mix answers its one file
    }
    addRender(reply);
    if (!skipped.empty()) addLine(out.lines, skipped);
    if (out.lines.empty()) out.lines = "no files";
    return out;
}

}  // namespace supple::gui

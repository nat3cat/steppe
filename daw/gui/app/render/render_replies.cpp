// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_replies.h"

#include <cstdio>
#include <filesystem>
#include <tuple>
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

// The two readings of a file: as the check of what was written has them, with its verdict, or
// else as the render's analysis does.
std::string readings(const json::Value* checks, const json::Value* loudness) {
    std::string out;
    for (const auto& [check, reading, unit] : {std::tuple{"loudness", "integrated_lufs", "LUFS"},
                                               std::tuple{"true_peak", "true_peak_dbtp", "dBTP"}}) {
        if (const json::Value* c = checks ? checks->find(check) : nullptr)
            out += formatted("  %s %.1f %s", json::flag(*c, "ok") ? "ok" : "FAIL",
                             json::number(*c, "measured", -1000), unit);
        else if (const json::Value* v = loudness ? loudness->find(reading) : nullptr;
                 v && v->isNumber())
            out += formatted("  %.1f %s", v->asDouble(), unit);
    }
    return out;
}

// A file written with its readings, then its other formats with their checks, and what went
// wrong beside it. The first of its outputs is the file itself.
std::string writtenLine(const json::Value& file) {
    const std::string path = json::text(file, "path");
    const json::Value* checks = nullptr;
    std::string others;
    for (const json::Value& output : json::items(file, "outputs")) {
        const std::string name = json::text(output, "path");
        if (name == path)
            checks = output.find("checks");
        else
            others += "\n    " + fileName(name) + readings(output.find("checks"), nullptr);
    }
    const json::Value* analysis = file.find("analysis");
    std::string line =
        fileLine(file) + readings(checks, analysis ? analysis->find("loudness") : nullptr) + others;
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

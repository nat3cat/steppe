// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render_names.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>

#include "supple/base/paths.h"
#include "supple/model/numeric.h"

namespace supple::engine {
namespace fs = std::filesystem;

std::string compactNumber(double v) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(3) << v;
    std::string s = out.str();
    while (s.ends_with('0')) s.pop_back();
    if (s.ends_with('.')) s.pop_back();
    return s;
}

namespace {
std::string pad(std::int64_t n, int width) {
    std::ostringstream out;
    out << std::setw(width) << std::setfill('0') << n;
    return out.str();
}
std::string localTime(const char* format) {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm t{};
#if defined(_WIN32)
    localtime_s(&t, &now);
#else
    localtime_r(&now, &t);
#endif
    char text[16];
    std::strftime(text, sizeof text, format, &t);
    return text;
}
Result<std::string> token(std::string_view name, const RenderNames& d) {
    auto colon = name.find(':');
    const std::string key(name.substr(0, colon));
    const std::string arg =
        colon == std::string_view::npos ? "" : std::string(name.substr(colon + 1));
    if (key == "project" && arg.empty()) return d.project;
    if (key == "track" && arg.empty()) return d.track;
    if (key == "folder_path" && arg.empty()) return d.folderPath;
    if (key == "region" && arg.empty()) return d.region;
    if (key == "marker" && arg.empty()) return d.marker;
    if (key == "item" && arg.empty()) return d.item;
    if (key == "take" && arg.empty()) return d.take;
    if (key == "format" && arg.empty()) return d.format;
    if (key == "sample_rate" && arg.empty()) return std::to_string(d.sampleRate);
    if (key == "bit_depth" && arg.empty())
        return d.bitDepth ? std::to_string(d.bitDepth) : std::string();
    if (key == "version" && arg.empty()) return std::to_string(d.version);
    // Branch names may hold "/" (agent/claude/darker): one folder level, not several.
    if (key == "branch" && arg.empty()) {
        std::string folder = d.branch;
        std::replace(folder.begin(), folder.end(), '/', '-');
        return folder;
    }
    if (key == "track_number" || key == "region_number" || key == "counter") {
        if (!arg.empty() &&
            (arg.size() > 3 || arg[0] != '0' ||
             !std::all_of(arg.begin(), arg.end(), [](unsigned char c) { return std::isdigit(c); })))
            return Error("render.pattern", "invalid number format", "/pattern", "use :02 or :03");
        int width = 1;
        if (!arg.empty()) {
            width = 0;
            for (char c : arg) width = width * 10 + (c - '0');
        }
        return pad(key == "track_number"    ? d.trackNumber
                   : key == "region_number" ? d.regionNumber
                                            : d.counter,
                   width);
    }
    if (key == "start") {
        if (arg == "beats") return compactNumber(d.startBeats);
        if (arg == "seconds") return compactNumber(d.startSeconds);
        if (arg == "timecode") {
            if (!model::checkedSamples(d.startSeconds, 1, "/start_beat") || d.startSeconds < 0)
                return model::numericError("/start_beat");
            const auto sec = static_cast<std::int64_t>(d.startSeconds);
            return pad(sec / 3600, 2) + "-" + pad((sec / 60) % 60, 2) + "-" + pad(sec % 60, 2);
        }
    }
    if (key == "date" && arg == "YYYY-MM-DD") return localTime("%Y-%m-%d");
    if (key == "time" && arg == "HH-mm-ss") return localTime("%H-%M-%S");
    return Error("render.pattern", "unknown or invalid token {" + std::string(name) + "}",
                 "/pattern",
                 "the tokens are project, track, track_number, folder_path, region, "
                 "region_number, marker, item, take, branch, version, counter, format, "
                 "sample_rate, bit_depth, start:beats, start:seconds, start:timecode, "
                 "date:YYYY-MM-DD and time:HH-mm-ss; numbers take a width (:02)");
}
// Pattern arguments are literal quoted strings. Delimiters inside them do
// not end a token or start another filter; the language has no quote escapes.
std::size_t unquotedDelimiter(std::string_view text, char delimiter, std::size_t from = 0) {
    bool quoted = false;
    for (std::size_t i = from; i < text.size(); ++i) {
        if (text[i] == '\"')
            quoted = !quoted;
        else if (!quoted && text[i] == delimiter)
            return i;
    }
    return std::string_view::npos;
}

// A UTF-8 character is not cut in half.
std::string firstCharacters(const std::string& text, std::size_t count) {
    std::size_t end = 0;
    for (; end < text.size(); ++end)
        if ((static_cast<unsigned char>(text[end]) & 0xC0) != 0x80 && count-- == 0) break;
    return text.substr(0, end);
}

Status applyFilter(const std::string& filter, std::string& value) {
    if (filter == "lower")
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return std::tolower(c); });
    else if (filter == "upper")
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return std::toupper(c); });
    else if (filter.starts_with("max(") && filter.ends_with(')')) {
        const std::string n = filter.substr(4, filter.size() - 5);
        std::size_t maximum = 0;
        const auto parsed = std::from_chars(n.data(), n.data() + n.size(), maximum);
        if (n.empty() || parsed.ec != std::errc{} || parsed.ptr != n.data() + n.size())
            return Error("render.pattern", "invalid max filter", "/pattern",
                         "use max with a nonnegative integer, for example {track|max(8)}");
        value = firstCharacters(value, maximum);
    } else if (filter.starts_with("replace(\"") && filter.ends_with("\")")) {
        const auto mid = filter.find('"', 9);
        if (mid == std::string::npos || filter.substr(mid, 3) != "\",\"" ||
            filter.find('"', mid + 3) != filter.size() - 2)
            return Error("render.pattern", "invalid replace filter", "/pattern",
                         "use replace(\"from\",\"to\") with two balanced literal quoted strings");
        const std::string from = filter.substr(9, mid - 9),
                          to = filter.substr(mid + 3, filter.size() - mid - 5);
        if (from.empty())
            return Error("render.pattern", "empty replace source", "/pattern",
                         "provide a nonempty first argument to replace, for example "
                         "replace(\" \",\"_\")");
        for (std::size_t at = 0; (at = value.find(from, at)) != std::string::npos; at += to.size())
            value.replace(at, from.size(), to);
    } else
        return Error("render.pattern", "unknown filter " + filter, "/pattern",
                     "use balanced token braces and literal quoted replace arguments with "
                     "the filters lower, upper, max or replace");
    return {};
}

bool separator(char c) { return c == '-' || c == '_' || c == '.' || c == ' '; }
}  // namespace

Result<std::string> expandRenderText(std::string_view pattern, const RenderNames& d) {
    std::string out;
    for (std::size_t i = 0; i < pattern.size();) {
        if (pattern[i] != '{') {
            if (pattern[i] == '}')
                return Error("render.pattern", "unmatched }", "/pattern",
                             "remove the unmatched } from pattern or include it inside a quoted "
                             "replace argument");
            out += pattern[i++];
            continue;
        }
        auto end = unquotedDelimiter(pattern, '}', i + 1);
        if (end == std::string_view::npos)
            return Error("render.pattern", "unclosed {", "/pattern",
                         "close each token with } and each replace argument with a double quote");
        std::string inside(pattern.substr(i + 1, end - i - 1));
        auto pipe = unquotedDelimiter(inside, '|');
        auto value = token(std::string_view(inside).substr(0, pipe), d);
        if (!value) return std::move(value).error();
        while (pipe != std::string::npos) {
            auto next = unquotedDelimiter(inside, '|', pipe + 1);
            std::string filter =
                inside.substr(pipe + 1, next == std::string::npos ? next : next - pipe - 1);
            SUPPLE_TRY(applyFilter(filter, *value));
            pipe = next;
        }
        bool removedSeparator = false;
        if (value->empty() && !out.empty() && separator(out.back())) {
            out.pop_back();
            removedSeparator = true;
        } else
            out += *value;
        i = end + 1;
        if (value->empty() && !removedSeparator && i < pattern.size() && separator(pattern[i])) ++i;
    }
    return out;
}

Result<std::string> expandRenderName(std::string_view pattern, RenderNames d) {
    for (std::string* name : {&d.project, &d.track, &d.region, &d.marker, &d.item, &d.take})
        std::replace_if(
            name->begin(), name->end(), [](char c) { return c == '/' || c == '\\'; }, '-');
    auto expanded = expandRenderText(pattern, d);
    if (!expanded) return std::move(expanded).error();
    const std::string& text = *expanded;
    if (text.find('\0') != std::string::npos)
        return Error("render.path", "render name contains a NUL byte", "/pattern",
                     "remove NUL bytes from the pattern and its token values");
    std::string out;
    bool inside = !fs::path(text).has_root_path();
    for (std::size_t from = 0; inside && from <= text.size();) {
        const auto end = std::min(text.find('/', from), text.size());
        const auto part = std::string_view(text).substr(from, end - from);
        inside = part != "..";
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            out += paths::portableName(part);
        }
        from = end + 1;
    }
    if (!inside || out.empty())
        return Error("render.path", "render name escapes the renders directory", "/pattern",
                     "use a relative name without ..");
    return out;
}

}  // namespace supple::engine

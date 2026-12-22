// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_patch.h"

#include <supple/music/music.h>

#include <algorithm>
#include <vector>

namespace supple::engine::music_code {
namespace {
using Text = std::string_view;

struct Lines {
    std::vector<std::size_t> offsets{0};
    explicit Lines(Text text) {
        // Lua treats either spelling of a paired newline as one line break.
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto ch = text[i];
            if (ch != '\n' && ch != '\r') continue;
            if (i + 1 < text.size() && text[i + 1] == (ch == '\n' ? '\r' : '\n')) ++i;
            offsets.push_back(i + 1);
        }
        offsets.push_back(text.size());
    }
    std::string location(std::size_t at) const {
        const auto next = std::upper_bound(offsets.begin(), offsets.end(), at);
        return "line " + std::to_string(next - offsets.begin()) + ", column " +
               std::to_string(at - next[-1] + 1);
    }
};

struct Match {
    std::size_t begin, end, index;
};

Result<Match> locate(Text source, const Lines& lines, const Replacement& edit, std::size_t index) {
    const auto path = "/patch/" + std::to_string(index);
    if (edit.before.empty())
        return Error("music.patch", "empty search text", path + "/old",
                     "include some text from the original score");
    std::size_t begin = 0, end = source.size();
    if (edit.line) {
        if (*edit.line <= 0 || static_cast<std::size_t>(*edit.line) >= lines.offsets.size())
            return Error("music.patch", "line outside the score", path + "/line",
                         "use a one-based line number from the original source");
        begin = lines.offsets[*edit.line - 1];
        end = lines.offsets[*edit.line];
    }
    if (edit.column) {
        if (!edit.line || *edit.column <= 0 || static_cast<std::size_t>(*edit.column) > end - begin)
            return Error("music.patch", "column needs a line and a position on it",
                         path + "/column", "use a one-based byte column or omit column");
        begin += *edit.column - 1;
        end = begin + 1;
    }
    // Only the start must be on the named line. Bound each search even
    // for multiline replacements on a large repeated source.
    const auto search = source.substr(0, std::min(source.size(), end + edit.before.size() - 1));
    const auto at = search.find(edit.before, begin);
    if (at == Text::npos)
        return Error("music.patch", "the original text was not found", path + "/old",
                     "copy old from the original score, including spaces and line breaks");
    const auto second = search.find(edit.before, at + 1);
    if (second != Text::npos)
        return Error(
            "music.patch",
            "more than one match, at " + lines.location(at) + " and " + lines.location(second),
            path + "/old",
            "give line and optionally column, or include more of the surrounding text");
    return Match{at, at + edit.before.size(), index};
}

}  // namespace

Result<std::string> patch(Text source, std::span<const Replacement> edits) {
    Lines lines(source);
    std::vector<Match> changes;
    std::size_t removed = 0, inserted = 0;
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const auto& edit = edits[i];
        auto match = locate(source, lines, edit, i);
        if (!match) return match.error();
        removed += edit.before.size();
        inserted += edit.after.size();
        changes.push_back(*match);
    }
    std::sort(changes.begin(), changes.end(), [](const Match& a, const Match& b) {
        return a.begin == b.begin ? a.index < b.index : a.begin < b.begin;
    });
    std::size_t end = 0;
    for (const auto& m : changes) {
        if (m.begin < end)
            return Error("music.patch", "overlapping changes at " + lines.location(m.begin),
                         "/patch/" + std::to_string(m.index),
                         "combine changes to the same text into one replacement");
        end = m.end;
    }
    const auto size = source.size() - removed + inserted;
    if (!size || size > music::kSourceBytes)
        return Error("music.patch", "invalid score length after editing", "/patch",
                     "leave between 1 and 65536 bytes of source");
    std::string result;
    result.reserve(size);
    end = 0;
    for (const auto& m : changes) {
        result.append(source.substr(end, m.begin - end));
        result += edits[m.index].after;
        end = m.end;
    }
    result.append(source.substr(end));
    return result;
}

void explainLines(json::Value& trace, Text source) {
    Lines lines(source);
    auto context = json::Value::object();
    std::size_t remaining = 8192;
    bool omitted = false;
    for (const auto& stage : trace.find("stages")->asArray()) {
        const auto line = static_cast<std::size_t>(stage.find("line")->asInt());
        if (!line || line >= lines.offsets.size()) continue;
        auto key = std::to_string(line);
        if (context.find(key)) continue;
        auto snippet =
            source.substr(lines.offsets[line - 1], lines.offsets[line] - lines.offsets[line - 1]);
        while (!snippet.empty() && (snippet.back() == '\r' || snippet.back() == '\n'))
            snippet.remove_suffix(1);
        if (snippet.size() > remaining) {
            omitted = true;
            continue;
        }
        remaining -= snippet.size();
        context[key] = std::string(snippet);
    }
    if (omitted) trace["lines_omitted"] = true;
    trace["lines"] = std::move(context);
}

}  // namespace supple::engine::music_code

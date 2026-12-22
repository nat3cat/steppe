// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Numbers, source positions and note descriptions as the music pages write
// them. No widgets: the requests and the page's wording are tested without a
// window.
#pragma once
#include <supple/base/chars.h>
#include <supple/engine/music_results.h>
#include <supple/json/utf8.h>
#include <supple/json/value.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>

namespace supple::gui {
namespace music_results = engine::music_results;
}
namespace supple::gui::music_ui {
using Value = json::Value;

inline std::string str(const Value& object, const char* key) {
    const auto* x = object.find(key);
    return x && x->isString() ? x->asString() : std::string();
}
inline std::string number(double n, int digits = 0) {
    char buffer[64];
    auto out = digits
                   ? std::to_chars(buffer, std::end(buffer), n, std::chars_format::general, digits)
                   : std::to_chars(buffer, std::end(buffer), n);
    return {buffer, out.ptr};
}
// The command bus uses 1-based Lua lines and byte columns. A CR and LF
// together end one line, in either order. Never normalise the draft.
inline std::size_t sourceOffset(std::string_view source, int line, int column) {
    if (line < 1 || column < 1) return source.npos;
    std::size_t pos = 0;
    while (--line > 0) {
        pos = source.find_first_of("\r\n", pos);
        if (pos == source.npos) return pos;
        const auto before = source[pos++];
        if (pos < source.size() && source[pos] == (before == '\n' ? '\r' : '\n')) ++pos;
    }
    const auto end = std::min(source.size(), source.find_first_of("\r\n", pos));
    const auto byte = pos + static_cast<std::size_t>(column - 1);
    return byte <= end ? byte : source.npos;
}

// Knob turns by control name: the requested amount and whether a limit held it.
inline std::string turnText(const music_results::Turns& turns,
                            std::size_t maxBytes = std::string::npos) {
    std::string text;
    for (const auto& [name, turn] : turns) {
        auto piece =
            "    " + name + (turn.amount < 0 ? " −" : " +") + number(std::abs(turn.amount), 6);
        if (turn.clamped) piece += " (at limit)";
        if (text.size() + piece.size() > maxBytes) {
            if (!text.empty()) return text + "    …";
            // Show at least the start of a long first name and the amount.
            // The keyboard button's full hint keeps every turn.
            auto prefix = std::string_view(name).substr(0, 20);
            if (auto cut = json::firstInvalidUtf8(prefix); cut != prefix.npos)
                prefix = prefix.substr(0, cut);
            return "    " + std::string(prefix) + "…" + piece.substr(4 + name.size());
        }
        text += piece;
    }
    return text;
}
inline bool parse(const std::string& text, double& n) {
    const auto* end = text.data() + text.size();
    const auto got = fromChars(text.data(), end, n);
    return got.ec == std::errc{} && got.ptr == end && std::isfinite(n);
}
inline bool parse(const std::string& text, int& n) {
    const auto* end = text.data() + text.size();
    const auto got = std::from_chars(text.data(), end, n);
    return got.ec == std::errc{} && got.ptr == end;
}
}  // namespace supple::gui::music_ui

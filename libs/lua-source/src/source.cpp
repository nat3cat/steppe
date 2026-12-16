// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/lua/source.h>

#include <algorithm>

namespace supple::lua::source {
namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
           static_cast<unsigned char>(c) >= 128;
}
bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool newline(char c) { return c == '\r' || c == '\n'; }
bool pair(std::string_view s, std::size_t i) {
    return i + 1 < s.size() && s[i] != s[i + 1] && newline(s[i]) && newline(s[i + 1]);
}

// The closing bracket must have exactly the same number of equals signs.
// Advance over each run once, even for an unfinished delimiter.
std::size_t longEnd(std::string_view s, std::size_t at) {
    if (at >= s.size() || s[at] != '[') return at;
    const auto open = s.find_first_not_of('=', at + 1);
    if (open == s.npos || s[open] != '[') return at;
    for (auto pos = s.find(']', open + 1); pos != s.npos; pos = s.find(']', pos + 1)) {
        const auto end = s.find_first_not_of('=', pos + 1);
        if (end == s.npos) break;
        if (s[end] == ']' && end - pos == open - at) return end + 1;
    }
    return s.size();
}

std::size_t stringEnd(std::string_view s, std::size_t i) {
    const char quote = s[i++];
    while (i < s.size() && !newline(s[i])) {
        const char ch = s[i++];
        if (ch == quote) break;
        if (ch != '\\' || i == s.size()) continue;
        if (s[i] == 'z') {
            ++i;
            while (i < s.size() && space(s[i])) ++i;
        } else {
            i += pair(s, i) ? 2 : 1;
        }
    }
    return i;
}

}  // namespace

void Scanner::advance(std::size_t end) {
    while (pos_ < end) {
        if (newline(text_[pos_])) {
            ++loc_.line;
            loc_.column = 1;
            pos_ += pair(text_, pos_) ? 2 : 1;
        } else {
            ++loc_.column;
            ++pos_;
        }
    }
}

std::optional<Token> Scanner::next() {
    const auto s = text_;
    auto i = pos_;
    while (i < s.size() && space(s[i])) ++i;
    advance(i);
    if (i == s.size()) return {};
    auto emit = [&](Kind kind, std::size_t end) {
        Token result{kind, pos_, end, loc_};
        advance(end);
        return result;
    };
    const char ch = s[i];
    if (ch == '\'' || ch == '"') return emit(Kind::String, stringEnd(s, i));
    if (s.substr(i, 2) == "--") {
        if (const auto end = longEnd(s, i + 2); end != i + 2) return emit(Kind::LongComment, end);
        return emit(Kind::Comment, std::min(s.size(), s.find_first_of("\r\n", i + 2)));
    }
    if (const auto end = longEnd(s, i); end != i) return emit(Kind::LongString, end);
    if (letter(ch)) {
        while (++i < s.size() && (letter(s[i]) || digit(s[i]))) {
        }
        return emit(Kind::Name, i);
    }
    if (digit(ch) || (ch == '.' && i + 1 < s.size() && digit(s[i + 1]))) {
        const auto head = s.substr(i, 2);
        const bool hex = head == "0x" || head == "0X";
        while (i < s.size() && (letter(s[i]) || digit(s[i]) || s[i] == '.')) {
            const auto c = s[i++];
            const bool exponent = hex ? c == 'p' || c == 'P' : c == 'e' || c == 'E';
            if (exponent && i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        }
        return emit(Kind::Number, i);
    }
    if (s.substr(i, 2) == "..") return emit(Kind::Symbol, i + (s.substr(i, 3) == "..." ? 3 : 2));
    return emit(Kind::Symbol, i + 1);
}
}  // namespace supple::lua::source

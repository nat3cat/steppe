// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "harmonic_edit.h"
#include <algorithm>
#include <charconv>
#include <cmath>

namespace supple::music::detail {

Result<Harmonics> changeLevels(const Harmonics& original, std::span<const HarmonicLevel> levels) {
    auto changed = original;
    std::bitset<Harmonics::kMax> seen;
    if (levels.empty() || levels.size() > Harmonics::kMax)
        return Error("music.harmonics", "choose one to 64 harmonics", "/swap/levels",
                     "give each harmonic number once, starting at 1");
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const auto [number, level] = levels[i];
        const auto path = "/swap/levels/" + std::to_string(i);
        if (number < 1 || number > original.count)
            return Error("music.harmonics",
                         "this sound has " + std::to_string(original.count) + " harmonics",
                         path + "/harmonic", "choose an existing harmonic, starting at 1");
        if (seen.test(number - 1))
            return Error("music.harmonics", "two levels for the same harmonic", path + "/harmonic",
                         "give each harmonic number once");
        seen.set(number - 1);
        if (!std::isfinite(level) || level < 0 || level > 1.e6)
            return Error("music.harmonics", "invalid harmonic level", path + "/level",
                         "give a linear amplitude between 0 and 1000000");
        auto& s = changed.weights[2 * (number - 1)];
        auto& c = changed.weights[2 * (number - 1) + 1];
        // A silent entry has no phase. Start it as a positive sine.
        // Scale first: even two subnormal components have a direction.
        const double scale = std::max(std::abs(s), std::abs(c));
        if (scale == 0 || level == 0) {
            s = level;
            c = 0;
        } else if (std::hypot(s, c) != level) {
            const double a = s / scale, b = c / scale;
            const double norm = std::hypot(a, b);
            s = (a / norm) * level;
            c = (b / norm) * level;
        }
    }
    if (changed == original)
        return Error("music.harmonics", "those levels are already set", "/swap/levels",
                     "try another level or listen to the original note");
    return changed;
}

namespace {
using lua::source::Kind;
using lua::source::Token;
// Recognise just a direct literal list. Parse neither arbitrary Lua
// expressions nor intermediate variables. Keep punctuation, spacing and
// comments in place, including those between a weight and its cosine.
struct Literal {
    std::string_view source;
    lua::source::Scanner scanner;
    std::optional<Token> token;
    std::vector<StageToken> changes;

    explicit Literal(std::string_view s) : source(s), scanner(s) {}

    void next() {
        do {
            token = scanner.next();
        } while (token && (token->kind == Kind::Comment || token->kind == Kind::LongComment));
    }

    bool take(std::string_view text) {
        if (!token || source.substr(token->begin, token->end - token->begin) != text) return false;
        next();
        return true;
    }

    bool separator() { return take(",") || take(";"); }

    bool start(const Token& call) {
        do {
            next();
        } while (token && token->begin <= call.begin);
        if (!take("(")) return false;
        int depth = 0;
        while (token) {
            if (depth == 0 && take(",")) return take("{");
            if (take("(") || take("{") || take("["))
                ++depth;
            else if (take(")") || take("}") || take("]")) {
                if (--depth < 0) return false;
            } else {
                if (take("function")) return false;
                next();
            }
        }
        return false;
    }

    bool number(double before, double after) {
        auto at = token;
        const bool negative = take("-");
        if (!token || token->kind != Kind::Number) return false;
        if (before != after) {
            // Do not remove a comment or a newline between a minus and a number.
            if (negative &&
                source.substr(at->end, token->begin - at->end).find_first_not_of(" \t") !=
                    source.npos)
                return false;
            at->end = token->end;
            char buf[64];
            const auto fmt = std::to_chars(buf, buf + sizeof buf, after == 0 ? 0 : after,
                                           std::chars_format::general);
            changes.push_back({*at, std::string(buf, fmt.ptr)});
        }
        next();
        return true;
    }
};
}  // namespace

std::optional<std::vector<StageToken>> harmonicTokens(std::string_view source, const Token& call,
                                                      const Harmonics& original,
                                                      const Harmonics& changed) {
    Literal l(source);
    if (!l.start(call)) return {};
    for (int i = 0; i < original.count; ++i) {
        if (i > 0 && !l.separator()) return {};
        const bool pair = l.take("{");
        auto read = [&](int j) {
            return l.number(original.weights[2 * i + j], changed.weights[2 * i + j]);
        };
        if (!read(0)) return {};
        if (pair) {
            if (!l.separator() || !read(1)) return {};
            l.separator();
            if (!l.take("}")) return {};
        }
    }
    l.separator();
    if (!l.take("}") || !l.take(")")) return {};
    return std::move(l.changes);
}
}  // namespace supple::music::detail

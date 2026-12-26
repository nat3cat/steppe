// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Whether a command declares the errors its sources answer, read from the sources.
#pragma once

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <regex>
#include <string>

#include "supple/cmd/bus.h"

namespace engine_fixture {

// Each code an Error(...) or Error{...} names in `files` (its first argument's string
// literals, to its first comma at depth 0), with the file it is in.
inline std::map<std::string, std::string> codesIn(std::initializer_list<const char*> files) {
    const std::filesystem::path root = REPOSITORY_DIR;
    REQUIRE(std::filesystem::exists(root / "host/engine/src/playback/offline.cpp"));
    std::map<std::string, std::string> out;
    const auto named = [](const std::string& text, std::size_t from) {
        return std::min(text.find("Error(", from), text.find("Error{", from));
    };
    for (const char* file : files) {
        std::ifstream in(root / file);
        REQUIRE_MESSAGE(in, file);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        for (std::size_t at = named(text, 0); at != std::string::npos; at = named(text, at + 6)) {
            if (at > 0 &&
                (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_'))
                continue;  // argsError(, launchesError(: helpers, scanned where they call Error(
            std::size_t end = at + 6;
            for (int depth = 0; end < text.size(); ++end) {
                const char c = text[end];
                if (c == '(') ++depth;
                if (c == ')' && depth-- == 0) break;
                if (c == ',' && depth == 0) break;
            }
            static const std::regex code(R"re("([a-z0-9_]+\.[a-z0-9_.]+)")re");
            const std::string first = text.substr(at + 6, end - at - 6);
            for (std::sregex_iterator i(first.begin(), first.end(), code), e; i != e; ++i)
                if (std::string((*i)[1]).rfind("schema.", 0) != 0) out.emplace((*i)[1], file);
        }
    }
    return out;
}

// Declared, exactly or by a family ("json.parse.*" declares json.parse.<what>).
inline bool declares(const supple::cmd::CommandInfo& info, const std::string& c) {
    return std::any_of(
        info.errors.begin(), info.errors.end(), [&](const supple::cmd::ErrorSpec& e) {
            return e.code == c ||
                   (e.code.ends_with(".*") && c.rfind(e.code.substr(0, e.code.size() - 1), 0) == 0);
        });
}

}  // namespace engine_fixture

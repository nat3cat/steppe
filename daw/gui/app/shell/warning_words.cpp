// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/warning_words.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

#include "supple/json/get.h"
#include "supple/product.h"

namespace supple::gui {
namespace {

constexpr const char* kUnknown = "schema.unknown_member";
constexpr const char* kNewer = "project.newer_minor";

// The engine's words up to what is said for an agent.
std::string before(const std::string& text, const std::string& what) {
    return text.substr(0, text.find(what));
}

// The engine's messages start small and end without a stop.
std::string sentence(std::string text) {
    if (text.empty()) return text;
    text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    if (text.back() != '.' && text.back() != '!' && text.back() != '?') text += '.';
    return text;
}

// A newer version's file, or one somebody wrote by hand.
std::string unknownWords(bool newer, std::size_t unknown) {
    const std::string app(product::kName);
    std::string text = newer ? "The project was saved by a newer version of " + app + "." : "";
    if (unknown == 0) return text;
    const bool one = unknown == 1;
    text += (newer ? " " : "") + (one ? std::string("One setting") : std::to_string(unknown)) +
            (one ? "" : " settings") + " in the file " + (one ? "is" : "are") + " unknown to " +
            (newer ? "this version" : app) + " and " + (one ? "was" : "were") +
            " left out. Saving over the file loses " + (one ? "it." : "them.");
    return text;
}

}  // namespace

std::vector<std::string> warningSentences(const json::Value& result) {
    std::vector<std::string> out;
    std::set<std::string> unknown;
    bool newer = false;
    for (const json::Value& w : json::items(result, "warnings")) {
        const std::string code = json::text(w, "code");
        const std::string message = json::text(w, "message");
        if (code == kUnknown) {
            unknown.insert(json::text(w, "path"));
        } else if (code == kNewer) {
            newer = true;
        } else if (code == "project.suspect_plugin") {
            out.push_back(before(message, " may crash") +
                          " may crash: an earlier crash report points at it. File > Open… asks "
                          "how to load it.");
        } else if (code == "project.media_missing") {
            out.push_back(sentence(before(message, " until project.")));
        } else if (!message.empty()) {
            out.push_back(sentence(message));
        }
    }
    if (std::string text = unknownWords(newer, unknown.size()); !text.empty())
        out.insert(out.begin(), std::move(text));
    return out;
}

std::string warningLines(const json::Value& result) {
    std::string text;
    for (const std::string& line : warningSentences(result)) text += "\n" + line;
    return text;
}

int warningsOf(const json::Value& result, const std::string& code) {
    const auto& all = json::items(result, "warnings");
    return static_cast<int>(std::ranges::count_if(
        all, [&](const json::Value& w) { return json::text(w, "code") == code; }));
}

}  // namespace supple::gui

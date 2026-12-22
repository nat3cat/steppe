// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_search.h"

#include <algorithm>
#include <utility>

#include "supple/base/ascii.h"

namespace supple::gui {

RackSearch::RackSearch(const std::string& text) {
    for (char ch : ascii::lower(text)) {
        if (ch != ' ' && ch != '\t')
            query += ch;
        else if (!query.empty() && query.back() != ' ')
            query += ' ';
    }
    if (!query.empty() && query.back() == ' ') query.pop_back();
    // Keep the query for exact names and IDs. A slash also separates
    // search terms, so mid/side finds Mid & Side.
    for (auto i = query.find_first_not_of(" /"); i != std::string::npos;) {
        const auto end = query.find_first_of(" /", i);
        auto word = query.substr(i, end - i);
        std::erase(word, '-');
        if (!word.empty()) words.push_back(std::move(word));
        i = query.find_first_not_of(" /", end);
    }
}

std::size_t RackSearch::findTerm(const std::string& text, const std::string& word) {
    const auto pos = text.find(word);
    if (pos != std::string::npos) return pos;
    // Standard panel abbreviations also find the spelled-out function.
    if (word == "lpf" || word == "vcf") return text.find("lowpass");
    if (word == "pwm") return text.find("pulse width");
    if (word == "hpf") return text.find("highpass");
    if (word == "bpf") return text.find("bandpass");
    if (word == "s&h") return std::min(text.find("sample and hold"), text.find("samplehold"));
    return std::string::npos;
}

int RackSearch::rank(const std::string& label, const std::string& id, const std::string& terms,
                     const std::vector<std::string>& tags, const std::string& related) const {
    if (words.empty()) return 0;
    const std::string name = ascii::lower(label);
    const std::string key = ascii::lower(id);
    if (name == query || key == query || key.ends_with("." + query)) return 0;
    if (name.starts_with(query)) return 1;
    if (name.find(" " + query) != std::string::npos) return 2;
    // IR is an exact tag on Imprint, but also two letters of FIR Taps.
    if (std::find(tags.begin(), tags.end(), query) != tags.end()) return 3;
    if (name.find(query) != std::string::npos) return 4;
    std::string hay = name + " " + key + " " + ascii::lower(terms);
    // Prefer a function named up front to one mentioned in passing.
    // This also lets “bandpass”, “band-pass” and “band pass” agree.
    std::erase(hay, '-');
    // A Saw jack is a closer match than a Saw option in a waveform menu.
    // Likewise a patch mentioning a sound ranks above a module's tag.
    constexpr std::size_t limit = 1024;
    std::size_t last = 0;
    for (const auto& word : words) {
        const auto at = findTerm(hay, word);
        if (at != std::string::npos)
            last = std::max(last, std::min(at, limit));
        else if (findTerm(related, word) != std::string::npos)
            last = limit + 1;
        else
            return -1;
    }
    return kTextMatch + static_cast<int>(last);
}

}  // namespace supple::gui

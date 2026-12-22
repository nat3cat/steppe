// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How the rack's module browser and its add list rank what they hold against the
// words typed (docs/specs/gui-editors.md#racks).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace supple::gui {

// Both ways of adding a module should offer the same first match. A short
// type key such as "tube" is as useful as the name on its face ("Triode").
struct RackSearch {
    std::string query;
    std::vector<std::string> words;

    explicit RackSearch(const std::string& text);

    static std::size_t findTerm(const std::string& text, const std::string& word);

    static constexpr int kTextMatch = 5;

    int rank(const std::string& label, const std::string& id, const std::string& terms,
             const std::vector<std::string>& tags, const std::string& related) const;
};

}  // namespace supple::gui

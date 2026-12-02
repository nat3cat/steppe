// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Theme tokens (docs/specs/gui.md §2, §7): widgets read named tokens, never
// literals. Loaded from `supple.theme/1.0` JSON; unknown names fall back to a
// loud magenta so a missing token is visible, not silently wrong.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "supple/base/result.h"
#include "supple/json/value.h"

namespace supple::ui {

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
    static Color hex(std::uint32_t rgb, float alpha = 1.0f) {
        return {static_cast<float>((rgb >> 16) & 0xff) / 255.0f,
                static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
                static_cast<float>(rgb & 0xff) / 255.0f, alpha};
    }
    Color withAlpha(float alpha) const { return {r, g, b, alpha}; }
    bool operator==(const Color&) const = default;
};

// A literal colour requires exactly six hexadecimal digits after #.
std::optional<Color> parseColor(std::string_view text);

// The accent (gui.md §7): the colour of the playhead, focus and selection,
// the user's pick from a fixed set (View > Accent colour). Each has hand-set
// tones for the dark and the light theme, none of them a track colour, so the
// playhead reads over an item of any colour. Tangerine is the default.
enum class Accent { Tangerine, Lime, Mint, Cyan, Cobalt, Indigo, Magenta, Rose, Silver };
inline constexpr Accent kDefaultAccent = Accent::Tangerine;
// Every accent, in the menu's order (by hue, the neutral last).
std::span<const Accent> accents();
std::string_view accentName(Accent accent);  // "tangerine", …
std::optional<Accent> accentFrom(std::string_view name);

class Theme {
  public:
    // The themes from the identity proposal (paper and ink).
    static Theme dark(Accent accent = kDefaultAccent);
    static Theme light(Accent accent = kDefaultAccent);
    // Overrides on top of `base` (every token optional).
    static Result<Theme> fromJson(const json::Value& document, const Theme& base);

    Color color(std::string_view token) const;
    // A track's colour: one of model::kTrackColors in this theme's tones
    // ("track-red", …), a literal "#rrggbb", or nothing ("" or unknown).
    std::optional<Color> trackColor(std::string_view name) const;
    float type(std::string_view token) const;    // font sizes
    float space(std::string_view token) const;   // gaps and padding
    float radius(std::string_view token) const;  // corner radii
    std::string_view name() const { return name_; }

  private:
    std::string name_;
    std::map<std::string, Color, std::less<>> colors_;
    std::map<std::string, float, std::less<>> type_, space_, radius_;
};

}  // namespace supple::ui

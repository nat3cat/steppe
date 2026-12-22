// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Widgets read named tokens (docs/specs/gui.md#designs-and-colour). Unknown
// names fall back to magenta so that a missing token stands out.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace supple::ui {

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
    static Color hex(std::uint32_t rgb, float alpha = 1.0f) {
        return {static_cast<float>((rgb >> 16) & 0xff) / 255.0f,
                static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
                static_cast<float>(rgb & 0xff) / 255.0f, alpha};
    }
    Color withAlpha(float alpha) const { return {r, g, b, alpha}; }
    // Straight RGBA interpolation. The weight belongs to the second colour.
    Color toward(Color other, float weight) const {
        return {r + (other.r - r) * weight, g + (other.g - g) * weight, b + (other.b - b) * weight,
                a + (other.a - a) * weight};
    }
    bool operator==(const Color&) const = default;
};

// Relative luminance contrast of two opaque sRGB colours.
float contrastRatio(Color a, Color b);

// A literal colour requires exactly six hexadecimal digits after #.
std::optional<Color> parseColor(std::string_view text);

// A complete set of colours, construction and typography.
enum class Design { Slate, Linen, Ion, Ochre };
inline constexpr std::array kDesigns{Design::Slate, Design::Linen, Design::Ion, Design::Ochre};
std::string_view designTitle(Design design);
std::string_view designName(Design design);
std::optional<Design> designFrom(std::string_view name);

class Theme {
  public:
    static Theme builtIn(Design design);
    static Theme dark() { return builtIn(Design::Slate); }
    static Theme light() { return builtIn(Design::Linen); }
    Design design() const { return design_; }
    // Readable foreground for an opaque accent, state or arbitrary track colour.
    Color on(Color surface) const;
    // A local palette for drawing a preview or testing a token in isolation.
    void setColor(std::string_view token, Color colour) { colors_.at(std::string(token)) = colour; }

    Color color(std::string_view token) const;
    // A track's colour: one of model::kTrackColors in this theme's tones
    // ("track-red", …), a literal "#rrggbb", or nothing ("" or unknown).
    std::optional<Color> trackColor(std::string_view name) const;
    float type(std::string_view token) const;    // font sizes
    float space(std::string_view token) const;   // gaps and padding
    float radius(std::string_view token) const;  // corner radii
    std::string_view name() const { return designName(design_); }

  private:
    Design design_ = Design::Slate;
    std::map<std::string, Color, std::less<>> colors_;
    std::map<std::string, float, std::less<>> type_, space_, radius_;
};

}  // namespace supple::ui

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/theme.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace supple::ui {

std::optional<Color> parseColor(std::string_view text) {
    if (text.size() != 7 || text.front() != '#') return std::nullopt;
    std::uint32_t rgb = 0;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data() + 1, end, rgb, 16);
    if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
    return Color::hex(rgb);
}

std::string_view designTitle(Design design) {
    switch (design) {
        case Design::Slate:
            return "Slate";
        case Design::Linen:
            return "Linen";
        case Design::Ion:
            return "Ion";
        case Design::Ochre:
            return "Ochre";
    }
    return "Slate";
}

std::string_view designName(Design design) {
    switch (design) {
        case Design::Slate:
            return "slate";
        case Design::Linen:
            return "linen";
        case Design::Ion:
            return "ion";
        case Design::Ochre:
            return "ochre";
    }
    return "slate";
}

std::optional<Design> designFrom(std::string_view name) {
    for (auto design : kDesigns)
        if (designName(design) == name) return design;
    return {};
}

Theme Theme::builtIn(Design design) {
    Theme t;
    t.design_ = design;
    const bool paper = design == Design::Linen;
    const bool ion = design == Design::Ion;
    const bool warm = design == Design::Ochre;
    // One row per role. Recessed timeline, keys and trim have separate values.
    struct Palette {
        const char* role;
        std::uint32_t slate, linen, ion, ochre;
    };
    static constexpr Palette palette[] = {
        {"piano-white", 0xe1e5e9, 0xfff8e9, 0xd6cfea, 0xf0dfbe},
        {"piano-black", 0x232733, 0x28292c, 0x121021, 0x332620},
        {"accent", 0x70f0ce, 0x194cb7, 0xd3fc63, 0xff8948},
        {"focus", 0xa5ffe6, 0x133a96, 0xe8ff9b, 0xffbd83},
        {"selection", 0x254942, 0xd8e0f5, 0x38432b, 0x603824},
        {"ground", 0x14171c, 0xe8e0d1, 0x0e0c18, 0x1c1815},
        {"panel", 0x20242b, 0xf0e9da, 0x1c192d, 0x2a241f},
        {"raised", 0x2a3039, 0xfaf5e9, 0x282340, 0x393029},
        {"rule", 0x363d47, 0xcfc4ae, 0x3f3759, 0x4c4036},
        {"well", 0x0e1115, 0xded5c2, 0x090810, 0x15110f},
        {"ink", 0xf1f4f9, 0x222429, 0xf6f2ff, 0xf9edd8},
        {"ink-quiet", 0xb3bdcc, 0x545451, 0xc3badd, 0xcfbfa8},
        {"ink-faint", 0x818d9e, 0x706b60, 0x9489b1, 0xa28f78},
        {"chrome", 0x181b20, 0xfcf7ea, 0x121021, 0x211c18},
        {"deck", 0x252a31, 0xeee6d6, 0x1a162b, 0x312921},
        {"key", 0x343b45, 0xfff9eb, 0x30294c, 0x43392f},
        {"key-edge", 0x48515e, 0xc1b7a4, 0x4f436c, 0x645243},
        {"hover", 0x444e5b, 0xe4e3e2, 0x453a64, 0x544638},
        {"field", 0x191d23, 0xfffbf1, 0x141125, 0x211b17},
        {"lane", 0x191d23, 0xf5eede, 0x131021, 0x211d19},
        {"lane-alt", 0x1d2128, 0xf0e8d8, 0x17132a, 0x25201b},
        {"grid", 0x343b46, 0xc7baa4, 0x322b49, 0x443b32},
        {"grid-beat", 0x262c34, 0xe3dac6, 0x201b32, 0x332c26},
        {"rail", 0x101318, 0xbeb39c, 0x0b0914, 0x171310},
        {"cap", 0xc7d1dc, 0x2b333d, 0xc5afff, 0xe4c098},
        {"cap-ink", 0x161c24, 0xffffff, 0x180e37, 0x3f2b1a},
        {"shadow", 0x040508, 0x333537, 0x04020b, 0x0f0904},
        {"white", 0xffffff, 0xffffff, 0xffffff, 0xfff9ec},
        {"black", 0x091017, 0x0b1018, 0x0e091d, 0x19100c},
        {"channel", 0x83bbff, 0x326aa8, 0x8cabff, 0x98c2c0},
        {"buss", 0xffc374, 0x98600d, 0xffbc77, 0xe5b16f},
        {"master", 0xff776f, 0xc33739, 0xff6d94, 0xff916f},
        {"meter-clip", 0xe0503c, 0xe0503c, 0xff477d, 0xfe6449},
        {"armed", 0xff656f, 0xc92b39, 0xff547e, 0xf57260},
        {"agent", 0xc6abff, 0x6f42ac, 0xc997ff, 0xdcb1f0},
        {"meter", 0x69e3a6, 0x007858, 0x6dffc4, 0xc7db84},
        {"meter-hot", 0xffc75c, 0x995607, 0xffcd67, 0xffb347},
        {"mute", 0xff946d, 0xb44c16, 0xff825b, 0xf28b54},
        {"solo", 0xffd664, 0x976308, 0xffd14b, 0xffd671},
        {"polarity", 0x66d0ef, 0x156282, 0x4fdcf2, 0x90ced7},
        {"mono", 0xc49af2, 0x813796, 0xd691ff, 0xcaa0ef},
        {"midi-send", 0x73d8d6, 0x086d70, 0x78e3ff, 0xa6dacb},
        {"track-red", 0xff827f, 0xd34645, 0xff5c87, 0xdf7762},
        {"track-orange", 0xffad69, 0xc36424, 0xff925d, 0xe99a54},
        {"track-yellow", 0xf2d077, 0xb58712, 0xffdf68, 0xe5c469},
        {"track-green", 0x9bdb8f, 0x428359, 0x8dea68, 0xa7bf80},
        {"track-teal", 0x54d5c5, 0x11847e, 0x3de8cf, 0x72b7aa},
        {"track-blue", 0x76b3fa, 0x3275ba, 0x62b7ff, 0x84aace},
        {"track-violet", 0xb79bfe, 0x8259b9, 0xc08aff, 0xbd94c0},
        {"track-grey", 0xa2aec4, 0x667586, 0xa99fca, 0xb8ab99},
        {"signal-audio", 0xffbe6d, 0xa16413, 0xffbf62, 0xedaf6b},
        {"signal-pitch", 0x7ab2ff, 0x266ab4, 0x67aeff, 0x94bedc},
        {"signal-gate", 0xff7b84, 0xbd384b, 0xff6699, 0xfd8470},
        {"signal-cv", 0xc0a1ff, 0x783ab6, 0xca90ff, 0xcb99c8},
        {"signal-unipolar", 0x9bdd7f, 0x41772d, 0xa8e972, 0xbed68d},
        {"signal-phase", 0x4fd2c4, 0x097774, 0x4ae8cf, 0x65c8a4},
        {"jack-hole", 0x060709, 0x22242b, 0x070510, 0x0d0a09},
        {"module", 0x282e37, 0xfbf5e4, 0x252039, 0x322a23},
        {"module-title", 0x343c47, 0xe9dfc9, 0x392f56, 0x42362a},
        {"module-well", 0x161a20, 0xe4d9c4, 0x100c1d, 0x1b1613},
    };
    for (const auto& entry : palette)
        t.colors_[entry.role] = Color::hex(paper  ? entry.linen
                                           : ion  ? entry.ion
                                           : warm ? entry.ochre
                                                  : entry.slate);
    t.colors_["playing"] = t.color("meter");
    // Paper stock, black ink and overload ink for the analogue master gauges.
    t.colors_["dial-paper"] = Color::hex(0xf9daa3);
    t.colors_["dial-print"] = Color::hex(0x392417);
    t.colors_["dial-hot"] = Color::hex(0xb93a1c);
    t.type_ = {{"caption", 11},
               {"small", 12},
               {"body", 14},
               {"title", 17},
               {"display", paper ? 25.f : 22.f},
               {"mono", 13},
               {"heading", paper ? 15.f : 14.f},
               {"micro", 10}};
    t.space_ = {{"xs", 4}, {"s", 8}, {"m", 12}, {"l", 16}, {"xl", 24}};
    t.radius_ = {{"s", paper  ? 2.f
                       : ion  ? 9.f
                       : warm ? 3.f
                              : 5.f},
                 {"m", paper  ? 3.f
                       : ion  ? 12.f
                       : warm ? 5.f
                              : 7.f},
                 {"l", paper ? 4.f
                       : ion ? 16.f
                             : 11.f},
                 {"clip", paper  ? 1.f
                          : ion  ? 7.f
                          : warm ? 2.f
                                 : 4.f}};
    return t;
}

namespace {
// Add the contrast formula's flare term once per colour.
float luminanceOffset(Color c) {
    auto linear = [](float v) {
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b) + 0.05f;
}
}  // namespace

float contrastRatio(Color a, Color b) {
    const float x = luminanceOffset(a), y = luminanceOffset(b);
    return std::max(x, y) / std::min(x, y);
}

Color Theme::on(Color surface) const {
    const Color light = color("white"), dark = color("black");
    const float y = luminanceOffset(surface), high = luminanceOffset(light),
                low = luminanceOffset(dark);
    // A project's mid-tone can be too close to both tinted inks. Use
    // the full sRGB range only for that narrow band.
    if (y / low < 4.5f && high / y < 4.5f)
        return y * y > 1.05f * .05f ? Color::hex(0) : Color::hex(0xffffff);
    return y * y > high * low ? dark : light;
}

std::optional<Color> Theme::trackColor(std::string_view name) const {
    if (name.starts_with('#')) return parseColor(name);
    if (name.empty()) return std::nullopt;
    auto it = colors_.find("track-" + std::string(name));
    if (it == colors_.end()) return std::nullopt;
    return it->second;
}

Color Theme::color(std::string_view token) const {
    auto it = colors_.find(token);
    return it != colors_.end() ? it->second : Color::hex(0xff00ff);
}

float Theme::type(std::string_view token) const {
    auto it = type_.find(token);
    return it != type_.end() ? it->second : 14.0f;
}

float Theme::space(std::string_view token) const {
    auto it = space_.find(token);
    return it != space_.end() ? it->second : 8.0f;
}

float Theme::radius(std::string_view token) const {
    auto it = radius_.find(token);
    return it != radius_.end() ? it->second : 3.0f;
}

}  // namespace supple::ui

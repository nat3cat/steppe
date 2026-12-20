// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/design.h"

#include <algorithm>
#include <cmath>

namespace supple::ui {
namespace {
float keyRadius(const Theme& t, const Rect& b) {
    return std::min(t.radius("s"), b.h * (t.design() == Design::Ion ? 0.5f : 0.22f));
}
// Domed key tops catch a fine highlight. The bottom edge disappears
// under pressure, staying inside the key's damage rectangle.
void keyCap(Canvas& c, Rect b, float r, Color face, bool down) {
    const auto& t = c.theme();
    c.fillRound(b, r, t.color("rail"));
    const float step = down ? 0.f : std::min(2.f, std::floor(b.h / 11));
    b = b.inset(0.75f);
    if (down) b.y += 1;
    b.h -= down ? 1 : step;
    c.gradient(b, r, face.toward(t.color("white"), down ? 0 : 0.085f),
               face.toward(t.color("shadow"), down ? 0.17f : 0.05f));
    if (!down && b.w > 6) c.fillRect({b.x + 3, b.y, b.w - 6, 1}, t.color("white").withAlpha(0.12f));
}
}  // namespace

Color drawKey(Canvas& c, const Rect& b, const KeyState& state) {
    const Theme& t = c.theme();
    const float r = keyRadius(t, b);
    const bool lit = state.enabled && (state.hot || state.down);
    auto ink = t.color(state.quiet && !lit ? "ink-quiet" : "ink");
    if (state.active && state.enabled) {
        const Color face = state.down  ? state.active->toward(t.color("ground"), 0.2f)
                           : state.hot ? state.active->toward(t.color("white"), 0.13f)
                                       : *state.active;
        if (t.design() == Design::Ochre)
            keyCap(c, b, r, face, state.down);
        else
            c.fillRound(b, r, face);
        ink = t.on(face);
        if (t.design() == Design::Slate) c.strokeRound(b, r, t.color("white").withAlpha(0.15f));
    } else if (!state.quiet || lit) {
        Color face = t.color(state.down ? "selection" : lit ? "hover" : "key");
        if (!state.enabled) face = t.color("key").toward(t.color("panel"), 0.55f);
        if (state.quiet) {
            c.fillRound(b, r, face.withAlpha(0.8f));
        } else if (t.design() == Design::Ochre) {
            keyCap(c, b, r, face, state.down);
        } else if (t.design() == Design::Slate && !state.down && state.enabled) {
            c.gradient(b, r, face.toward(t.color("white"), 0.035f), face);
            c.strokeRound(b, r, t.color("key-edge").withAlpha(0.58f));
        } else {
            c.fillRound(b, r, face);
            if (t.design() == Design::Linen || lit)
                c.strokeRound(b, r, t.color("key-edge").withAlpha(state.enabled ? 0.9f : 0.45f));
        }
    }
    if (state.focus && state.enabled) {
        // An active button gets a dark/light inner ring against the fill.
        c.strokeRound(state.active ? b.inset(2) : b, r, state.active ? ink : t.color("focus"),
                      1.4f);
    }
    return state.enabled ? ink : t.color("ink-faint");
}

void drawDialCap(Canvas& c, Point centre, float radius, bool hot) {
    const auto& t = c.theme();
    const float x = centre.x, y = centre.y;
    const Rect b{x - radius, y - radius, 2 * radius, 2 * radius};
    switch (t.design()) {
        case Design::Ochre: {
            const auto copper = t.color("cap");
            c.fillCircle({x, y + 1}, radius + 0.8f, t.color("rail"));
            c.gradient(b, radius, copper, t.color("key-edge"));
            if (radius > 2) c.fillCircle(centre, radius - 1.5f, t.color("field"));
            if (radius > 4) c.strokeCircle(centre, radius - 2.5f, t.color("rule"));
            break;
        }
        case Design::Linen:
            c.fillCircle(centre, radius, t.color("ink"));
            break;
        case Design::Ion:
            c.fillCircle(centre, radius, t.color("well"));
            c.strokeCircle(centre, radius, t.color("key-edge"), 1.1f);
            break;
        case Design::Slate:
            c.fillCircle({x, y + 1.25f}, radius + 0.8f, t.color("rail"));
            c.gradient(b, radius, t.color("key-edge"), t.color("panel"));
            c.strokeCircle(centre, radius, t.color("key-edge").toward(t.color("ink"), 0.13f), 0.8f);
            break;
    }
    if (hot) c.strokeCircle(centre, radius, t.color("focus"), 1.3f);
}

void drawField(Canvas& c, const Rect& b, bool focused, bool hot, bool enabled) {
    const auto& t = c.theme();
    const float r = keyRadius(t, b);
    c.fillRound(b, r, t.color(enabled ? "field" : "panel"));
    c.strokeRound(b, r,
                  t.color(focused          ? "focus"
                          : hot && enabled ? "ink-faint"
                                           : "key-edge"),
                  focused ? 1.5f : 1);
}

void drawPanelBar(Canvas& c, const Rect& b) {
    const auto& t = c.theme();
    if (t.design() == Design::Ochre) {
        c.gradient(b, 0, t.color("raised"), t.color("deck"));
        c.fillRect({b.x, b.y, b.w, 1}, t.color("key-edge").withAlpha(0.55f));
    } else
        c.fillRect(b, t.color("deck"));
    c.fillRect({b.x, b.bottom() - 1, b.w, 1},
               t.color(t.design() == Design::Linen ? "ink" : "rule"));
}

void drawHeading(Canvas& c, const Rect& b, Icon icon, std::string_view text) {
    const auto& t = c.theme();
    const bool symbol = icon != Icon::None && b.w >= 42;
    if (symbol) drawIcon(c, icon, {b.x, b.y, 19, b.h}, t.color("accent"), 18);
    const float margin = symbol ? 25 : 0;
    c.text({b.x + margin, b.y, b.w - margin, b.h}, text, titleFace(t.design()), t.type("heading"),
           t.color("ink"));
}

void drawTab(Canvas& c, const Rect& b, Icon icon, std::string_view text, bool on, bool hot,
             bool focused) {
    const auto& t = c.theme();
    const auto ink = t.color(on ? "accent" : hot ? "ink" : "ink-quiet");
    const bool paper = t.design() == Design::Linen;
    const float r = t.radius("s");
    if (on || hot) {
        if (on && paper)
            c.fillRect({b.x + 2, b.bottom() - 2, b.w - 4, 2}, ink);
        else if (on && t.design() == Design::Ion)
            c.strokeRound(b.inset(1), r, ink.withAlpha(0.8f));
        else
            c.fillRound(b.inset(1), r,
                        t.color(on ? "selection" : "hover").withAlpha(on ? 1 : 0.6f));
    }
    if (focused) c.strokeRound(b, r, t.color("focus"));
    const float tw = c.textWidth(text, Font::UiBold, t.type("small"));
    if (icon == Icon::None || (!text.empty() && b.w < tw + 24)) {
        c.text(b, text, Font::UiBold, t.type("small"), ink, kCenter | kMiddle);
    } else {
        const float x = b.x + (b.w - (text.empty() ? 16 : tw + 22)) / 2;
        drawIcon(c, icon, {x, b.y, 16, b.h}, ink, 16);
        if (!text.empty())
            c.text({x + 22, b.y, tw + 1, b.h}, text, Font::UiBold, t.type("small"), ink);
    }
}

ClipStyle clipStyle(const Theme& t, Color track, bool muted) {
    const auto lane = t.color("lane");
    const auto text = t.color("ink");
    const bool paper = t.design() == Design::Linen;
    const bool ion = t.design() == Design::Ion;
    ClipStyle s;
    if (muted) {
        s.face = lane.toward(track, 0.08f);
        s.rim = lane.toward(track, 0.36f);
        s.title = lane.toward(track, 0.14f);
        s.label = t.color("ink-quiet");
        s.content = lane.toward(text, 0.33f);
    } else if (paper || ion) {
        s.face = lane.toward(track, paper ? 0.15f : 0.17f);
        s.rim = track.toward(text, paper ? 0.16f : 0.10f);
        s.title = lane.toward(track, paper ? 0.23f : 0.12f);
        s.label = paper ? text : track.toward(text, 0.46f);
        s.content = track.toward(text, paper ? 0.46f : 0.16f);
    } else if (t.design() == Design::Ochre) {
        // A strip of writing tape over a stained, dark body.
        s.face = lane.toward(track, 0.26f);
        s.title = track.toward(t.color("dial-paper"), 0.22f);
        s.label = t.on(s.title);
        s.rim = lane.toward(track, 0.58f);
        s.content = track.toward(text, 0.36f);
    } else {
        s.face = track.toward(lane, 0.12f);
        s.rim = track;
        s.title = track.toward(t.color("white"), 0.085f);
        s.label = t.on(s.title);
        s.content = t.on(s.face).toward(track, 0.12f);
    }
    // A track can be any sRGB literal, including the lane colour. Preserve
    // its hue where possible and keep muted content intentionally quieter.
    if (contrastRatio(s.label, s.title) < 4.5f) s.label = t.on(s.title);
    if (contrastRatio(s.content, s.face) < (muted ? 2.f : 3.f))
        s.content = s.content.toward(t.on(s.face), muted ? .18f : .65f);
    if (contrastRatio(s.rim, lane) < 1.45f) s.rim = s.rim.toward(text, .27f);
    return s;
}

void drawTrackNumber(Canvas& c, const Rect& badge, std::size_t number, Color tint) {
    const auto& t = c.theme();
    Color ink = t.color("ink");
    if (t.design() == Design::Linen) {
        c.fillRect({badge.x, badge.bottom() - 1, badge.w, 1}, tint);
    } else if (t.design() == Design::Ion) {
        c.fillRound(badge, badge.h / 2, tint.withAlpha(0.13f));
        c.strokeRound(badge, badge.h / 2, tint.withAlpha(0.6f));
        ink = tint.toward(ink, 0.56f);
    } else if (t.design() == Design::Ochre) {
        const auto tape = tint.toward(t.color("dial-paper"), 0.24f);
        c.fillRect(badge, tape);
        c.fillRect({badge.x, badge.bottom() - 1, badge.w, 1}, t.color("shadow").withAlpha(0.28f));
        ink = t.on(tape);
    } else {
        c.fillRound(badge, 4, tint);
        ink = t.on(tint);
    }
    const std::string digits =
        number == 0 ? "—" : (number < 10 ? "0" : "") + std::to_string(number);
    const float size = std::min(t.type("caption"),
                                std::floor(badge.w / (0.64f * static_cast<float>(digits.size()))));
    c.text(badge, digits, Font::MonoBold, std::max(7.f, size), ink, kCenter | kMiddle);
}

void drawEmptyState(Canvas& c, const Rect& b, Icon icon, std::string_view title,
                    std::string_view detail) {
    if (b.w < 40 || b.h < 18) return;
    const auto& t = c.theme();
    const float width = std::min(278.f, b.w - 20);
    const float headSize = t.type("body"), bodySize = t.type("small");
    const auto face = titleFace(t.design());
    const auto headings = c.wrap(title, face, headSize, width);
    const auto lines =
        detail.empty() ? std::vector<std::string>{} : c.wrap(detail, Font::Ui, bodySize, width);
    const float textHeight = headSize * 1.4f * headings.size();
    const float extra = lines.empty() ? 0 : 6 + bodySize * 1.4f * lines.size();
    const float height = textHeight + (textHeight + extra <= b.h ? extra : 0);
    const bool showIcon = b.h >= height + 66 && b.w >= 120 && icon != Icon::None;
    const float x = b.x + b.w / 2;
    float y = b.y + std::max(0.f, b.h - height - (showIcon ? 58 : 0)) * .37f;
    c.save();
    c.clip(b);
    if (showIcon) {
        const Rect badge{x - 22, y, 44, 44};
        const auto accent = t.color("accent");
        const float radius = t.design() == Design::Ion ? 22 : t.radius("l");
        c.fillRound(badge, radius, accent.withAlpha(.07f));
        c.strokeRound(badge, radius, accent.withAlpha(.29f));
        drawIcon(c, icon, badge, accent, 23);
        for (float side : {-1.f, 1.f})
            for (int i = 0; i < 5; ++i) {
                const float h = (i == 1 ? 6.f : i == 2 ? 11.f : 3.f);
                c.fillRound({x + side * (31 + i * 5) - 1, y + 22 - h / 2, 2, h}, 1,
                            t.color("ink-faint").withAlpha(.55f));
            }
        y += 58;
    }
    auto line = [&](const auto& words, Font font, float size, Color ink) {
        c.text({x - width / 2, y, width, size * 1.4f}, words, font, size, ink, kCenter | kMiddle);
        y += size * 1.4f;
    };
    for (const auto& words : headings) line(words, face, headSize, t.color("ink"));
    y += 6;
    if (height > textHeight)
        for (const auto& words : lines) line(words, Font::Ui, bodySize, t.color("ink-quiet"));
    c.restore();
}

void drawThumb(Canvas& c, const Rect& b, bool active) {
    const auto& t = c.theme();
    const bool paper = t.design() == Design::Linen;
    const bool ion = t.design() == Design::Ion;
    const float r = std::min(b.h, b.w) * (paper ? 0.1f : ion ? 0.5f : 0.29f);
    const Color fill = t.color(active ? "focus" : "cap");
    if (paper || ion || active)
        c.fillRound(b, r, fill);
    else
        c.gradient(b, r, fill.toward(t.color("white"), 0.55f),
                   fill.toward(t.color("black"), 0.17f));
    c.strokeRound(b, r, t.color("rail").withAlpha(0.8f));
    if (b.h >= 10 && b.w >= 7 && !ion)
        c.fillRect({std::floor(b.x + b.w / 2), b.y + 3, 1, b.h - 6},
                   t.color("cap-ink").withAlpha(0.7f));
}

}  // namespace supple::ui

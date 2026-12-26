// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Put identical alternate ranges on separate lines without moving
// the actual velocity boundaries. A stack always reads in slot order.
void lane(int i, Cell& cell) const {
    const Zone& z = zones[i];
    int n = 1, index = 0;
    for (int k = 0; k < kZones; ++k) {
        const Zone& o = zones[k];
        if (k == i || z.keyLow() != o.keyLow() || z.keyHigh() != o.keyHigh() ||
            z.softest() != o.softest() || z.hardest() != o.hardest())
            continue;
        ++n;
        if (k < i) ++index;
    }
    cell.x = view.x(z.keyLow());
    cell.w = view.x(z.keyHigh() + 1.0) - cell.x;
    const double y = view.y(z.hardest() + 1.0);
    cell.h = (view.y(z.softest()) - y) / n;
    cell.y = y + cell.h * index;
}
int zoneAt(double x, double y) const {
    Cell b;
    lane(current, b);
    if (b.at(x, y)) return current;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = kZones - 1; i >= 0; --i) {
            if ((zones[i].monitor.index() == 0) != (pass == 1)) continue;
            lane(i, b);
            if (b.at(x, y)) return i;
        }
    return -1;
}
void range(Canvas& g, int i) const {
    const Zone& z = zones[i];
    Cell b;
    lane(i, b);
    const double a = max(fieldX, b.x), c = min(fieldX + fieldW, b.x + b.w);
    if (c <= a) return;
    const double w = b.w, h = b.h;
    const bool muted = z.monitor.index() == 0;
    const int base = muted ? 0x8b887f : colour(i);
    const bool top = i == current;
    const bool highlight = top || linked[i];
    const double y = b.y;
    g.save();
    if (top && (z.feather.index() > 0 || z.blend.index() > 0)) {
        const double dx = view.x(z.feather.index()) - view.x(0);
        const double dy = z.blend.index() * fieldH / 127.0;
        g.globalAlpha(.13);
        card(g, b.x - dx, y - dy, w + 2 * dx, h + 2 * dy, 2, base);
    }
    g.globalAlpha(muted ? .14 : highlight ? .36 : .21);
    card(g, b.x + .6, y + .6, max(1., w - 1.2), max(1., h - 1.2), 2, base);
    g.restore();
    if (w >= 7 && h >= 7) {
        rim(g, b.x + 1, y + 1, w - 2, h - 2, 2,
            highlight ? paper
            : muted   ? smoke
                      : blend(floorColor, base, .5),
            highlight ? 1.65 : 1.0);
        if (top && w > 65) {
            for (int k = 0; k < 2; ++k) {
                const double x = b.x + (k == 1 ? w - 4 : 4);
                line(g, x, y + .31 * h, x, y + .69 * h, 1.7, paper);
            }
        }
    } else if (top) {
        // The current take remains visible even with sixteen stacked ranges.
        line(g, a, b.centre(), c, b.centre(), min(1.5, h), base);
    }
    const int label = muted ? letter : highlight ? paper : blend(base, paper, .25);
    if (c - a >= 14 && h >= 12) {
        const bool named = c - a >= 86;
        const double labelWidth = named ? 76. : min(22., c - a - 3.);
        const double left = named ? a + 7 : (a + c - labelWidth) * .5;
        const double height = min(17., h - 2.);
        card(g, left, b.centre() - .5 * height, labelWidth, height, 2.5,
             blend(floorColor, base, highlight ? .24 : .12));
        if (named) {
            digits(g, format("%02d", i + 1), a + 10, b.centre(), 10.5, label, TextAlign::Left);
            caption(g, z.role.text(), a + 29, b.centre(), 11.5, label, TextAlign::Left);
        } else
            digits(g, format("%02d", i + 1), (a + c) * .5, b.centre(), c - a < 18 ? 9.5 : 10.5,
                   label, TextAlign::Center);
    }
    if (pulse[i] > .015 && b.h > 2) {
        const double x = view.x(pressed[i] + .5);
        const double v = clamp(view.y(force[i] + .5), b.y + 1, b.y + b.h - 1);
        g.fillStyle(paper);
        g.fillCircle(x, v, 2.2 + 3.0 * min(1.0, pulse[i]));
        g.fillStyle(ink);
        g.fillCircle(x, v, 1.5);
    }
}
void mapping(Canvas& g) const {
    card(g, 0, 513, 1152, 207, 0, face);
    const int n = amount();
    caption(g, n == 1 ? "LAY OUT ALL PADS" : format("LAY OUT %d PADS", n), 19, 534, 11.5, letter,
            TextAlign::Left);
    button(g, 44, "Pads", false);
    button(g, 45, "Keys", false);
    button(g, 46, "Layers", false);
    button(g, 47, "Alternates", false);
    button(g, 48, "Fit", false);
    button(g, 49, "All keys", view.span >= 127.99);
    button(g, 50, n == kZones ? "Select one" : "Select all", n == kZones);
    digits(g, "127", 37, 562, 10, letter, TextAlign::Right);
    digits(g, "64", 37, 606, 10, letter, TextAlign::Right);
    digits(g, "1", 37, 649, 10, letter, TextAlign::Right);
    card(g, fieldX, fieldY, fieldW, foot - fieldY, 1, floorColor);
    g.save();
    g.clip(fieldX, fieldY, fieldW, foot - fieldY);
    for (int k = 0; k < 128; ++k) {
        const double x = view.x(k), w = view.x(k + 1) - x;
        if (x + w < fieldX || x >= fieldX + fieldW) continue;
        const int pc = k % 12;
        const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
        const bool root = k == zones[current].root.index();
        const bool over = mx >= x && mx < x + w && my >= fieldY + fieldH && my < foot;
        const int color = soundKey == k ? coral
                          : root        ? colour(current)
                          : over        ? corn
                          : black       ? 0x33342f
                                        : 0x64645a;
        g.fillStyle(black ? 0x171816 : 0x252622);
        g.fillRect(x, fieldY, w, fieldH);
        if (pc == 0) line(g, x, fieldY, x, fieldY + fieldH, 1.2, 0x727065);
        const double y = fieldY + fieldH;
        card(g, x + .5, y + 2, max(1., w - 1.0), foot - y - 2, 2, color);
        if (black) line(g, x + .5, foot - 4, x + w - .5, foot - 4, 1.4, 0x151714);
        if (pc == 0 && w > 13.0) {
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.fillStyle(root || over || soundKey == k ? ink : paper);
            g.monoFont(w > 17 ? 9.6 : 8.8);
            fillNote(g, k, x + .5 * w, foot - 9);
        }
        if (root) triangle(g, x + .2 * w, y + 6, x + .8 * w, y + 6, x + .5 * w, y + 12, ink);
    }
    for (int t = 1; t < 4; ++t)
        line(g, fieldX, fieldY + 25 * t, fieldX + fieldW, fieldY + 25 * t, 1, 0x444440);
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < kZones; ++i)
            if (i != current && (zones[i].monitor.index() == 0) == (pass == 0)) range(g, i);
    range(g, current);
    g.restore();
}
void help(Canvas& g) const {
    card(g, 0, 513, 1152, 207, 0, face);
    const Array<const char*, 3> titles = {"PADS", "SAMPLE", "MAP"};
    const Array<const char*, 15> keys = {"Click", "Header",   "Ctrl / Shift",    "M / S", "Arrows",
                                         "Drag",  "Alt-drag", "Shift",           "A / L", "R",
                                         "Drag",  "Alt-drag", "Shift-click key", "Wheel", "F / H"};
    const Array<const char*, 15> tips = {"Play, lower for louder",
                                         "Select silently",
                                         "Add one or a range",
                                         "Mute or solo",
                                         "Select a pad",
                                         "Set trim or pull a flag",
                                         "Set a loop",
                                         "Fine control without snap",
                                         "Tune or match loop",
                                         "Reverse",
                                         "Move range or pull edges",
                                         "Draw the active range",
                                         "Set the root",
                                         "Zoom, Shift to pan",
                                         "Fit the map or close Help"};
    for (int j = 0; j < 3; ++j) {
        const double x = 25 + j * 374;
        const int color = colour(j * 4);
        caption(g, titles[j], x, 535, 12, color, TextAlign::Left);
        for (int k = 0; k < 5; ++k) {
            const double y = 565 + k * 26;
            digits(g, keys[5 * j + k], x, y, 11.5, color, TextAlign::Left);
            caption(g, tips[5 * j + k], x + 124, y, 11.5, paper, TextAlign::Left);
        }
    }
}
void footer(Canvas& g) const {
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(11.5);
    g.fillStyle(letter);
    if (guide)
        g.fillText("Enter a number on a selected control. Enter applies it. Esc cancels.", 21, 708);
    else if (value.field > 0)
        g.fillText("Enter to apply   ·   Esc to cancel   ·   Backspace to erase", 21, 708);
    else if (feedback == 1)
        g.fillText("No stable pitch here. Trim to a single sustained note.", 21, 708);
    else if (feedback == 2)
        g.fillText("Root and Tune follow the pitch of the selected recording.", 21, 708);
    else if (feedback == 3)
        g.fillText("Loop end matched to the start. Hold a key to listen.", 21, 708);
    else if (feedback == 4)
        g.fillText("Select a longer span of the recording.", 21, 708);
    else if (hover == 44)
        g.fillText("Place the pads on consecutive keys starting at the first selected root.", 21,
                   708);
    else if (hover == 45)
        g.fillText("Cover the keyboard halfway between roots. Equal roots share a range.", 21, 708);
    else if (hover == 46)
        g.fillText(
            "Divide velocity across the pads on the active range. Blend sets the width of the "
            "fades.",
            21, 708);
    else if (hover == 47)
        g.fillText("Play a different pad each time on the active key and velocity range.", 21, 708);
    else if (mx >= fieldX && mx < fieldX + fieldW && my >= fieldY && my < foot)
        g.fillText(
            "Drag to move   ·   Pull edges to resize   ·   Alt-drag to draw   ·   Shift-click a "
            "key to set Root",
            21, 708);
    else if (amount() > 1)
        g.fillText(
            "Edits apply to linked pads. Trim, loop and map gestures move just the active pad.", 21,
            708);
    else
        g.fillText(
            "Hit a pad to play   ·   Click its header to select   ·   Ctrl-click to link   ·   "
            "Shift-click for a range",
            21, 708);
    if (!guide && mx >= fieldX && mx < fieldX + fieldW && my >= fieldY && my < foot)
        digits(g,
               my >= fieldY + fieldH
                   ? format("Key %d    Velocity %d", view.key(mx), roundToInt(127 * keyVelocity()))
                   : format("Key %d    Velocity %d", view.key(mx), view.vel(my)),
               1134, 708, 11.5, coral, TextAlign::Right);
    else
        digits(g,
               format("Keys %d–%d     Velocity %d–%d", zones[current].keyLow(),
                      zones[current].keyHigh(), zones[current].softest(), zones[current].hardest()),
               1134, 708, 11, coral, TextAlign::Right);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double isDown(int k) const {
    double value = k == sounding ? 1.0 : 0.0;
    for (int i = 0; i < kVoices; ++i)
        if (key[i] == k) value = max(value, weight[i]);
    return value;
}
void keyboard(Canvas& g) const {
    const PianoKeys& p = ui.piano;
    for (int layer = 0; layer < 2; ++layer) {
        for (int j = 0; j < p.count; ++j) {
            const int k = j + 24;
            const bool black = p.black[j];
            if (black != (layer == 1)) continue;
            const double w = p.right[j] - p.left[j] - 1.0;
            const double h = black ? p.blackLength : p.bottom - p.top;
            const double x = p.left[j], y = p.top;
            const bool active = isDown(k) > .0;
            const int color = active ? gold : k == root.index() ? mint : black ? well : 0x506b77;
            plaque(g, x, y, w, h, color);
            if (black) {
                plaque(g, x + 1.0, y, w - 2, h - 4,
                       active              ? gold
                       : k == root.index() ? mint
                                           : 0x182e3b);
                line(g, x + 2, y + h - 4, x + w - 2, y + h - 4, 1.5, slate);
            } else if (k % 12 == 0 || k == root.index()) {
                g.align(TextAlign::Center, TextBaseline::Middle);
                g.fillStyle(active || k == root.index() ? well : ice);
                g.monoFont(9);
                fillNote(g, k, x + .5 * w, y + h - 10);
            }
        }
    }
}
void pads(Canvas& g) const {
    const int n = parts.index();
    const double w = spanX / n;
    for (int i = 0; i < n; ++i) {
        const double x = west + i * w;
        const bool playing = isDown(root.index() + i) > .0;
        const bool enabled = i + root.index() < 128;
        const bool chosen = i == selected && enabled;
        const int color = !enabled ? dim : playing ? ink : chosen ? violet : ice;
        plaque(g, x + 1, 641, w - 3, 49, playing ? gold : chosen ? 0x443e60 : mark);
        if (source.loaded()) {
            const int a = boundary(i), size = boundary(i + 1) - a;
            const double length = w - 14;
            g.fillStyle(color);
            for (int k = 0; k < floorToInt(length); k += 2) {
                const int first = a + floorToInt(k * (size / length));
                const int last = a + ceilToInt((k + 2) * (size / length));
                double peak = source.peak(0, first, last);
                if (source.channels() > 1) peak = max(peak, source.peak(1, first, last));
                const double v = 11 * sqrt(min(1.0, peak));
                g.fillRect(x + 6 + k, 671 - v, 1.3, 1 + 2 * v);
            }
        }
        digits(g, format("%02d", i + 1), x + w * .5, 651, 10, color, TextAlign::Center);
    }
}
void tips(Canvas& g) const {
    g.fillStyle(well);
    g.fillRect(0, 60, 1104, 247);
    const Array<const char*, 10> hotkeys = {
        "Wheel",     "Shift + wheel", "Drag",      "Alt + drag",       "Shift + drag",
        "Z   /   F", "A   /   L",     "S   /   G", "Left   /   Right", "R   /   H"};
    const Array<const char*, 10> help = {"Zoom about the pointer",
                                         "Pan the view",
                                         "Set In and Out",
                                         "Draw a repeating region",
                                         "Fine trim without snap",
                                         "Zoom to trim or see the whole file",
                                         "Auto key or match loop",
                                         "Find hits or divide evenly",
                                         "Nudge selected edge by one sample",
                                         "Reverse or close guide"};
    caption(g, "WAVEFORM", 26, 81, 12, mint, TextAlign::Left);
    caption(g, "EDITING", 558, 81, 12, gold, TextAlign::Left);
    for (int i = 0; i < 10; ++i) {
        const double x = 26 + 532 * (i / 5), y = 109 + (i % 5) * 27;
        digits(g, hotkeys[i], x, y, 12, i < 5 ? mint : gold, TextAlign::Left);
        caption(g, help[i], x + 158, y, 12, ice, TextAlign::Left);
    }
    line(g, 26, 242, 1078, 242, 1, mark);
    caption(g, "Slices", 26, 264, 12, violet, TextAlign::Left);
    caption(g, "Double-click to split. Alt-click a cut to remove it. Click a region to play.", 89,
            264, 12, ice, TextAlign::Left);
    caption(g,
            "Hold Shift and click a key to set the root. Type a number after selecting a value. "
            "Enter applies it.",
            26, 287, 12, hint, TextAlign::Left);
}
void footer(Canvas& g) const {
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(hint);
    g.font(11.5);
    if (entry.field > 0)
        g.fillText(enteringFrames
                       ? "Enter a frame number    ·    Enter to apply    ·    Esc to cancel"
                       : "Enter to apply    ·    Esc to cancel    ·    Backspace to erase",
                   22, 703);
    else if (feedback == 1)
        g.fillText("No stable pitch in this trim. Try a shorter passage.", 22, 703);
    else if (feedback == 2)
        g.fillText("No clear hits in this trim. Raise Sensitivity or choose Grid.", 22, 703);
    else if (feedback == 3)
        g.fillText("Select a longer region for the loop.", 22, 703);
    else if (feedback == 4)
        g.fillText("Loop end matched. Shift-drag to refine it by ear.", 22, 703);
    else if (feedback == 5)
        g.fillText("Root and Tune follow the strongest sustained pitch in the trim.", 22, 703);
    else if (map.index() == 1)
        g.fillText(
            "Double-click to split   ·   Alt-click a flag to join   ·   Drag across the pads to "
            "play",
            22, 703);
    else
        g.fillText(
            "Drag to trim   ·   Alt-drag to loop   ·   Wheel to zoom   ·   Shift-click a key to "
            "set the root",
            22, 703);
    if (target >= 0 && source.loaded() && !guide)
        digits(g,
               format("Edge %d    %.5f s", roundToInt(edge(target)), edge(target) / sampleRate()),
               1082, 703, 11, mint, TextAlign::Right);
    else if (mouse >= west && mouse <= east && heightAt >= 86 && heightAt <= 275 && !guide)
        digits(g,
               format("Frame %d    %.5f s", roundToInt(zoom.frame(mouse)),
                      zoom.frame(mouse) / sampleRate()),
               1082, 703, 11, mint, TextAlign::Right);
    else if (source.loaded())
        digits(g, format("%d frames    %.1f kHz", source.frames(), sampleRate() * .001), 1082, 703,
               11, hint, TextAlign::Right);
}
void draw(Canvas& g) {
    zoom.reset(source);
    ui.set(map.index() == 1, engine.index());
    g.fillStyle(ink);
    g.fillRect(0, 0, 1104, 716);
    wordmark(g);
    if (guide)
        tips(g);
    else
        wave(g);
    button(g, 4, "Fit view", false);
    button(g, 5, "Snap", snap.on());
    if (map.index() == 0) {
        button(g, 11, "Auto key", false);
        button(g, 12, "Join", false);
        field(g, 13, "In");
        field(g, 14, "Out");
        field(g, 15, "A");
        field(g, 16, "B");
        field(g, 17, "Splice");
    } else {
        button(g, 6, "Find hits", false);
        button(g, 7, "Grid", false);
        field(g, 8, "Count");
        field(g, 9, "Sense");
        button(g, 10, "Choke", choke.on());
        caption(g, "Double-click to split   ·   Alt-click a cut to join", 1079, 330, 12, hint,
                TextAlign::Right);
    }
    line(g, 21, 353, 1083, 353, 1, mark);
    button(g, 18, "Reverse", backwards.on());
    button(g, 19, "One shot", once.on());
    segment(g, 20, loop.index(), 0, "Off");
    segment(g, 20, loop.index(), 1, "Repeat");
    segment(g, 20, loop.index(), 2, "Return");
    field(g, 21, "Root");
    field(g, 22, "Pitch");
    field(g, 23, "Tune");
    field(g, 24, "Track");
    field(g, 25, "Bend");
    transport(g);
    if (map.index() == 0)
        keyboard(g);
    else
        pads(g);
    footer(g);
    if (menu > 0) pickList(g);
}

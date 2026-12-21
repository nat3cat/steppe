// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Loom : Module {
    static constexpr ModuleInfo info = {
        .name = "CV Loom",
        .id = "com.suppleaudio.rack.loom",
        .vendor = "Supple Audio",
        .description = "Play a grid of CV with two clocks and slide between neighbouring cells.",
        .tags = {"sequencer", "cv", "matrix"}};

    Param columns = integer("Across", 1, 4, 4)
                        .in("Window")
                        .help("Number of columns to read, starting at the left.");
    Param rows =
        integer("Down", 1, 4, 4).in("Window").help("Number of rows to read, starting at the top.");
    Param snake =
        toggle("Snake", false).in("Window").help("Travel right to left in the even rows.");

    Param cell_1 = continuous("Cell 1", -1, 1, -0.8)
                       .in("Fabric")
                       .help(
                           "Bipolar CV from -1 to 1. Paint the tile vertically or use the wheel, "
                           "double-click to restore.");
    Param cell_2 = cell_1.repeat("Cell 2", "cell_2", "Fabric", 0.2);
    Param cell_3 = cell_1.repeat("Cell 3", "cell_3", "Fabric", 0.3);
    Param cell_4 = cell_1.repeat("Cell 4", "cell_4", "Fabric", 0.8);
    Param cell_5 = cell_1.repeat("Cell 5", "cell_5", "Fabric", 0.9);
    Param cell_6 = cell_1.repeat("Cell 6", "cell_6", "Fabric", 0);
    Param cell_7 = cell_1.repeat("Cell 7", "cell_7", "Fabric", -0.5);
    Param cell_8 = cell_1.repeat("Cell 8", "cell_8", "Fabric", 0.25);
    Param cell_9 = cell_1.repeat("Cell 9", "cell_9", "Fabric", 0);
    Param cell_10 = cell_1.repeat("Cell 10", "cell_10", "Fabric", 0.6);
    Param cell_11 = cell_1.repeat("Cell 11", "cell_11", "Fabric", -0.7);
    Param cell_12 = cell_1.repeat("Cell 12", "cell_12", "Fabric", -0.25);
    Param cell_13 = cell_1.repeat("Cell 13", "cell_13", "Fabric", 0.4);
    Param cell_14 = cell_1.repeat("Cell 14", "cell_14", "Fabric", 0.7);
    Param cell_15 = cell_1.repeat("Cell 15", "cell_15", "Fabric", 0.2);
    Param cell_16 = cell_1.repeat("Cell 16", "cell_16", "Fabric", -1);
    const Param& cellAt(int k) {
        if (k == 0) return cell_1;
        if (k == 1) return cell_2;
        if (k == 2) return cell_3;
        if (k == 3) return cell_4;
        if (k == 4) return cell_5;
        if (k == 5) return cell_6;
        if (k == 6) return cell_7;
        if (k == 7) return cell_8;
        if (k == 8) return cell_9;
        if (k == 9) return cell_10;
        if (k == 10) return cell_11;
        if (k == 11) return cell_12;
        if (k == 12) return cell_13;
        if (k == 13) return cell_14;
        if (k == 14) return cell_15;
        return cell_16;
    }
    Input clock = gateIn("Clock").help(
        "Advance one column per rise, or follow song sixteenths when unpatched.");
    Input weft = gateIn("Weft").help(
        "Advance one row per rise. Without a cable, advance when the column wraps.");
    Input reset = gateIn("Reset").help(
        "Return to the top left on the next clock, including a simultaneous one.");
    Input slideX = cvIn("Slide X").help(
        "Continuous horizontal offset of up to one cell left or right, wrapping inside Across.");
    Input slideY = cvIn("Slide Y").help(
        "Continuous vertical offset of up to one cell up or down, wrapping inside Down.");
    Output cv = cvOut("Cloth").help("Interpolated grid value, from -1 to 1.");
    Output mirror =
        cvOut("Mirror").help("A second read with the axes exchanged, including the slides.");
    Output x = unipolarOut("X").help(
        "Stepped column from 0 at the left to 1 at the right, before Slide X.");
    Output y =
        unipolarOut("Y").help("Stepped row from 0 at the top to 1 at the bottom, before Slide Y.");
    Output seam = gateOut("Seam").help("A 1 ms pulse at the start of each horizontal pass.");

    struct Voice {
        Trigger across;
        Trigger down;
        Trigger rewind;
        Pulse wrapped;
        int step = -1;
        int row = -1;
    };
    Array<Voice, 16> voices;
    Shared<int> lit;
    Shared<double> horizontal;
    Shared<double> vertical;

    double readCell(int col, int row, int i, int c, bool swap) {
        return cellAt(swap ? col * 4 + row : row * 4 + col).at(i, c);
    }
    double blend(int col, int row, int w, int h, double dx, double dy, int i, int c, bool swap) {
        double a = readCell(col, row, i, c, swap);
        int side = wrap(col + (dx < 0.0 ? -1 : 1), w);
        if (dx != 0.0) a = lerp(a, readCell(side, row, i, c, swap), abs(dx));
        if (dy == 0.0) return a;
        int next = wrap(row + (dy < 0.0 ? -1 : 1), h);
        double b = readCell(col, next, i, c, swap);
        if (dx != 0.0) b = lerp(b, readCell(side, next, i, c, swap), abs(dx));
        return lerp(a, b, abs(dy));
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 4.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                int w = roundToInt(columns.at(i, c));
                int h = roundToInt(rows.at(i, c));
                if (v.rewind.rose(reset[c][i])) {
                    v.step = -1;
                    v.row = -1;
                    v.wrapped.clear();
                }
                double clockLevel = clock[c][i];
                if (song) {
                    // Round sub-frame residue at exact boundaries. A locate only
                    // starts a step if its first frame crosses the song grid.
                    double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    double ticks = beat * 4.0 + 1.0e-10;
                    double phase = ticks - floor(ticks);
                    clockLevel = phase < stepPerFrame ? 1.0 : 0.0;
                }
                bool advance = v.across.rose(clockLevel);
                bool verticalStep = v.down.rose(weft[c][i]);
                if (advance) {
                    v.step = wrap(v.step + 1, w);
                    if (v.step == 0) {
                        v.wrapped.fire();
                        if (!weft.connected()) verticalStep = true;
                    }
                }
                if (verticalStep) v.row = wrap(v.row + 1, h);
                int col = imod(max(0, v.step), w);
                int row = imod(max(0, v.row), h);
                if (snake.on() && row % 2 != 0) col = w - 1 - col;
                double dx = clamp(slideX[c][i], -1.0, 1.0);
                double dy = clamp(slideY[c][i], -1.0, 1.0);
                cv[c][i] = blend(col, row, w, h, dx, dy, i, c, false);
                mirror[c][i] = blend(col, row, w, h, dx, dy, i, c, true);
                x[c][i] = col / (1.0 * max(1, w - 1));
                y[c][i] = row / (1.0 * max(1, h - 1));
                seam[c][i] = v.wrapped.next();
                if (c == 0 && i == frames - 1) {
                    lit.set(row * 4 + col);
                    horizontal.set(dx);
                    vertical.set(dy);
                }
            }
        }
    }
    void panel(Panel& p) {
        p.size(412, 370);
        p.display(8, 34, 188, 188);
        for (int k = 0; k < 16; ++k) p.knob(cellAt(k), 230 + k % 4 * 49, 56 + k / 4 * 64);
        p.knob(columns, 37, 254);
        p.knob(rows, 97, 254);
        p.toggle(snake, 132, 243, 60, 22);
        p.input(clock, 25, 328);
        p.input(weft, 64, 328);
        p.input(reset, 103, 328);
        p.input(slideX, 142, 328);
        p.input(slideY, 181, 328);
        p.output(cv, 231, 328);
        p.output(mirror, 270, 328);
        p.output(x, 309, 328);
        p.output(y, 348, 328);
        p.output(seam, 387, 328);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 34, 188, 188, 6);
        for (int k = 0; k < 16; ++k) {
            int col = k % 4;
            int row = k / 4;
            int cx = 33 + 46 * col;
            int cy = 59 + 46 * row;
            double value = cellAt(k).value();
            g.globalAlpha(col < columns.index() && row < rows.index() ? 1.0 : 0.32);
            g.fillStyle(Theme::raised);
            g.fillRoundRect(cx - 21, cy - 21, 42, 42, 5);
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(cx - 18, cy, cx + 18, cy);
            g.fillStyle(value >= 0.0 ? Theme::modulation : Theme::accent2);
            g.fillRoundRect(cx - 15, cy - 18 * max(0.0, value), 30, max(1.0, 18 * abs(value)), 2);
            if (k == lit.get()) {
                g.setStroke(Theme::accent, 2);
                g.strokeRoundRect(cx - 20, cy - 20, 40, 40, 5);
                g.fillStyle(Theme::text);
                g.fillCircle(cx + 16 * horizontal.get(), cy + 16 * vertical.get(), 3);
            }
        }
        g.globalAlpha(1.0);
    }
    bool painting = false;
    void pointer(const Pointer& p) {
        bool inside = p.over(10, 36, 184, 184);
        if (p.action() == PointerAction::Release) painting = false;
        if (p.action() == PointerAction::Press) painting = inside && !p.doubleClick();
        if (!inside) return;
        int row = floorToInt((p.y() - 36) / 46.0);
        int col = floorToInt((p.x() - 10) / 46.0);
        const auto& tile = cellAt(row * 4 + col);
        if (p.action() == PointerAction::Press && p.doubleClick()) tile.reset();
        if (painting && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            tile.edit(clamp((59.0 + row * 46 - p.y()) / 18.0, -1.0, 1.0));
        if (p.action() == PointerAction::Wheel)
            tile.edit(tile.value() + p.wheel() * (p.shift() ? 0.01 : 0.1));
    }
    void factoryPatches(Patches& p) {
        p.add("Three by four").set(columns, 3).set(snake, true);
        p.add("Shoreline")
            .set(rows, 2)
            .set(cell_1, -1)
            .set(cell_2, -0.25)
            .set(cell_3, 0.25)
            .set(cell_4, 1)
            .set(cell_5, 0.75)
            .set(cell_6, 0.5)
            .set(cell_7, 0)
            .set(cell_8, -0.75);
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Maze : Module {
    static constexpr ModuleInfo info = {
        .name = "Turnstile Maze",
        .id = "com.suppleaudio.rack.maze",
        .vendor = "Supple Audio",
        .description = "Follow arrows through a melody and let each tile turn as you leave it.",
        .tags = {"generative", "sequencer", "walker"}};

    Param arrow_1 = choice("Tile 1", {"North", "East", "South", "West"}, 1)
                        .in("Board")
                        .help(
                            "Opening direction of this tile. Click or drag to rotate arrows. "
                            "Shift-click to choose the start tile.");
    Param arrow_2 = arrow_1.repeat("Tile 2", "arrow_2", "Board", 1);
    Param arrow_3 = arrow_1.repeat("Tile 3", "arrow_3", "Board", 1);
    Param arrow_4 = arrow_1.repeat("Tile 4", "arrow_4", "Board", 2);
    Param arrow_5 = arrow_1.repeat("Tile 5", "arrow_5", "Board", 0);
    Param arrow_6 = arrow_1.repeat("Tile 6", "arrow_6", "Board", 2);
    Param arrow_7 = arrow_1.repeat("Tile 7", "arrow_7", "Board", 3);
    Param arrow_8 = arrow_1.repeat("Tile 8", "arrow_8", "Board", 2);
    Param arrow_9 = arrow_1.repeat("Tile 9", "arrow_9", "Board", 0);
    Param arrow_10 = arrow_1.repeat("Tile 10", "arrow_10", "Board", 2);
    Param arrow_11 = arrow_1.repeat("Tile 11", "arrow_11", "Board", 0);
    Param arrow_12 = arrow_1.repeat("Tile 12", "arrow_12", "Board", 2);
    Param arrow_13 = arrow_1.repeat("Tile 13", "arrow_13", "Board", 0);
    Param arrow_14 = arrow_1.repeat("Tile 14", "arrow_14", "Board", 3);
    Param arrow_15 = arrow_1.repeat("Tile 15", "arrow_15", "Board", 0);
    Param arrow_16 = arrow_1.repeat("Tile 16", "arrow_16", "Board", 3);
    const Param& arrowAt(int k) {
        if (k == 0) return arrow_1;
        if (k == 1) return arrow_2;
        if (k == 2) return arrow_3;
        if (k == 3) return arrow_4;
        if (k == 4) return arrow_5;
        if (k == 5) return arrow_6;
        if (k == 6) return arrow_7;
        if (k == 7) return arrow_8;
        if (k == 8) return arrow_9;
        if (k == 9) return arrow_10;
        if (k == 10) return arrow_11;
        if (k == 11) return arrow_12;
        if (k == 12) return arrow_13;
        if (k == 13) return arrow_14;
        if (k == 14) return arrow_15;
        return arrow_16;
    }
    Param start =
        integer("Start", 1, 16, 1)
            .in("Travel")
            .help("Starting tile from 1 to 16, counting across each row. Takes effect at reset.");
    Param spin = choice("Spin", {"Still", "Right", "Flip", "Left"}, 1)
                     .in("Travel")
                     .help(
                         "After each visit leave the arrow as it was, turn it a quarter right, "
                         "reverse it or turn left.");
    Param rest =
        choice("Rest", {"None", "North", "East", "South", "West"}, 0)
            .in("Travel")
            .help("Silence notes as the traveller faces this way, without stopping its path.");
    Param rise = integer("Row", -12, 12, -5)
                     .in("Melody")
                     .help("Add this many semitones per row below the top.");
    Param first = integer("Col 1", -12, 12, 0)
                      .in("Melody")
                      .help("Left column, in semitones above Root before Row.");
    Param second = integer("Col 2", -12, 12, 3)
                       .in("Melody")
                       .help("Second column, in semitones above Root before Row.");
    Param third = integer("Col 3", -12, 12, 7)
                      .in("Melody")
                      .help("Third column, in semitones above Root before Row.");
    Param fourth = integer("Col 4", -12, 12, 10)
                       .in("Melody")
                       .help("Right column, in semitones above Root before Row.");
    Input clock = gateIn("Clock").help(
        "Play one tile per rise, default song eighths. Edges lead to the opposite side.");
    Input reset = gateIn("Reset").help(
        "Restore all arrows and play Start on the next clock, including a simultaneous one.");
    Input root = pitchIn("Root").help("Transpose in octaves at each step. Defaults to C4.");
    Input steer = cvIn("Steer").help(
        "Bend the next move by up to half a turn. Positive turns right, 0.5 is a quarter turn.");
    Input freeze = gateIn("Freeze").help(
        "High prevents arrows from rotating on departure. The traveller keeps moving.");
    Output pitch =
        pitchOut("Pitch").help("Current tile pitch in octaves from C4, even when the gate rests.");
    Output gate = gateOut("Gate").help("Clock high unless the chosen direction is a rest.");
    Output velocity = unipolarOut("Vel").help(
        "First visits are loudest. Each return softens the note, down to 0.5.");
    Output x = unipolarOut("X").help("Column from 0 on the left to 1 on the right.");
    Output y = unipolarOut("Y").help("Row from 0 at the top to 1 at the bottom.");
    Output heading = unipolarOut("Way").help(
        "Departure bearing. North, east, south and west are 0, one third, two thirds and 1.");
    Output fresh = gateOut("New").help(
        "A 1 ms pulse the first time a tile is visited after reset, including rests.");
    Output cross =
        gateOut("Cross").help("A 1 ms pulse on arrival across an outside edge of the board.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger lock;
        Pulse found;
        Pulse crossed;
        Array<int, 16> turns;
        Array<int, 16> visits;
        int cell = -1;
        int direction = 0;
        double note = 0.0;
        double force = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<int, 16> turns;
    SharedArray<int, 16> visits;
    Shared<int> cursor;
    Shared<int> bearing;

    const Param& column(int k) {
        if (k == 0) return first;
        if (k == 1) return second;
        if (k == 2) return third;
        return fourth;
    }
    void visit(Voice& v, int i, int c) {
        if (v.cell < 0) {
            v.cell = roundToInt(start.at(i, c)) - 1;
        } else {
            if (!v.lock.high()) {
                int angle = roundToInt(spin.at(i, c));
                v.turns[v.cell] = (v.turns[v.cell] + angle) % 4;
                if (c == 0) turns[v.cell] = v.turns[v.cell];
            }
            int dx = v.direction == 1 ? 1 : v.direction == 3 ? -1 : 0;
            int dy = v.direction == 2 ? 1 : v.direction == 0 ? -1 : 0;
            int col = v.cell % 4 + dx;
            int row = v.cell / 4 + dy;
            if (col < 0 || row < 0 || col > 3 || row > 3) v.crossed.fire();
            v.cell = wrap(row, 4) * 4 + wrap(col, 4);
        }
        int turn = roundToInt(clamp(steer[c][i], -1.0, 1.0) * 2.0);
        v.direction = wrap(roundToInt(arrowAt(v.cell).at(i, c)) + v.turns[v.cell] + turn, 4);
        int previous = v.visits[v.cell];
        if (previous == 0) v.found.fire();
        v.visits[v.cell] = min(4, previous + 1);
        int note = roundToInt(column(v.cell % 4).at(i, c)) + v.cell / 4 * roundToInt(rise.at(i, c));
        v.note = root[c][i] + note / 12.0;
        v.force = roundToInt(rest.at(i, c)) == v.direction + 1 ? 0.0 : 1.0 - previous * 0.125;
        if (c == 0) {
            visits[v.cell] = v.visits[v.cell];
            cursor.set(v.cell + 1);
            bearing.set(v.direction);
        }
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 2.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.rewind.rose(reset[c][i])) {
                    v.cell = -1;
                    v.force = 0.0;
                    v.turns.fill(0);
                    v.visits.fill(0);
                    v.found.clear();
                    v.crossed.clear();
                    if (c == 0) {
                        cursor.set(0);
                        for (int j = 0; j < 16; ++j) {
                            turns[j] = 0;
                            visits[j] = 0;
                        }
                    }
                }
                v.lock.rose(freeze[c][i]);
                double clockLevel = clock[c][i];
                if (song) {
                    // Round sub-frame residue at exact boundaries. A locate only
                    // starts a step if its first frame crosses the song grid.
                    double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    double ticks = beat * 2.0 + 1.0e-10;
                    double phase = ticks - floor(ticks);
                    clockLevel =
                        phase < stepPerFrame || (v.edge.high() && phase < 0.65) ? 1.0 : 0.0;
                }
                if (v.edge.rose(clockLevel)) visit(v, i, c);
                pitch[c][i] = v.note;
                gate[c][i] = v.edge.high() && v.force > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                x[c][i] = max(0, v.cell) % 4 / 3.0;
                y[c][i] = (max(0, v.cell) / 4) / 3.0;
                heading[c][i] = v.direction / 3.0;
                fresh[c][i] = v.found.next();
                cross[c][i] = v.crossed.next();
            }
        }
    }
    void panel(Panel& p) {
        p.size(436, 464);
        p.display(8, 34, 216, 248);
        for (int k = 0; k < 16; ++k) p.knob(arrowAt(k), 252 + 50 * (k % 4), 56 + 64 * (k / 4));
        p.knob(start, 32, 315);
        p.knob(spin, 84, 315);
        p.knob(rest, 136, 315);
        p.knob(rise, 188, 315);
        for (int k = 0; k < 4; ++k) p.knob(column(k), 248 + 52 * k, 315);
        p.input(clock, 74, 375);
        p.input(reset, 146, 375);
        p.input(root, 218, 375);
        p.input(steer, 290, 375);
        p.input(freeze, 362, 375);
        p.output(pitch, 36, 423);
        p.output(gate, 88, 423);
        p.output(velocity, 140, 423);
        p.output(x, 192, 423);
        p.output(y, 244, 423);
        p.output(heading, 296, 423);
        p.output(fresh, 348, 423);
        p.output(cross, 400, 423);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 34, 216, 248, 6);
        g.lineCap(LineCap::Round);
        for (int k = 0; k < 16; ++k) {
            int cx = 38 + 52 * (k % 4);
            int cy = 64 + 52 * (k / 4);
            bool active = cursor.get() == k + 1;
            g.fillStyle(active ? Theme::accent : visits[k] > 0 ? Theme::raised : Theme::surface);
            g.fillRoundRect(cx - 24, cy - 24, 48, 48, 6);
            if (k + 1 == start.index()) {
                g.setStroke(Theme::accent2, 1.5);
                g.strokeRoundRect(cx - 22, cy - 22, 44, 44, 5);
            }
            // Edits stay visible even while the current departure is latched.
            int dir = (arrowAt(k).index() + turns[k]) % 4;
            g.save();
            g.translate(cx, cy);
            g.rotate(0.5 * pi * dir);
            g.setStroke(active ? Theme::ground : Theme::text, 2.5);
            g.strokeLine(0, 10, 0, -11);
            g.strokeLine(-7, -4, 0, -11);
            g.strokeLine(7, -4, 0, -11);
            g.restore();
            if (active && dir != bearing.get()) {
                g.save();
                g.translate(cx, cy);
                g.rotate(0.5 * pi * bearing.get());
                g.setStroke(Theme::ground, 2);
                g.strokeLine(-5, -19, 5, -19);
                g.restore();
            }
            g.fillStyle(active ? Theme::ground : Theme::modulation);
            for (int j = 0; j < visits[k]; ++j) g.fillCircle(cx - 9 + 6 * j, cy + 16, 1.4);
        }
        g.fillStyle(Theme::textMuted);
        g.font(10);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillText("Turn tiles  /  Shift-click to start", 116, 264);
    }
    int previousCell = -1;
    int brush = -1;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) brush = -1;
        if (!p.over(12, 38, 208, 208)) return;
        int k = floorToInt((p.x() - 12) / 52.0) + 4 * floorToInt((p.y() - 38) / 52.0);
        if (p.action() == PointerAction::Press) {
            brush = -1;
            if (p.shift())
                start.edit(k + 1);
            else if (p.doubleClick())
                arrowAt(k).reset();
            else {
                brush = (arrowAt(k).index() + turns[k] + 1) % 4;
                previousCell = k;
                arrowAt(k).edit(wrap(brush - turns[k], 4));
            }
        }
        if (p.action() == PointerAction::Drag && brush >= 0 && k != previousCell) {
            arrowAt(k).edit(wrap(brush - turns[k], 4));
            previousCell = k;
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Garden path").set(spin, "still").set(rest, "west");
        p.add("A left at every door")
            .set(spin, "left")
            .set(start, 11)
            .set(rise, 2)
            .set(first, -7)
            .set(second, -2)
            .set(third, 0)
            .set(fourth, 5);
        p.add("Back and forth").set(spin, "flip").set(rise, -12).set(start, 4).set(arrow_4, "west");
    }
};

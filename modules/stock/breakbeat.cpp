// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Pair onsets in playing order. When one pattern has fewer events, one
// of its hits may fan out to several in the other. At either end the
// coincident paths merge back into the original rhythm.
struct Breakbeat : Module {
    static constexpr ModuleInfo info = {
        .name = "Beat Bridges",
        .id = "com.suppleaudio.rack.breakbeat",
        .vendor = "Supple Audio",
        .description = "Move hits between two editable rhythms, splitting and merging on the way.",
        .tags = {"rhythm", "song", "drums", "morph"}};

    Param steps =
        integer("Steps", 1, 16, 16).in("Pattern").help("Read this many steps of both rows.");
    Param morph =
        percent("Morph", 0)
            .in("Pattern")
            .help("Travel from A to B. Drag vertically across the paths to move the hits.");
    Param ghost =
        percent("Ghost", 0)
            .in("Pattern")
            .help("When a hit falls between steps, play a quieter ghost on the other step too.");
    Param a_1 = toggle("A1", true).in("Row A").help("Include this step in rhythm A.");
    Param a_2 = a_1.repeat("A2", "a_2", "Row A", false);
    Param a_3 = a_1.repeat("A3", "a_3", "Row A", false);
    Param a_4 = a_1.repeat("A4", "a_4", "Row A", true);
    Param a_5 = a_1.repeat("A5", "a_5", "Row A", false);
    Param a_6 = a_1.repeat("A6", "a_6", "Row A", false);
    Param a_7 = a_1.repeat("A7", "a_7", "Row A", true);
    Param a_8 = a_1.repeat("A8", "a_8", "Row A", false);
    Param a_9 = a_1.repeat("A9", "a_9", "Row A", true);
    Param a_10 = a_1.repeat("A10", "a_10", "Row A", false);
    Param a_11 = a_1.repeat("A11", "a_11", "Row A", false);
    Param a_12 = a_1.repeat("A12", "a_12", "Row A", true);
    Param a_13 = a_1.repeat("A13", "a_13", "Row A", false);
    Param a_14 = a_1.repeat("A14", "a_14", "Row A", false);
    Param a_15 = a_1.repeat("A15", "a_15", "Row A", true);
    Param a_16 = a_1.repeat("A16", "a_16", "Row A", false);
    const Param& aAt(int j) {
        if (j == 0) return a_1;
        if (j == 1) return a_2;
        if (j == 2) return a_3;
        if (j == 3) return a_4;
        if (j == 4) return a_5;
        if (j == 5) return a_6;
        if (j == 6) return a_7;
        if (j == 7) return a_8;
        if (j == 8) return a_9;
        if (j == 9) return a_10;
        if (j == 10) return a_11;
        if (j == 11) return a_12;
        if (j == 12) return a_13;
        if (j == 13) return a_14;
        if (j == 14) return a_15;
        return a_16;
    }
    Param b_1 = toggle("B1", true).in("Row B").help("Include this step in rhythm B.");
    Param b_2 = b_1.repeat("B2", "b_2", "Row B", true);
    Param b_3 = b_1.repeat("B3", "b_3", "Row B", false);
    Param b_4 = b_1.repeat("B4", "b_4", "Row B", true);
    Param b_5 = b_1.repeat("B5", "b_5", "Row B", false);
    Param b_6 = b_1.repeat("B6", "b_6", "Row B", false);
    Param b_7 = b_1.repeat("B7", "b_7", "Row B", false);
    Param b_8 = b_1.repeat("B8", "b_8", "Row B", false);
    Param b_9 = b_1.repeat("B9", "b_9", "Row B", false);
    Param b_10 = b_1.repeat("B10", "b_10", "Row B", false);
    Param b_11 = b_1.repeat("B11", "b_11", "Row B", true);
    Param b_12 = b_1.repeat("B12", "b_12", "Row B", false);
    Param b_13 = b_1.repeat("B13", "b_13", "Row B", false);
    Param b_14 = b_1.repeat("B14", "b_14", "Row B", false);
    Param b_15 = b_1.repeat("B15", "b_15", "Row B", true);
    Param b_16 = b_1.repeat("B16", "b_16", "Row B", true);
    const Param& bAt(int j) {
        if (j == 0) return b_1;
        if (j == 1) return b_2;
        if (j == 2) return b_3;
        if (j == 3) return b_4;
        if (j == 4) return b_5;
        if (j == 5) return b_6;
        if (j == 6) return b_7;
        if (j == 7) return b_8;
        if (j == 8) return b_9;
        if (j == 9) return b_10;
        if (j == 10) return b_11;
        if (j == 11) return b_12;
        if (j == 12) return b_13;
        if (j == 13) return b_14;
        if (j == 14) return b_15;
        return b_16;
    }
    Input clock =
        gateIn("Clock").help("One rising edge per step. With no cable, follow song sixteenths.");
    Input reset = gateIn("Reset").help("The next clock, even a simultaneous one, plays step one.");
    Output a = gateOut("A").help("A 1 ms pulse on each programmed A hit.");
    Output b = gateOut("B").help("A 1 ms pulse on each programmed B hit.");
    Output gate = gateOut("Gate").help("A 1 ms pulse on each interpolated hit, including ghosts.");
    Output velocity = unipolarOut("Level").help(
        "Held strength of the last hit. An empty row fades the other in or out.");
    Output travel = cvOut("Travel").help(
        "Held signed distance from A to B in pattern lengths. Negative paths move earlier.");
    Output first = gateOut("First").help("A 1 ms pulse when the pattern starts.");

    struct Paths {
        Array<int, 16> left;
        Array<int, 16> right;
        int na = 0;
        int nb = 0;
        int size = 0;
        int from(int j) const {
            if (na == 0) return right[j];
            return left[idiv((2 * j + 1) * na, 2 * size)];
        }
        int to(int j) const {
            if (nb == 0) return left[j];
            return right[idiv((2 * j + 1) * nb, 2 * size)];
        }
    };
    void build(Paths& paths, int n) {
        for (int j = 0; j < n; ++j) {
            if (aAt(j).on()) {
                paths.left[paths.na] = j;
                ++paths.na;
            }
            if (bAt(j).on()) {
                paths.right[paths.nb] = j;
                ++paths.nb;
            }
        }
        paths.size = max(paths.na, paths.nb);
    }

    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse left;
        Pulse right;
        Pulse mixed;
        Pulse loop;
        double level = 0.0;
        double distance = 0.0;
        double count = -1.0;
        double last = 0.0;
        double origin = 0.0;
        bool playing = false;
        bool armed = false;
        void clear() {
            count = -1.0;
            level = 0.0;
            distance = 0.0;
            left.clear();
            right.clear();
            mixed.clear();
            loop.clear();
        }
    };
    Array<Voice, 16> voices;
    Shared<int> current;

    void play(Voice& v, int i, int c) {
        const int n = roundToInt(steps.at(i, c));
        const int j = wrap(toInt(fmod(v.count, n)), n);
        const double m = morph.at(i, c);
        const double soft = ghost.at(i, c);
        if (c == 0) current.set(j + 1);
        if (j == 0) v.loop.fire();
        if (aAt(j).on()) v.left.fire();
        if (bAt(j).on()) v.right.fire();
        Paths paths;
        build(paths, n);
        const double fade = paths.na == 0 ? m : (paths.nb == 0 ? 1.0 - m : 1.0);
        double loudest = 0.0;
        for (int k = 0; k < paths.size; ++k) {
            const int from = paths.from(k);
            const int to = paths.to(k);
            const double x = lerp(from, to, m);
            const double offset = abs(j - x);
            if (offset >= 1.0 - 1e-10) continue;
            const double strength = j == roundToInt(x) ? 1.0 - 0.5 * offset : soft * (1.0 - offset);
            if (strength * fade > loudest) {
                loudest = strength * fade;
                v.distance = (to - from) * 1.0 / n;
            }
        }
        if (loudest > 0.0) {
            v.level = loudest;
            v.mixed.fire();
        }
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const double stepPerFrame = 4.0 * t.tempo / 60.0 / sampleRate();
        const bool cable = clock.connected();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.restart.rose(reset[c][i]);
                if (restart) v.armed = true;
                const bool stop = !cable && !t.playing;
                if (restart || (stop && v.playing)) {
                    v.clear();
                    if (c == 0) current.set(0);
                }
                bool step = v.edge.rose(clock[c][i]);
                if (cable) {
                    v.armed = false;
                    if (step) v.count += 1.0;
                } else if (!stop) {
                    const double pos =
                        4.0 * (t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate());
                    const double cell = floor(pos + 1e-10);
                    step = v.playing ? cell != v.last : floor(pos - stepPerFrame + 1e-10) != cell;
                    // Anchor on the actual edge, even if it falls a fraction
                    // of a frame after the mathematical step boundary.
                    if (step && v.armed) {
                        v.origin = cell;
                        v.armed = false;
                    }
                    v.last = cell;
                    v.count = cell - v.origin;
                } else {
                    v.origin = 0.0;
                }
                v.playing = !cable && !stop;
                if (step) play(v, i, c);
                a[c][i] = v.left.next();
                b[c][i] = v.right.next();
                gate[c][i] = v.mixed.next();
                velocity[c][i] = v.level;
                travel[c][i] = v.distance;
                first[c][i] = v.loop.next();
            }
        }
    }

    void panel(Panel& p) {
        p.size(784, 270);
        for (int j = 0; j < 16; ++j) {
            p.toggle(aAt(j), 10 + 48 * j, 36, 44, 23);
            p.toggle(bAt(j), 10 + 48 * j, 168, 44, 23);
        }
        p.display(8, 64, 768, 100);
        p.knob(steps, 38, 224);
        p.knob(morph, 108, 224);
        p.knob(ghost, 178, 224);
        p.input(clock, 264, 225);
        p.input(reset, 322, 225);
        p.output(a, 410, 225);
        p.output(b, 470, 225);
        p.output(gate, 530, 225);
        p.output(velocity, 590, 225);
        p.output(travel, 650, 225);
        p.output(first, 710, 225);
    }
    void draw(Canvas& g) {
        Paths paths;
        const int n = steps.index();
        build(paths, n);
        const double m = morph.value();
        const double y = 74.0 + 80.0 * m;
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 64, 768, 100, 6);
        for (int j = 0; j < n; ++j) {
            g.fillStyle(j / 4 % 2 == 0 ? Theme::surface : Theme::raised);
            g.fillRoundRect(10 + j * 48, 67, 44, 94, 3);
            if (j + 1 == current.get()) {
                g.setStroke(Theme::text, 1.5);
                g.strokeRoundRect(10 + j * 48, 67, 44, 94, 3);
            }
        }
        g.setStroke(Theme::modulation, 1.5);
        g.strokeLine(10, y, 6 + 48 * n, y);
        for (int j = 0; j < paths.size; ++j) {
            const int left = paths.from(j);
            const int right = paths.to(j);
            const double x = lerp(left, right, m);
            const double aX = 32.0 + 48.0 * left;
            const double bX = 32.0 + 48.0 * right;
            g.setStroke(Theme::textMuted, 1.5);
            g.strokeLine(aX, 74, bX, 154);
            g.fillStyle(Theme::accent);
            if (paths.na > 0) g.fillCircle(aX, 74, 4);
            g.fillStyle(Theme::accent2);
            if (paths.nb > 0) g.fillCircle(bX, 154, 4);
            g.fillStyle(Theme::modulation);
            g.fillCircle(lerp(aX, bX, m), y, 4.5);
            g.setStroke(Theme::text, 1.5);
            g.strokeCircle(32.0 + 48.0 * round(x), y, 7.0);
        }
    }
    bool sliding = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) sliding = false;
        if (p.action() == PointerAction::Press) sliding = p.over(8, 64, 768, 100);
        if (sliding && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            morph.edit((p.y() - 74.0) * 1.25);
    }
    void factoryPatches(Patches& p) {
        p.add("Ghost bridge").set(morph, 40).set(ghost, 75);
        p.add("Split the backbeat")
            .set(a_4, false)
            .set(a_7, false)
            .set(a_12, false)
            .set(a_15, false)
            .set(morph, 55);
        p.add("In thirteen").set(steps, 13).set(morph, 70).set(b_8, true).set(ghost, 35);
    }
};

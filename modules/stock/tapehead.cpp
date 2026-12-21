// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Tapehead : Module {
    static constexpr ModuleInfo info = {
        .name = "CV Tapehead",
        .id = "com.suppleaudio.rack.tapehead",
        .vendor = "Supple Audio",
        .description =
            "Overdub a ring of CV samples and scrub two read heads across it at any speed.",
        .tags = {"sequencer", "memory", "cv", "sampling"}};

    Param length = integer("Length", 1, 32, 8)
                       .in("Tape")
                       .help(
                           "Loop size in clock steps. Shortening hides the remaining cells until "
                           "the loop grows again.");
    Param retain = percent("Keep", 0).in("Tape").help(
        "Percentage of a cell to retain on each write. Zero replaces it, 100 protects it.");
    Param speed = continuous("Speed", -4, 4, 1)
                      .in("Heads")
                      .help(
                          "Read speed in cells per clock. Try 0.5 for half speed or a negative "
                          "value to go backwards.");
    Param offset =
        continuous("Head A", 0, 32, 0)
            .in("Heads")
            .help("Read offset in cells. Drag across the tape to move A relative to the playhead.");
    Param gap = continuous("Gap", -32, 32, -3)
                    .in("Heads")
                    .help("Head B in cells relative to A. Shift-drag across the tape to place it.");
    Param snap = toggle("Snap", false)
                     .in("Heads")
                     .help("Read the nearest cell instead of blending adjacent values.");
    Input in = cvIn("In").help("Input sampled on every clock and limited to -1 to 1.");
    Input clock =
        gateIn("Clock").help("Write, then read on each rise. Defaults to song sixteenths.");
    Input punch = gateIn("Punch").normal(1.0).help(
        "Write only while high. Defaults on. The heads move even when low.");
    Input reset = gateIn("Reset").help(
        "Rewind the heads on the next clock, including a simultaneous one. Keep all cells.");
    Input erase = gateIn("Erase").help("Clear and rewind before any simultaneous write.");
    Input scan = unipolarIn("Scan").help(
        "Use a continuous address from first cell at 0 to last at 1 instead of Speed, before Head "
        "A.");
    Output out = cvOut("A").help("First head, from -1 to 1.");
    Output other = cvOut("B").help("Second head, from -1 to 1.");
    Output difference = cvOut("Delta").help("Half of A minus B. Detect contrasts inside the loop.");
    Output position = phaseOut("Write").help(
        "Write position divided by the loop length, stepping from 0 toward 1.");
    Output start = gateOut("Start").help(
        "A 1 ms pulse on the first write position of each pass, even with Punch low.");

    struct Voice {
        Array<double, 32> tape;
        Trigger edge;
        Trigger enable;
        Trigger rewind;
        Trigger clear;
        Pulse marker;
        int writer = -1;
        double reader = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<double, 32> samples;
    Shared<int> writeCell;
    Shared<double> origin;

    double circle(double p, int n) { return p - n * floor(p / n); }
    double sampleAt(const Voice& v, double pos, int n) {
        if (snap.on()) return v.tape[wrap(roundToInt(pos), n)];
        int k = floorToInt(pos);
        return lerp(v.tape[wrap(k, n)], v.tape[wrap(k + 1, n)], pos - k);
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 4.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                int n = roundToInt(length.at(i, c));
                bool clear = v.clear.rose(erase[c][i]);
                if (clear) {
                    v.tape.fill(0.0);
                    if (c == 0) {
                        for (int k = 0; k < 32; ++k) samples[k] = 0.0;
                    }
                }
                if (v.rewind.rose(reset[c][i]) || clear) {
                    v.writer = -1;
                    v.reader = 0.0;
                    v.marker.clear();
                }
                v.enable.rose(punch[c][i]);
                double clockLevel = clock[c][i];
                if (song) {
                    // Round sub-frame residue at exact boundaries. A locate only
                    // starts a step if its first frame crosses the song grid.
                    double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    double ticks = beat * 4.0 + 1.0e-10;
                    double phase = ticks - floor(ticks);
                    clockLevel = phase < stepPerFrame ? 1.0 : 0.0;
                }
                if (v.edge.rose(clockLevel)) {
                    if (v.writer >= 0) v.reader = circle(v.reader + speed.at(i, c), n);
                    v.writer = wrap(v.writer + 1, n);
                    if (v.writer == 0) v.marker.fire();
                    if (v.enable.high()) {
                        double value = clamp(in[c][i], -1.0, 1.0);
                        double prior = v.tape[v.writer];
                        v.tape[v.writer] = lerp(value, prior, retain.at(i, c));
                        if (c == 0) samples[v.writer] = v.tape[v.writer];
                    }
                }
                double base = scan.connected() ? clamp(scan[c][i], 0.0, 1.0) * (n - 1) : v.reader;
                double a = circle(base + offset.at(i, c), n);
                double b = circle(a + gap.at(i, c), n);
                double sampleA = sampleAt(v, a, n);
                double sampleB = sampleAt(v, b, n);
                out[c][i] = sampleA;
                other[c][i] = sampleB;
                difference[c][i] = (sampleA - sampleB) * 0.5;
                position[c][i] = 1.0 * wrap(max(v.writer, 0), n) / n;
                start[c][i] = v.marker.next();
                if (c == 0 && i == frames - 1) {
                    writeCell.set(v.writer < 0 ? 0 : wrap(v.writer, n) + 1);
                    origin.set(base);
                }
            }
        }
    }
    void panel(Panel& p) {
        p.size(328, 300);
        p.display(8, 32, 312, 96);
        p.knob(length, 32, 156);
        p.knob(retain, 84, 156);
        p.knob(speed, 136, 156);
        p.knob(offset, 188, 156);
        p.knob(gap, 240, 156);
        p.toggle(snap, 270, 145, 48, 22);
        p.input(in, 34, 213);
        p.input(clock, 86, 213);
        p.input(punch, 138, 213);
        p.input(reset, 190, 213);
        p.input(erase, 242, 213);
        p.input(scan, 294, 213);
        p.output(out, 60, 261);
        p.output(other, 112, 261);
        p.output(difference, 164, 261);
        p.output(position, 216, 261);
        p.output(start, 268, 261);
    }
    void draw(Canvas& g) {
        int n = length.index();
        double stride = 300.0 / n;
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 312, 96, 5);
        for (int k = 0; k < n; ++k) {
            double x = 14 + k * stride;
            double h = samples[k] * 31;
            g.fillStyle(Theme::raised);
            g.fillRoundRect(x + 1, 49, stride - 2, 64, 2);
            g.fillStyle(Theme::modulation);
            g.fillRoundRect(x + 2, 81 - max(0.0, h), stride - 4, max(1.0, abs(h)), 1);
            if (writeCell.get() == k + 1) {
                g.fillStyle(Theme::textMuted);
                g.fillRect(x + 2, 117, stride - 4, 3);
            }
        }
        double a = circle(origin.get() + offset.value(), n);
        double b = circle(a + gap.value(), n);
        if (snap.on()) {
            a = round(a);
            b = round(b);
        }
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(10);
        for (int k = 0; k < 2; ++k) {
            double x = 14 + stride * circle((k == 0 ? a : b) + 0.5, n);
            int ink = k == 0 ? Theme::accent : Theme::accent2;
            g.setStroke(ink, 1.5);
            g.strokeLine(x, 49, x, 113);
            g.fillStyle(ink);
            if (k == 0)
                g.fillText("A", x, 41);
            else
                g.fillText("B", x, 121);
        }
    }
    int dragging = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press && p.over(8, 32, 312, 96))
            dragging = p.shift() ? 2 : 1;
        if (p.action() == PointerAction::Release) dragging = 0;
        if (dragging == 0 ||
            (p.action() != PointerAction::Press && p.action() != PointerAction::Drag))
            return;
        int n = length.index();
        double k = clamp((p.x() - 14) * n / 300.0 - 0.5, 0.0, n - 1.0);
        if (snap.on()) k = round(k);
        if (dragging == 1)
            offset.edit(circle(k - origin.get(), n));
        else
            gap.edit(k - circle(origin.get() + offset.value(), n));
    }
    void factoryPatches(Patches& p) {
        p.add("Half remembered").set(speed, 0.5).set(retain, 50).set(length, 11).set(gap, -2.5);
        p.add("Backwards glance").set(speed, -1).set(gap, 1).set(offset, 3).set(snap, true);
        p.add("Orbit of five").set(length, 16).set(gap, 5).set(speed, 1.25).set(retain, 25);
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Slide each Euclidean onset towards its own seat in a packed group.
// Interpolating integer positions in this order preserves the number of
// hits and makes a gap before a note a usable source of articulation.
struct Necklace : Module {
    static constexpr ModuleInfo info = {
        .name = "Necklace",
        .id = "com.suppleaudio.rack.necklace",
        .vendor = "Supple Audio",
        .description = "Gather an even rhythm into clusters and turn it a little further each lap.",
        .tags = {"rhythm", "euclidean", "pattern", "song"}};

    Param steps = integer("Steps", 1, 32, 16).help("Clock steps in one lap.");
    Param hits =
        integer("Hits", 0, 32, 5).help("Beads in the lap, up to Steps. Zero gives only rests.");
    Param turn =
        integer("Turn", -31, 31, 0)
            .help("Rotate all beads in steps. Positive is later. Drag the ring to turn it.");
    Param gather = percent("Gather", 0, -100, 100)
                       .help(
                           "At zero, space hits evenly. Pack them at the start with positive "
                           "values or at the end with negative.");
    Param drift = integer("Drift", -16, 16, 0)
                      .help("Turn this many more steps on each lap. Reset brings the ring home.");

    Input clock =
        gateIn("Clock").help("Advance one step on a rise, or use song sixteenths when empty.");
    Input reset =
        gateIn("Reset").help("Start a fresh lap on the next clock, including a simultaneous one.");
    Output gate = gateOut("Gate").help("A 1 ms pulse for each bead.");
    Output rest = gateOut("Rest").help("A 1 ms pulse for each empty step.");
    Output accent =
        gateOut("Accent").help("Pulse on a hit after a gap at least as long as the average.");
    Output velocity = unipolarOut("Level").help(
        "Held strength of the last hit. Longer gaps leave more room for a strong attack.");
    Output lap =
        gateOut("Lap").help("A 1 ms pulse on the first step of every lap, even when it is empty.");

    int place(int j, int n, int k, double shape) const {
        const int even = idiv(j * n + k - 1, k);
        const int packed = shape >= 0.0 ? j : n - k + j;
        const int blend = roundToInt(1024.0 * abs(shape));
        return idiv(even * (1024 - blend) + packed * blend + 512, 1024);
    }
    int gap(int j, int n, int k, double shape) const {
        const int before = j == 0 ? place(k - 1, n, k, shape) - n : place(j - 1, n, k, shape);
        return place(j, n, k, shape) - before;
    }

    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse on;
        Pulse off;
        Pulse strong;
        Pulse first;
        double level = 0.0;
        double count = -1.0;
        double origin = 0.0;
        double last = 0.0;
        bool playing = false;
        bool armed = false;
        void clear() {
            count = -1.0;
            level = 0.0;
            on.clear();
            off.clear();
            strong.clear();
            first.clear();
        }
    };
    Array<Voice, 16> voices;
    Shared<int> cursor;
    Shared<int> rotation;

    void strike(Voice& v, double index, int i, int c) {
        const int n = roundToInt(steps.at(i, c));
        const int k = min(n, roundToInt(hits.at(i, c)));
        const double shape = gather.at(i, c);
        const int step = wrap(toInt(fmod(index, n)), n);
        const int loop = toInt(fmod(floor(index / n), n));
        const int extra = loop * roundToInt(drift.at(i, c));
        const int local = wrap(step - roundToInt(turn.at(i, c)) - extra, n);
        if (c == 0) {
            cursor.set(step + 1);
            rotation.set(extra);
        }
        if (step == 0) v.first.fire();
        for (int j = 0; j < k; ++j) {
            if (local != place(j, n, k, shape)) continue;
            const int space = gap(j, n, k, shape);
            v.on.fire();
            if (space * k >= n) v.strong.fire();
            v.level = 0.25 + 0.75 * min(1.0, space * k / (1.25 * n));
            return;
        }
        v.off.fire();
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
                    if (c == 0) {
                        cursor.set(0);
                        rotation.set(0);
                    }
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
                if (step) strike(v, v.count, i, c);
                gate[c][i] = v.on.next();
                rest[c][i] = v.off.next();
                accent[c][i] = v.strong.next();
                velocity[c][i] = v.level;
                lap[c][i] = v.first.next();
            }
        }
    }

    void panel(Panel& p) {
        p.size(280, 347);
        p.display(10, 34, 260, 144);
        p.knob(steps, 30, 207);
        p.knob(hits, 85, 207);
        p.knob(turn, 140, 207);
        p.knob(gather, 195, 207);
        p.knob(drift, 250, 207);
        p.input(clock, 55, 262);
        p.input(reset, 112, 262);
        p.output(lap, 225, 262);
        p.output(gate, 55, 310);
        p.output(rest, 112, 310);
        p.output(accent, 169, 310);
        p.output(velocity, 225, 310);
    }
    void draw(Canvas& g) {
        const int n = max(1, steps.index());
        const int k = min(hits.index(), n);
        const int shift = turn.index() + rotation.get();
        const double shape = gather.value();
        const int playing = cursor.get() - 1;
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 260, 144, 7);
        g.setStroke(Theme::line, 1.0);
        g.strokeCircle(83, 106, 55);
        for (int j = 0; j < n; ++j) {
            const double angle = twoPi * j / n;
            const double x = 83.0 + 55.0 * sin(angle);
            const double y = 106.0 - 55.0 * cos(angle);
            g.fillStyle(j == 0 ? Theme::textMuted : Theme::lineLit);
            g.fillCircle(x, y, 2.2);
            if (playing == j) {
                g.setStroke(Theme::text, 1.5);
                g.strokeCircle(x, y, 7.0);
            }
        }
        for (int j = 0; j < k; ++j) {
            const int here = place(j, n, k, shape);
            const int after = place(imod(j + 1, k), n, k, shape);
            const double angle = twoPi * wrap(here + shift, n) / n;
            const double next = twoPi * wrap(after + shift, n) / n;
            g.setStroke(Theme::lineLit, 1.0);
            g.strokeLine(83.0 + 45.0 * sin(angle), 106.0 - 45.0 * cos(angle),
                         83.0 + 45.0 * sin(next), 106.0 - 45.0 * cos(next));
            const int space = gap(j, n, k, shape);
            g.fillStyle(space * k >= n ? Theme::accent : Theme::accent2);
            g.fillCircle(83.0 + 55.0 * sin(angle), 106.0 - 55.0 * cos(angle), 4.1);
            const double w = 92.0 / max(n, 16);
            const double height = 9.0 + 30.0 * min(1.0, space * k / (1.25 * n));
            g.fillRect(160.0 + wrap(here + shift, n) * w, 149.0 - height, w - 1.0, height);
        }
        g.fillStyle(Theme::text);
        g.monoFont(17);
        g.fillText(format("%d / %d", k, n), 161, 71);
        g.fillStyle(Theme::textMuted);
        g.boldFont(10);
        g.fillText("HITS   /   STEPS", 161, 90);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(160, 151, 252, 151);
    }
    bool held = false;
    double fromAngle = 0.0;
    int fromTurn = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) held = false;
        if (p.action() == PointerAction::Press) {
            held = p.within(83, 106, 67) && !p.within(83, 106, 18);
            fromAngle = atan2(p.x() - 83.0, 106.0 - p.y());
            fromTurn = turn.index();
        }
        if (held && p.action() == PointerAction::Drag) {
            const double angle = atan2(p.x() - 83.0, 106.0 - p.y());
            const int n = max(1, steps.index());
            const int delta = roundToInt((angle - fromAngle) * n / twoPi);
            turn.edit(imod(fromTurn + delta, n));
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Three in eight").set(steps, 8).set(hits, 3);
        p.add("Passing lanterns").set(steps, 13).set(hits, 5).set(gather, -38).set(drift, 2);
        p.add("Seven then silence").set(steps, 24).set(hits, 7).set(gather, 85).set(turn, 1);
    }
};

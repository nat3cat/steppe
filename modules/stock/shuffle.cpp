// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A time map with fixed ends. Move the midpoint of the beat, then the
// midpoint inside each of its new halves. No order can invert and a pulse
// can be early without delaying the rest of the rack.
struct Shuffle : Module {
    static constexpr ModuleInfo info = {
        .name = "Shuffle",
        .id = "com.suppleaudio.rack.shuffle",
        .vendor = "Supple Audio",
        .description = "Push or drag three subdivisions inside a beat by moving the timing marks.",
        .tags = {"rhythm", "swing", "phase", "song"}};

    Param swing = percent("Swing", 20, -60, 60)
                      .help("Move the offbeat by a share of half a beat. Positive is late.");
    Param front = percent("Front", 0, -65, 65)
                      .help("Move the second tick within the first half. Positive is late.");
    Param back = percent("Back", 0, -65, 65)
                     .help("Move the fourth tick within the second half. Positive is late.");
    Param amount =
        percent("Amount", 100).help("Blend from straight to the drawn feel, sampled at each beat.");

    Input phase =
        phaseIn("Phase").help("One rising ramp per beat. Without a cable, use the song's beats.");
    Input run = gateIn("Run").normal(1.0).help(
        "Low mutes the clock. High by default. Patch Run alongside Phase from Pulse Bank.");
    Input reset = gateIn("Reset").help("A rise starts a fresh beat at the current input phase.");
    Output out = phaseOut("Out").help(
        "The bent beat ramp. Each moved mark lands on a quarter of this ramp.");
    Output tick = gateOut("Tick").help("Four 1 ms pulses per beat at the new positions.");
    Output half = gateOut("Half").help("A 1 ms pulse at the beat and the moved offbeat.");
    Output gate = gateOut("Gate").help("High for the first half of each new step.");
    Output length =
        unipolarOut("Length").help("How much of the beat this step takes. Straight gives 0.25.");

    struct Marks {
        double first = 0.25;
        double middle = 0.5;
        double last = 0.75;
        void place(double centre, double early, double late, double depth) {
            const double m = 0.5 + 0.5 * centre;
            first = lerp(0.25, m * (0.5 + 0.5 * early), depth);
            middle = lerp(0.5, m, depth);
            last = lerp(0.75, m + (1.0 - m) * (0.5 + 0.5 * late), depth);
        }
        double at(int k) const {
            if (k == 0) return 0.0;
            if (k == 1) return first;
            if (k == 2) return middle;
            if (k == 3) return last;
            return 1.0;
        }
    };
    struct Voice {
        Trigger restart;
        Trigger enabled;
        Pulse four;
        Pulse two;
        Marks marks;
        double origin = 0.0;
        double previous = 0.0;
        int part = -1;
        bool cable = false;
    };
    Array<Voice, 16> voices;
    Shared<double> cursor;
    Shared<bool> playing;

    void process(int frames) {
        const Transport t = gridTransport();
        const bool cable = phase.connected();
        const double beatStep = cable ? 0.0 : t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                v.enabled.rose(run[c][i]);
                const bool active = v.enabled.high() && (cable || t.playing);
                const bool start = v.restart.rose(reset[c][i]);
                if (start || !active || cable != v.cable) {
                    v.origin = 0.0;
                    v.part = -1;
                    v.four.clear();
                    v.two.clear();
                    v.cable = cable;
                }
                if (!active) continue;
                const double pos = cable ? clamp(phase[c][i], 0.0, 1.0 - 1e-9)
                                         : t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                if (start) v.origin = pos;
                const double p = pos - v.origin;
                const double x = abs(p - round(p)) < 1e-10 ? 0.0 : p - floor(p);
                if (v.part < 0 || x < v.previous - 0.5)
                    v.marks.place(swing.at(i, c), front.at(i, c), back.at(i, c), amount.at(i, c));
                const int part = x + 1e-10 < v.marks.middle ? (x + 1e-10 < v.marks.first ? 0 : 1)
                                                            : (x + 1e-10 < v.marks.last ? 2 : 3);
                const double before = v.marks.at(part);
                const double span = v.marks.at(part + 1) - before;
                const double local = max(0.0, (x - before) / span);
                if (part != v.part &&
                    (v.part >= 0 || local < 1e-9 || x - before + 1e-10 < beatStep)) {
                    v.four.fire();
                    if (part == 0 || part == 2) v.two.fire();
                }
                v.part = part;
                v.previous = x;
                out[c][i] = 0.25 * (part + local);
                tick[c][i] = v.four.next();
                half[c][i] = v.two.next();
                gate[c][i] = local < 0.5 - 1e-10 ? 1.0 : 0.0;
                length[c][i] = span;
            }
        }
        playing.set(voices[0].part >= 0);
        cursor.set(voices[0].previous);
    }

    void panel(Panel& p) {
        p.size(256, 286);
        p.display(10, 34, 236, 76);
        p.knob(swing, 32, 139);
        p.knob(front, 96, 139);
        p.knob(back, 160, 139);
        p.knob(amount, 224, 139);
        p.input(phase, 32, 201);
        p.input(run, 96, 201);
        p.input(reset, 160, 201);
        p.output(out, 224, 201);
        p.output(tick, 32, 249);
        p.output(half, 96, 249);
        p.output(gate, 160, 249);
        p.output(length, 224, 249);
    }
    void draw(Canvas& g) {
        Marks shape;
        shape.place(swing.value(), front.value(), back.value(), 1.0);
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 236, 76, 6);
        for (int j = 0; j < 5; ++j) {
            const double a = 22.0 + 53.0 * j;
            const double b = 22.0 + 212.0 * shape.at(j);
            const double live = lerp(a, b, amount.value());
            g.setStroke(Theme::line, 1.0);
            g.strokeLine(a, 46, a, 97);
            g.setStroke(j == 2 ? Theme::accent : Theme::lineLit, 1.5);
            g.strokeLine(a, 47, b, 88);
            g.fillStyle(j == 2 ? Theme::accent : Theme::accent2);
            g.fillCircle(b, 88, j == 0 || j == 4 ? 2.0 : 4.5);
            g.fillRect(live - 1.0, 97, 2, 6);
        }
        if (playing.get()) {
            const double now = 22.0 + cursor.get() * 212.0;
            g.setStroke(Theme::text, 1.5);
            g.strokeLine(now, 43, now, 103);
        }
    }
    int dragging = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) dragging = 0;
        if (p.action() == PointerAction::Press) {
            Marks shape;
            shape.place(swing.value(), front.value(), back.value(), 1.0);
            dragging = 0;
            double best = 13.0;
            for (int j = 1; j <= 3; ++j) {
                const double d = hypot(p.x() - 22.0 - 212.0 * shape.at(j), p.y() - 88.0);
                if (d < best) {
                    dragging = j;
                    best = d;
                }
            }
        }
        if (p.action() != PointerAction::Drag || dragging == 0) return;
        const double x = (p.x() - 22.0) / 212.0;
        const double m = 0.5 + 0.5 * swing.value();
        if (dragging == 1) front.edit(200.0 * x / m - 100.0);
        if (dragging == 2) swing.edit(200.0 * x - 100.0);
        if (dragging == 3) back.edit(200.0 * (x - m) / (1.0 - m) - 100.0);
    }
    void factoryPatches(Patches& p) {
        p.add("Triplet walk").set(swing, 33.3333333333);
        p.add("Late hats").set(swing, 0).set(front, 27).set(back, 36);
        p.add("Lean forward").set(swing, -7).set(front, 12).set(back, -32);
    }
};

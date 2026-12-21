// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Each handle lives in one quarter of a cycle. Cables can move any of
// them independently without exchanging their order or losing a segment.
struct Shape {
    double ta = 0.08;
    double tb = 0.32;
    double tc = 0.64;
    double td = 0.84;
    double a = 1.0;
    double b = 0.35;
    double c = 0.8;
    double d = 0.15;
    double curve = 0.65;

    double arc(double start, double finish, double f) {
        const double u = clamp(f, 0.0, 1.0);
        return lerp(start, finish, u + curve * u * (1.0 - u) * (2.0 * u - 1.0));
    }

    double at(double t, double initial, bool leaving, double tail) {
        if (t < ta) return arc(initial, a, t / ta);
        if (t < tb) return arc(a, b, (t - ta) / (tb - ta));
        if (t < tc) return arc(b, c, (t - tb) / (tc - tb));
        if (t < td) return arc(leaving ? tail : c, d, (t - tc) / (td - tc));
        return arc(d, 0.0, (t - td) / (1.0 - td));
    }
};

struct Segments : Module {
    static constexpr ModuleInfo info = {
        .name = "Loop Envelope",
        .id = "com.suppleaudio.rack.segments",
        .vendor = "Supple Audio",
        .description =
            "Draw a five-part envelope and let the middle two points rock back and forth.",
        .tags = {"modulation", "envelope", "loop", "multistage"}};

    Param time =
        milliseconds("Time", 10, 60000, 2000)
            .in("Playback")
            .help(
                "Length in ms from start to finish, excluding any extra time in the middle loop.");
    Param smooth = percent("Round", 65)
                       .in("Playback")
                       .help("Blend straight segments into curves that slow down at every point.");
    Param mode = choice("Mode", {"Loop", "Once", "Gate"}, 0)
                     .in("Playback")
                     .help(
                         "Loop runs freely. Once plays a full shape. Gate rocks between B and C "
                         "while high and releases via D.");
    Param levelA = percent("A", 100).in("Levels").help(
        "First peak from 0 to 1. Drag point A to set level and time.");
    Param levelB =
        percent("B", 35).in("Levels").help("Level at the left turn of the gated loop, 0 to 1.");
    Param levelC =
        percent("C", 80).in("Levels").help("Level at the right turn of the gated loop, 0 to 1.");
    Param levelD =
        percent("D", 15).in("Levels").help("Last level before returning to silence, 0 to 1.");
    Param timeA = percent("At A", 8, 1, 24)
                      .in("Positions")
                      .help("Point A's position from 1% to 24% of Time.");
    Param timeB = percent("At B", 32, 26, 49)
                      .in("Positions")
                      .help("Point B's position from 26% to 49% of Time.");
    Param timeC = percent("At C", 64, 51, 74)
                      .in("Positions")
                      .help("Point C's position from 51% to 74% of Time.");
    Param timeD = percent("At D", 84, 76, 99)
                      .in("Positions")
                      .help("Point D's position from 76% to 99% of Time.");

    Input gate = gateIn("Gate").help(
        "A rise starts from the current level. In Gate mode, fall starts the release.");
    Input reset = gateIn("Reset").help(
        "Restart at zero on a rising edge, even if a shape is already playing.");
    Input scan = phaseIn("Scan").help(
        "Scrub the shape directly from 0 to 1 in place of its internal playback.");
    Output out = unipolarOut("Out").help("Envelope from 0 to 1.");
    Output phase = phaseOut("Phase").help(
        "Position in the full shape, running backwards on the return from C to B.");
    Output middle = gateOut("Middle").help("High inside the B to C segment, in either direction.");
    Output end = gateOut("End").help("A 1 ms pulse as internal playback finishes or wraps.");

    struct Head {
        Trigger key;
        Trigger clear;
        Pulse done;
        bool active = false;
        bool back = false;
        bool leaving = false;
        double t = 0.0;
        double initial = 0.0;
        double tail = 0.0;
        double value = 0.0;

        void start(double from) {
            t = 0.0;
            initial = from;
            active = true;
            back = false;
            leaving = false;
        }
    };
    Array<Head, 16> head;
    Shared<double> marker;
    Shared<double> height;
    Shared<bool> showing;

    void process(int frames) {
        for (int ch = 0; ch < channels(); ++ch) {
            Head& h = head[ch];
            Shape s;
            for (int i = 0; i < frames; ++i) {
                s.a = levelA.at(i, ch);
                s.b = levelB.at(i, ch);
                s.c = levelC.at(i, ch);
                s.d = levelD.at(i, ch);
                s.ta = timeA.at(i, ch);
                s.tb = timeB.at(i, ch);
                s.tc = timeC.at(i, ch);
                s.td = timeD.at(i, ch);
                s.curve = smooth.at(i, ch);
                const int style = roundToInt(mode.at(i, ch));
                end[ch][i] = h.done.next();
                const bool wasHigh = h.key.high();
                const bool rise = h.key.rose(gate[ch][i]);
                const bool restart = h.clear.rose(reset[ch][i]);
                if (restart || rise || (!h.active && style == 0)) h.start(restart ? 0.0 : h.value);
                if (scan.connected()) {
                    const double t = clamp(scan[ch][i], 0.0, 1.0);
                    h.value = s.at(t, 0.0, false, 0.0);
                    phase[ch][i] = t;
                    middle[ch][i] = t >= s.tb && t <= s.tc ? 1.0 : 0.0;
                } else if (h.active) {
                    const bool hold = style == 2 && h.key.high();
                    if (style == 2 && wasHigh && !hold && !restart && !h.leaving) {
                        h.tail = h.value;
                        h.leaving = true;
                        h.back = false;
                        h.t = s.tc;
                    }
                    if (!hold) h.back = false;
                    // Release starts at the current height, regardless of how
                    // early the key went up or which way the head was moving.
                    h.value = s.at(h.t, h.initial, h.leaving, h.tail);
                    phase[ch][i] = h.t;
                    middle[ch][i] = !h.leaving && h.t >= s.tb && h.t <= s.tc ? 1.0 : 0.0;
                    const double step = 1000.0 / (sampleRate() * time.at(i, ch));
                    h.t += h.back ? -step : step;
                    if (hold && !h.leaving) {
                        if (!h.back && h.t >= s.tc) {
                            h.t = max(s.tb, 2.0 * s.tc - h.t);
                            h.back = true;
                        } else if (h.back && h.t <= s.tb) {
                            h.t = min(s.tc, 2.0 * s.tb - h.t);
                            h.back = false;
                        }
                    } else if (h.t >= 1.0 - 1e-9) {
                        const double remainder = max(0.0, h.t - 1.0);
                        h.start(0.0);
                        h.t = remainder;
                        h.active = style == 0;
                        h.done.fire();
                    }
                } else {
                    h.value = 0.0;
                    phase[ch][i] = 0.0;
                    middle[ch][i] = 0.0;
                }
                out[ch][i] = h.value;
            }
        }
        marker.set(phase[0][frames - 1]);
        height.set(out[0][frames - 1]);
        showing.set(scan.connected() || head[0].active);
    }

    void factoryPatches(Patches& p) {
        p.add("Bowed Tremolo")
            .set(mode, "gate")
            .set(time, 640)
            .set(levelB, 53)
            .set(levelC, 92)
            .set(timeB, 38)
            .set(timeC, 53)
            .set(smooth, 100);
        p.add("Double Knock")
            .set(mode, "once")
            .set(time, 340)
            .set(timeA, 1)
            .set(levelB, 0)
            .set(timeC, 52)
            .set(levelC, 62)
            .set(levelD, 4)
            .set(smooth, 23);
        p.add("Late Bloom")
            .set(time, 5700)
            .set(levelA, 14)
            .set(levelB, 9)
            .set(levelC, 100)
            .set(timeC, 71)
            .set(levelD, 73)
            .set(smooth, 100);
    }

    void panel(Panel& p) {
        p.size(272, 398);
        p.display(8, 32, 256, 110);
        p.knob(levelA, 34, 168);
        p.knob(levelB, 102, 168);
        p.knob(levelC, 170, 168);
        p.knob(levelD, 238, 168);
        p.knob(timeA, 34, 234);
        p.knob(timeB, 102, 234);
        p.knob(timeC, 170, 234);
        p.knob(timeD, 238, 234);
        p.knob(time, 34, 300);
        p.choice(mode, 68, 289, 136, 22);
        p.knob(smooth, 238, 300);
        p.input(gate, 21, 362);
        p.input(reset, 59, 362);
        p.input(scan, 97, 362);
        p.output(out, 137, 362);
        p.output(phase, 175, 362);
        p.output(middle, 213, 362);
        p.output(end, 251, 362);
    }

    const Param& position(int k) {
        if (k == 0) return timeA;
        if (k == 1) return timeB;
        if (k == 2) return timeC;
        return timeD;
    }

    const Param& control(int k) {
        if (k == 0) return levelA;
        if (k == 1) return levelB;
        if (k == 2) return levelC;
        return levelD;
    }

    void draw(Canvas& g) {
        Shape s;
        s.a = levelA.value();
        s.b = levelB.value();
        s.c = levelC.value();
        s.d = levelD.value();
        s.ta = timeA.value();
        s.tb = timeB.value();
        s.tc = timeC.value();
        s.td = timeD.value();
        s.curve = smooth.value();
        g.shadedWell(8, 32, 256, 110, Theme::ground, Theme::recess);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(9);
        g.setStroke(Theme::line, 1);
        for (int k = 0; k <= 4; ++k) g.strokeLine(20 + 58 * k, 51, 20 + 58 * k, 131);
        for (int j = 0; j < 3; ++j) g.strokeLine(20, 58 + 36 * j, 252, 58 + 36 * j);
        if (mode.index() == 2) {
            g.fillStyle(Theme::accent);
            g.globalAlpha(0.13);
            g.fillRect(20 + 232 * s.tb, 50, 232 * (s.tc - s.tb), 81);
            g.globalAlpha(1);
        }
        g.setStroke(Theme::modulation, 2);
        g.beginPath();
        g.moveTo(20, 130);
        for (int j = 1; j <= 232; ++j)
            g.lineTo(20 + j, 130 - 72 * s.at(j / 232.0, 0.0, false, 0.0));
        g.stroke();
        for (int k = 0; k < 4; ++k) {
            const double px = 20 + 232 * position(k).value();
            const double py = 130 - 72 * control(k).value();
            g.fillStyle(Theme::textMuted);
            g.fillText(k == 0 ? "A" : k == 1 ? "B" : k == 2 ? "C" : "D", 49 + 58 * k, 44);
            g.fillStyle(Theme::accent);
            g.fillCircle(px, py, 4);
        }
        if (showing.get()) {
            const double px = 20 + 232 * marker.get();
            g.setStroke(Theme::textMuted, 1);
            g.strokeLine(px, 51, px, 132);
            g.fillStyle(Theme::text);
            g.fillCircle(px, 130 - 72 * height.get(), 3);
        }
    }

    int grip = -1;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) grip = -1;
        if (p.action() == PointerAction::Press && p.over(8, 32, 256, 110))
            grip = clamp(floorToInt((p.x() - 20.0) / 58.0), 0, 3);
        if (grip < 0 || (p.action() != PointerAction::Press && p.action() != PointerAction::Drag))
            return;
        const double local = (p.x() - 20.0 - 58.0 * grip) / 58.0;
        position(grip).editNormalized(clamp((local - 0.04) / 0.92, 0.0, 1.0));
        control(grip).editNormalized(clamp((130.0 - p.y()) / 72.0, 0.0, 1.0));
    }
};

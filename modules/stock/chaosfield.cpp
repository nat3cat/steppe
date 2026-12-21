// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Two rotations on a torus. Each shears the other's phase, first along
// one axis, then the other. With Twist down they are independent wheels.
struct Rotors {
    double u = 0.113;
    double v = 0.371;

    void turn(double a, double b, double twist) {
        u += a / 360.0 + 0.45 * twist * sin(twoPi * v);
        u -= floor(u);
        v += b / 360.0 - 0.45 * twist * sin(twoPi * u);
        v -= floor(v);
    }
};

struct ChaosField : Module {
    static constexpr ModuleInfo info = {
        .name = "Chaos Field",
        .id = "com.suppleaudio.rack.chaosfield",
        .vendor = "Supple Audio",
        .description = "Clock two linked rotors from repeating figures into chaotic motion.",
        .tags = {"modulation", "chaos", "attractor", "xy"}};

    Param rate =
        frequency("Rate", 0.02, 100, 8).in("Travel").help("Moves per second without a clock.");
    Param glide = milliseconds("Glide", 0, 4000, 95)
                      .in("Travel")
                      .help(
                          "Time in ms to reach each point. An early clock bends the path towards "
                          "the next point.");
    Param voices = integer("Voices", 1, 16, 1)
                       .in("Travel")
                       .help(
                           "Minimum channels, sampled from channel one on the rack grid. Each "
                           "starts at its own point.");
    Param turnX = degrees("Turn X", -180, 180, 36)
                      .in("Field")
                      .help(
                          "Horizontal rotor step in degrees. At zero Twist, 90 degrees repeats "
                          "every four steps.");
    Param turnY = degrees("Turn Y", -180, 180, 54)
                      .in("Field")
                      .help("Vertical rotor step in degrees. Negative values reverse the wheel.");
    Param twist =
        percent("Twist", 46)
            .in("Field")
            .help("Each wheel bends the other's step by up to 162 degrees at full twist.");

    Input clock =
        gateIn("Clock").help("Advance on a rising edge. Leave open for the internal rate.");
    Input reset = gateIn("Reset").help(
        "Rewind the field. The first clock, even on the same frame, plays the starting point.");
    Input push = cvIn("Push").help(
        "Nudge the horizontal rotor by up to 90 degrees per step for a -1 to 1 signal.");
    Output x = cvOut("X").help("Horizontal coordinate from -1 to 1, gliding between steps.");
    Output y = cvOut("Y").help("Vertical coordinate from -1 to 1, gliding between steps.");
    Output jump =
        unipolarOut("Jump").help("Distance between the last two targets. Opposite corners give 1.");

    struct Walker {
        Rotors wheels;
        Trigger clocked;
        Trigger clear;
        double homeX = 0.0;
        double homeY = 0.0;
        double tick = 0.0;
        bool ready = false;
        double fromX = 0.0;
        double fromY = 0.0;
        double targetX = 0.0;
        double targetY = 0.0;
        double currentX = 0.0;
        double currentY = 0.0;
        double size = 0.0;
        double t = 1.0;

        void rewind() {
            wheels.u = homeX;
            wheels.v = homeY;
            ready = false;
            tick = 0.0;
            currentX = 0.0;
            currentY = 0.0;
            size = 0.0;
            t = 1.0;
            clocked.clear();
        }
    };
    Array<Walker, 16> path;
    int count = 0;
    SharedArray<double, 64> tailX;
    SharedArray<double, 64> tailY;
    Shared<int> head;
    Shared<int> filled;
    Shared<double> angleX;
    Shared<double> angleY;
    int next = 0;
    int used = 0;
    int skip = 0;

    void prepare() {
        Random origin;
        for (int c = 0; c < 16; ++c) {
            origin.seed(seed() + 15485863 * c);
            path[c].homeX = origin.next();
            path[c].homeY = origin.next();
            path[c].rewind();
        }
    }

    void process(int frames) {
        const Transport t = gridTransport();
        if (count == 0 || t.offset == 0) count = roundToInt(voices.at(0, 0));
        const int n = max(count, channels());
        x.setChannels(n);
        y.setChannels(n);
        jump.setChannels(n);
        for (int c = 0; c < n; ++c) {
            Walker& w = path[c];
            for (int i = 0; i < frames; ++i) {
                if (w.clear.rose(reset[c][i])) {
                    w.rewind();
                    if (c == 0) {
                        used = 0;
                        skip = 0;
                    }
                }
                bool move = w.clocked.rose(clock[c][i]);
                if (!clock.connected()) {
                    move = !w.ready || w.tick >= sampleRate();
                    if (w.tick >= sampleRate()) w.tick -= sampleRate();
                    w.tick += rate.at(i, c);
                }
                if (move) {
                    if (w.ready) {
                        w.wheels.turn(turnX.at(i, c) + 90.0 * clamp(push[c][i], -1.0, 1.0),
                                      turnY.at(i, c), twist.at(i, c));
                    }
                    const double a = sin(twoPi * w.wheels.u);
                    const double b = sin(twoPi * w.wheels.v);
                    if (w.ready) {
                        w.size = hypot(a - w.targetX, b - w.targetY) / sqrt(8.0);
                        w.fromX = w.currentX;
                        w.fromY = w.currentY;
                        w.t = 0.0;
                    } else {
                        w.ready = true;
                        w.currentX = a;
                        w.currentY = b;
                    }
                    w.targetX = a;
                    w.targetY = b;
                }
                if (w.t < 1.0) {
                    const double ms = glide.at(i, c);
                    w.t = ms > 0.0 ? min(1.0, w.t + 1000.0 / (sampleRate() * ms)) : 1.0;
                    const double f = w.t * w.t * (3.0 - 2.0 * w.t);
                    w.currentX = lerp(w.fromX, w.targetX, f);
                    w.currentY = lerp(w.fromY, w.targetY, f);
                }
                x[c][i] = w.currentX;
                y[c][i] = w.currentY;
                jump[c][i] = w.size;
                if (c == 0 && w.ready) {
                    if (skip == 0) {
                        tailX[next] = w.currentX;
                        tailY[next] = w.currentY;
                        next = (next + 1) % 64;
                        used = min(64, used + 1);
                        skip = max(1, roundToInt(sampleRate() / 48.0));
                    }
                    --skip;
                }
            }
        }
        head.set(next);
        filled.set(used);
        angleX.set(path[0].wheels.u);
        angleY.set(path[0].wheels.v);
    }

    void factoryPatches(Patches& p) {
        p.add("Six by Four").set(turnX, 60).set(turnY, 90).set(twist, 0).set(glide, 0);
        p.add("Cracked Ice").set(rate, 14).set(twist, 90).set(glide, 6).set(voices, 3);
        p.add("Slow Ink").set(rate, 0.72).set(twist, 29).set(glide, 1420);
    }

    void panel(Panel& p) {
        p.size(222, 398);
        p.display(8, 32, 206, 134);
        p.knob(rate, 37, 192);
        p.knob(glide, 111, 192);
        p.knob(voices, 185, 192);
        p.knob(turnX, 37, 258);
        p.knob(turnY, 111, 258);
        p.knob(twist, 185, 258);
        p.input(clock, 37, 316);
        p.input(reset, 111, 316);
        p.input(push, 185, 316);
        p.output(x, 37, 362);
        p.output(y, 111, 362);
        p.output(jump, 185, 362);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 206, 134, Theme::ground, Theme::recess);
        g.setStroke(Theme::line, 1);
        g.strokeRect(19, 41, 184, 116);
        g.strokeLine(19, 99, 203, 99);
        g.strokeLine(111, 41, 111, 157);
        Rotors preview;
        if (filled.get() > 0) {
            preview.u = angleX.get();
            preview.v = angleY.get();
        }
        // Plot possible destinations at the current knob settings, even
        // with the engine stopped. The brighter trail is the actual output.
        g.fillStyle(Theme::modulation);
        g.globalAlpha(0.48);
        for (int j = 0; j < 160; ++j) {
            preview.turn(turnX.value(), turnY.value(), twist.value());
            g.fillCircle(111 + 92 * sin(twoPi * preview.u), 99 - 58 * sin(twoPi * preview.v), 1.5);
        }
        const int last = (head.get() + 63) % 64;
        for (int j = filled.get() - 1; j > 0; --j) {
            const int u = (last + 64 - j) % 64;
            const int v = (u + 1) % 64;
            g.globalAlpha(1.0 - j / 64.0);
            g.setStroke(Theme::accent, 1.8);
            g.strokeLine(111 + 92 * tailX[u], 99 - 58 * tailY[u], 111 + 92 * tailX[v],
                         99 - 58 * tailY[v]);
        }
        g.globalAlpha(1);
        if (filled.get() > 0) {
            g.fillStyle(Theme::text);
            g.fillCircle(111 + 92 * tailX[last], 99 - 58 * tailY[last], 3.4);
        }
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct VectorPad : Module {
    static constexpr ModuleInfo info = {
        .name = "Vector Pad",
        .id = "com.suppleaudio.rack.vectorpad",
        .vendor = "Supple Audio",
        .description = "Play two controls with one touch and crossfade four voices at the corners.",
        .tags = {"controller", "xy", "vector", "crossfade"}};

    Param across =
        percent("Across", 0, -100, 100)
            .in("Position")
            .help("Left to right from -100% to 100%. Drag the pad or send a cable here.");
    Param up =
        percent("Up", 0, -100, 100)
            .in("Position")
            .help("Bottom to top from -100% to 100%. The pad edits both coordinates together.");
    Param glide =
        milliseconds("Glide", 0, 3000, 22)
            .in("Position")
            .help("Time in ms to cover 63% of the distance to the pointer or back to centre.");
    Param touch = toggle("Touch", false)
                      .in("Play")
                      .help("High during a drag. Turn on by hand to hold Gate open.");
    Param spring =
        toggle("Return", false)
            .in("Play")
            .help("When Gate closes, glide back to centre. Off keeps the last position.");
    Input press = gateIn("Press").help(
        "High acts like a touch on this channel. The pad touches all channels together.");
    Output x = cvOut("X").help("Smoothed left to right position from -1 to 1.");
    Output y = cvOut("Y").help("Smoothed bottom to top position from -1 to 1.");
    Output gate = gateOut("Gate").help(
        "High while touching or receiving Press. Try the Record input of Gesture Tape.");
    Output radius =
        unipolarOut("Radius").help("Distance from centre, zero there and one in any corner.");
    Output a =
        unipolarOut("A").help("Top left weight. A through D add to one for a four-way fade.");
    Output b = unipolarOut("B").help("Top right weight from zero to one.");
    Output c = unipolarOut("C").help("Bottom right weight from zero to one.");
    Output d = unipolarOut("D").help("Bottom left weight from zero to one.");

    struct Position {
        Trigger contact;
        bool ready = false;
        double east = 0.0;
        double north = 0.0;
    };
    Array<Position, 16> pads;

    SharedArray<double, 36> trailX;
    SharedArray<double, 36> trailY;
    Shared<int> tail;
    Shared<int> length;
    Shared<bool> pressed;
    int next = 0;
    int size = 0;
    int untilPoint = 0;

    void process(int frames) {
        for (int lane = 0; lane < channels(); ++lane) {
            Position& pos = pads[lane];
            for (int i = 0; i < frames; ++i) {
                pos.contact.rose(press[lane][i]);
                const bool down = touch.on() || pos.contact.high();
                const bool home = spring.on() && !down;
                const double ms = glide.at(i, lane);
                const double speed =
                    pos.ready && ms > 0.0 ? 1.0 - exp(-1000.0 / (ms * sampleRate())) : 1.0;
                pos.ready = true;
                pos.east += speed * ((home ? 0.0 : across.at(i, lane)) - pos.east);
                pos.north += speed * ((home ? 0.0 : up.at(i, lane)) - pos.north);

                const double right = 0.5 + 0.5 * pos.east;
                const double top = 0.5 + 0.5 * pos.north;
                a[lane][i] = (1.0 - right) * top;
                b[lane][i] = right * top;
                c[lane][i] = right * (1.0 - top);
                d[lane][i] = (1.0 - right) * (1.0 - top);
                x[lane][i] = pos.east;
                y[lane][i] = pos.north;
                gate[lane][i] = down ? 1.0 : 0.0;
                radius[lane][i] = sqrt(0.5 * (pos.east * pos.east + pos.north * pos.north));
                if (lane == 0) {
                    if (untilPoint == 0) {
                        trailX[next] = pos.east;
                        trailY[next] = pos.north;
                        next = (next + 1) % 36;
                        size = min(size + 1, 36);
                        untilPoint = max(1, roundToInt(sampleRate() / 60.0));
                    }
                    --untilPoint;
                }
            }
        }
        tail.set(next);
        length.set(size);
        pressed.set(gate[0][frames - 1] > 0.5);
    }

    void panel(Panel& p) {
        p.size(236, 444);
        p.display(8, 32, 220, 220);
        p.knob(across, 39, 278);
        p.knob(up, 118, 278);
        p.knob(glide, 197, 278);
        p.toggle(touch, 12, 320, 102, 22);
        p.toggle(spring, 122, 320, 102, 22);
        p.input(press, 24, 366);
        p.output(gate, 71, 366);
        p.output(x, 118, 366);
        p.output(y, 165, 366);
        p.output(radius, 212, 366);
        p.output(a, 47, 411);
        p.output(b, 94, 411);
        p.output(c, 142, 411);
        p.output(d, 189, 411);
    }

    void corner(Canvas& g, double px, double py, double weight, int k) {
        g.fillStyle(Theme::modulation);
        g.globalAlpha(0.18 + weight * 0.8);
        g.fillCircle(px, py, 9.0 + 6.0 * weight);
        g.globalAlpha(1);
        g.fillStyle(Theme::text);
        g.fillText(k == 0 ? "A" : k == 1 ? "B" : k == 2 ? "C" : "D", px, py);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 220, 220, Theme::ground, Theme::recess);
        const double px = 118.0 + 90.0 * across.value();
        const double py = 142.0 - 90.0 * up.value();
        const int head = (tail.get() + 35) % 36;
        const double right = 0.5 + 0.5 * (length.get() > 0 ? trailX[head] : across.value());
        const double top = 0.5 + 0.5 * (length.get() > 0 ? trailY[head] : up.value());
        g.setStroke(Theme::line, 1);
        g.strokeRect(28, 52, 180, 180);
        g.strokeLine(28, 142, 208, 142);
        g.strokeLine(118, 52, 118, 232);
        g.fillStyle(Theme::lineLit);
        for (int u = -3; u <= 3; ++u)
            for (int v = -3; v <= 3; ++v) g.fillCircle(118 + 22.5 * u, 142 + 22.5 * v, 1.0);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(10);
        corner(g, 28, 52, (1.0 - right) * top, 0);
        corner(g, 208, 52, right * top, 1);
        corner(g, 208, 232, right * (1.0 - top), 2);
        corner(g, 28, 232, (1.0 - right) * (1.0 - top), 3);
        g.setStroke(Theme::accent2, 1);
        g.strokeLine(px, 52, px, 232);
        g.strokeLine(28, py, 208, py);
        g.strokeCircle(px, py, 8);
        for (int j = length.get() - 1; j > 0; --j) {
            const int u = (head + 36 - j) % 36;
            const int v = (u + 1) % 36;
            const double ink = 1.0 - j / 36.0;
            g.globalAlpha(ink);
            g.setStroke(Theme::accent, 1.0 + 3.0 * ink);
            g.strokeLine(118 + 90 * trailX[u], 142 - 90 * trailY[u], 118 + 90 * trailX[v],
                         142 - 90 * trailY[v]);
        }
        g.globalAlpha(1);
        g.fillStyle(pressed.get() || touch.on() ? Theme::accent : Theme::text);
        g.fillCircle(28 + 180 * right, 232 - 180 * top, 4.5);
    }

    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press && p.over(8, 32, 220, 220)) {
            dragging = true;
            touch.edit(1);
        }
        if (!dragging) return;
        if (p.action() == PointerAction::Release) {
            touch.edit(0);
            dragging = false;
        } else if (p.action() == PointerAction::Press || p.action() == PointerAction::Drag) {
            across.editNormalized(clamp((p.x() - 28.0) / 180.0, 0.0, 1.0));
            up.editNormalized(clamp((232.0 - p.y()) / 180.0, 0.0, 1.0));
        }
    }
};

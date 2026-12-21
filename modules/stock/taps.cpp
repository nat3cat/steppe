// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Taps : Module {
    static constexpr ModuleInfo info = {
        .name = "Wall Taps",
        .id = "com.suppleaudio.rack.taps",
        .vendor = "Supple Audio",
        .description = "Drag a source around a room and patch the first reflection off each wall.",
        .tags = {"space", "delay", "reflections", "stereo"}};

    Param width = continuous("Width", 2, 24, 8, Unit::Meters)
                      .smoothed(60)
                      .in("Room")
                      .help("Room width in metres. The listener stays in the centre.");
    Param depth = continuous("Depth", 2, 24, 11, Unit::Meters)
                      .smoothed(60)
                      .in("Room")
                      .help("Distance between front and rear walls in metres.");
    Param tone = frequency("Tone", 300, 20000, 8200)
                     .smoothed(12)
                     .in("Room")
                     .help("Wall low pass in Hz, leaving the direct sound clear.");
    Param pan = percent("X", -28, -90, 90)
                    .smoothed(40)
                    .in("Position")
                    .help("Source position from the centre towards the right wall, negative left.");
    Param reach = percent("Y", 35, -90, 90)
                      .smoothed(40)
                      .in("Position")
                      .help("Source position towards the front wall, negative rear.");
    Param spacing = continuous("Mics", 0, 1, 0.26, Unit::Meters)
                        .smoothed(40)
                        .in("Position")
                        .help("Space in metres between the two receivers. Zero gives mono.");

    Input in = audioIn("In").help("One source, averaging all channels. Controls use channel 1.");
    Output outL =
        audioOut("Out L").help("Four reflections at the left mic, without the direct sound.");
    Output outR =
        audioOut("Out R").help("Four reflections at the right mic, without the direct sound.");
    Output direct =
        audioOut("Direct").help("Direct path to the centre, travelling at 343 metres per second.");
    Output left =
        audioOut("Left").help("Left wall alone at the centre. Feed these four taps to Scatter.");
    Output right = audioOut("Right").help("Right wall alone at the centre.");
    Output front = audioOut("Front").help("Front wall alone at the centre.");
    Output rear = audioOut("Rear").help("Rear wall alone at the centre.");

    DelayLine source;
    DelayLine walls;
    double filtered = 0.0;
    SharedArray<double, 4> offset;

    void prepare() {
        source.prepare(ceilToInt(sampleRate() * 0.046));
        walls.prepare(ceilToInt(sampleRate() * 0.111));
    }

    double receive(double x, double y) {
        double d = sqrt(x * x + y * y);
        return walls.read(d * sampleRate() / 343.0) * (6.0 / (6.0 + d));
    }

    void process(int frames) {
        outL.setChannels(1);
        outR.setChannels(1);
        direct.setChannels(1);
        left.setChannels(1);
        right.setChannels(1);
        front.setChannels(1);
        rear.setChannels(1);
        int n = max(1, in.channels());
        for (int i = 0; i < frames; ++i) {
            double sum = 0.0;
            for (int c = 0; c < n; ++c) sum += in[c][i];
            double dry = sum / n;
            source.push(dry);
            filtered += (dry - filtered) * (1.0 - exp(-twoPi * tone.at(i, 0) / sampleRate()));
            walls.push(filtered);

            double w = width.at(i, 0);
            double d = depth.at(i, 0);
            double x = 0.5 * w * pan.at(i, 0);
            double y = 0.5 * d * reach.at(i, 0);
            double ear = spacing.at(i, 0) * 0.5;
            double directDistance = sqrt(x * x + y * y);
            direct[0][i] =
                source.read(directDistance * sampleRate() / 343.0) * (6.0 / (6.0 + directDistance));

            // Mirror the source through each wall. The straight line from
            // that image to a mic has the length of the reflected path.
            double l = 0.0;
            double r = 0.0;
            for (int j = 0; j < 4; ++j) {
                double a = j == 0 ? -w - x : (j == 1 ? w - x : x);
                double b = j == 2 ? d - y : (j == 3 ? -d - y : y);
                double tap = receive(a, b);
                if (j == 0) left[0][i] = tap;
                if (j == 1) right[0][i] = tap;
                if (j == 2) front[0][i] = tap;
                if (j == 3) rear[0][i] = tap;
                l += receive(a + ear, b);
                r += receive(a - ear, b);
            }
            outL[0][i] = 0.25 * l;
            outR[0][i] = 0.25 * r;
        }
        offset[0] = width.at(frames - 1, 0) - width.value();
        offset[1] = depth.at(frames - 1, 0) - depth.value();
        offset[2] = pan.at(frames - 1, 0) - pan.value();
        offset[3] = reach.at(frames - 1, 0) - reach.value();
    }

    void panel(Panel& p) {
        p.size(248, 386);
        p.display(10, 34, 228, 116);
        p.knob(width, 44, 180);
        p.knob(depth, 124, 180);
        p.knob(tone, 204, 180);
        p.knob(pan, 44, 246);
        p.knob(reach, 124, 246);
        p.knob(spacing, 204, 246);
        p.input(in, 34, 304);
        p.output(outL, 94, 304);
        p.output(outR, 154, 304);
        p.output(direct, 214, 304);
        p.output(left, 34, 349);
        p.output(right, 94, 349);
        p.output(front, 154, 349);
        p.output(rear, 214, 349);
    }

    void draw(Canvas& g) {
        double w = clamp(width.value() + offset[0], 2.0, 24.0);
        double d = clamp(depth.value() + offset[1], 2.0, 24.0);
        double x = 0.5 * w * clamp(pan.value() + offset[2], -0.9, 0.9);
        double y = 0.5 * d * clamp(reach.value() + offset[3], -0.9, 0.9);
        double scale = min(128.0 / w, 94.0 / d);
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 228, 116, 6);
        g.setStroke(Theme::textFaint, 1.0);
        g.strokeRect(84 - w * scale * 0.5, 92 - d * scale * 0.5, w * scale, d * scale);
        g.monoFont(10);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        g.fillText("ms", 229, 49);
        g.fillText("L", 177, 68);
        g.fillText("R", 177, 88);
        g.fillText("F", 177, 108);
        g.fillText("B", 177, 128);
        for (int j = 0; j < 4; ++j) {
            double a = j == 0 ? -w - x : (j == 1 ? w - x : x);
            double b = j == 2 ? d - y : (j == 3 ? -d - y : y);
            double f = j < 2 ? w * 0.5 / abs(a) : d * 0.5 / abs(b);
            double bx = 84 + f * a * scale;
            double by = 92 - f * b * scale;
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(84, 92, bx, by);
            g.strokeLine(84 + x * scale, 92 - y * scale, bx, by);
            g.fillStyle(j < 2 ? Theme::accent : Theme::accent2);
            g.fillCircle(bx, by, 2);
            g.fillText(format("%.1f", sqrt(a * a + b * b) * 1000.0 / 343.0), 229, 68 + 20 * j);
        }
        g.fillStyle(Theme::text);
        g.fillCircle(84, 92, 2.5);
        g.fillStyle(Theme::accent);
        g.fillCircle(84 + x * scale, 92 - y * scale, 4);
        g.setStroke(Theme::text, 1);
        g.strokeCircle(84 + x * scale, 92 - y * scale, 5.5);
    }

    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) dragging = p.over(10, 34, 147, 116);
        if (p.action() == PointerAction::Release) dragging = false;
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            double scale = min(128.0 / width.value(), 94.0 / depth.value());
            pan.edit(200.0 * (p.x() - 84.0) / (width.value() * scale));
            reach.edit(200.0 * (92.0 - p.y()) / (depth.value() * scale));
        }
    }

    void factoryPatches(Patches& p) {
        p.add("At the piano")
            .set(width, 4)
            .set(depth, 5.5)
            .set(pan, -62)
            .set(reach, 54)
            .set(tone, 5100);
        p.add("Far corner")
            .set(width, 16)
            .set(depth, 21)
            .set(pan, 78)
            .set(reach, 70)
            .set(spacing, 0.74);
        p.add("Stone passage")
            .set(width, 2.7)
            .set(depth, 18)
            .set(pan, 0)
            .set(reach, 28)
            .set(tone, 14200);
    }
};

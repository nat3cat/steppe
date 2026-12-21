// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Positive distance beyond a threshold with a quadratic knee. Reflect
// the distance for the expander so its slope changes below the floor.
double bend(double distance, double width) {
    const double x = distance + 0.5 * width;
    if (x <= 0.0) return 0.0;
    if (x >= width) return distance;
    return x * x / (2.0 * width);
}

struct Dynamics : Module {
    static constexpr ModuleInfo info = {
        .name = "Gain Map",
        .id = "com.suppleaudio.rack.dynamics",
        .vendor = "Supple Audio",
        .description =
            "Turn a follower envelope into compressor and expander gains for a linear VCA.",
        .tags = {"dynamics", "compressor", "expander", "sidechain"}};

    Param threshold =
        decibels("Thresh", -90, 0, -18)
            .smoothed(5)
            .in("Compressor")
            .help("Compress above this input level in dBFS. Drag its marker on the graph.");
    Param slope = ratio("Ratio", 1, 32, 4)
                      .withKey("ratio")
                      .smoothed(5)
                      .in("Compressor")
                      .help("At 4 to 1, each 4 dB over threshold adds 1 dB to the result.");
    Param opening =
        decibels("Floor", -90, 0, -54)
            .withKey("floor")
            .smoothed(5)
            .in("Expander")
            .help("Expand below this input level in dBFS. Drag its marker on the graph.");
    Param expandRatio =
        ratio("Slope", 1, 16, 2)
            .smoothed(5)
            .in("Expander")
            .help("Each dB below Floor falls this many dB. Set to 1 for no expansion.");
    Param knee = decibels("Knee", 0, 24, 6)
                     .smoothed(5)
                     .in("Curve")
                     .help("Total width in dB of each transition. Zero gives sharp corners.");
    Param range = decibels("Range", 0, 90, 36)
                      .smoothed(5)
                      .in("Curve")
                      .help("Most attenuation in dB from each stage. Zero bypasses both.");

    Input level = unipolarIn("Level").help("Linear envelope from a follower. 1 is 0 dBFS.");
    Output compress = unipolarOut("Comp").help("Compressor gain from 0 to 1 for a linear VCA.");
    Output expand = unipolarOut("Expand").help("Expander gain from 0 to 1 for a linear VCA.");
    Output gain =
        unipolarOut("Gain").help("Comp times Expand, with no attack or release of its own.");
    Output mapped = unipolarOut("Mapped").help("Level times Gain, the reshaped linear envelope.");

    Shared<double> lastIn, lastOut;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double raw = level[c][i];
                const double x = isFinite(raw) ? max(0.0, raw) : 0.0;
                if (c == 0 && i == frames - 1) lastIn.set(x);
                const double db = gainToDb(x);
                const double width = knee.at(i, c), limit = range.at(i, c);
                const double over = bend(db - threshold.at(i, c), width);
                const double under = bend(opening.at(i, c) - db, width);
                const double top = min(limit, over * (1.0 - 1.0 / slope.at(i, c)));
                const double bottom = min(limit, under * (expandRatio.at(i, c) - 1.0));
                const double a = dbToGain(-top), b = dbToGain(-bottom);
                compress[c][i] = a;
                expand[c][i] = b;
                gain[c][i] = a * b;
                mapped[c][i] = x * (a * b);
            }
        lastOut.set(mapped[0][frames - 1]);
    }

    void factoryPatches(Patches& p) {
        p.add("Gentle squeeze").set(slope, 2).set(expandRatio, 1).set(knee, 12);
        p.add("Close the room").set(slope, 1).set(opening, -38).set(expandRatio, 8).set(range, 60);
        p.add("Duck six dB").set(threshold, -30).set(slope, 8).set(expandRatio, 1).set(range, 6);
    }

    void panel(Panel& p) {
        p.size(232, 354);
        p.display(8, 32, 216, 126);
        p.knob(threshold, 40, 186);
        p.knob(slope, 116, 186);
        p.knob(knee, 192, 186);
        p.knob(opening, 40, 252);
        p.knob(expandRatio, 116, 252);
        p.knob(range, 192, 252);
        p.input(level, 24, 318);
        p.output(compress, 70, 318);
        p.output(expand, 116, 318);
        p.output(gain, 162, 318);
        p.output(mapped, 208, 318);
    }

    double xAt(double db) { return 212.0 + 192.0 * clamp(db / 90.0, -1.0, 0.0); }
    double yAt(double db) { return 44.0 - 92.0 * clamp(db / 90.0, -1.0, 0.0); }
    double curveDb(double db) {
        const double hi = bend(db - threshold.value(), knee.value());
        const double lo = bend(opening.value() - db, knee.value());
        return db - min(range.value(), hi * (1.0 - 1.0 / slope.value())) -
               min(range.value(), lo * (expandRatio.value() - 1.0));
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 216, 126, Theme::ground, Theme::recess);
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        g.setStroke(Theme::line, 1);
        for (int d = -90; d <= 0; d += 30) {
            g.strokeLine(xAt(d), 44, xAt(d), 136);
            g.strokeLine(20, yAt(d), 212, yAt(d));
            g.fillText(format("%d", d), xAt(d), 147);
        }
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(20, 136, 212, 44);
        g.strokeLine(xAt(threshold.value()), 44, xAt(threshold.value()), 136);
        g.strokeLine(xAt(opening.value()), 44, xAt(opening.value()), 136);
        g.beginPath();
        g.moveTo(20, 136);
        for (int j = 1; j <= 120; ++j) {
            const double db = -90.0 + 0.75 * j;
            g.lineTo(xAt(db), yAt(curveDb(db)));
        }
        g.setStroke(Theme::accent, 2);
        g.stroke();
        g.fillStyle(Theme::accent);
        g.fillCircle(xAt(threshold.value()), yAt(curveDb(threshold.value())), 4);
        g.fillStyle(Theme::accent2);
        g.fillCircle(xAt(opening.value()), yAt(curveDb(opening.value())), 4);
        if (lastIn.get() > 0.0) {
            g.fillStyle(Theme::text);
            g.fillCircle(xAt(gainToDb(lastIn.get())), yAt(gainToDb(lastOut.get())), 3);
        }
    }

    int handle = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) handle = 0;
        if (p.action() == PointerAction::Press && p.over(8, 32, 216, 126)) {
            const double a = abs(p.x() - xAt(threshold.value()));
            const double b = abs(p.x() - xAt(opening.value()));
            handle = a < b ? 1 : 2;
            if (p.doubleClick()) {
                if (handle == 1) threshold.reset();
                if (handle == 2) opening.reset();
                handle = 0;
            }
        }
        if (handle != 0 &&
            (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            const double db = clamp((p.x() - 212.0) * 90.0 / 192.0, -90.0, 0.0);
            if (handle == 1) threshold.edit(db);
            if (handle == 2) opening.edit(db);
        }
    }
};

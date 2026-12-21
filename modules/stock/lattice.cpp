// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct RatioLattice : Module {
    static constexpr ModuleInfo info = {
        .name = "Ratio Lattice",
        .id = "com.suppleaudio.rack.lattice",
        .vendor = "Supple Audio",
        .description =
            "Play three neighbouring points on a grid of pure ratios and temper them by ear.",
        .tags = {"pitch", "ratio", "just", "microtonal"}};

    Param column = integer("Across", -3, 3, 0)
                       .in("Position")
                       .help("Move by powers of X. Drag the grid to play both axes at once.");
    Param row = integer("Up", -2, 2, 0)
                    .in("Position")
                    .help("Move by powers of Y. Negative steps divide instead of multiplying.");
    Param shape = choice("Shape", {"Upper", "Lower", "Open"}, 0)
                      .in("Position")
                      .help(
                          "Above the starting note play Y and X, X divided by Y and X, or the "
                          "inverse of X and X. Neighbours fold within one octave.");
    Param range = choice("Range", {"Above", "Nearest", "Wide"}, 1)
                      .in("Position")
                      .help(
                          "Place the starting point within one octave above In, within half an "
                          "octave either way or at its full distance.");
    Param temper = percent("Temper", 0)
                       .in("Tuning")
                       .help(
                           "At 0% keep both ratios exact. At 100% round each axis to the nearest "
                           "equal semitone.");
    Param xOver = integer("X over", 1, 16, 3)
                      .in("Tuning")
                      .help("Numerator of the horizontal frequency ratio.");
    Param xUnder =
        integer("X under", 1, 16, 2)
            .in("Tuning")
            .help("Denominator of the horizontal ratio. The default 3 over 2 is a perfect fifth.");
    Param yOver =
        integer("Y over", 1, 16, 5).in("Tuning").help("Numerator of the vertical frequency ratio.");
    Param yUnder =
        integer("Y under", 1, 16, 4)
            .in("Tuning")
            .help("Denominator of the vertical ratio. The default 5 over 4 is a pure major third.");

    Input in = pitchIn("In").help("Pitch at the centre of the grid. First channel, normally C4.");
    Input strike = gateIn("Strike").help(
        "Take the current position and harmony on a rise. Leave open to play the grid "
        "continuously.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Velocity for each of the three parts, normally 0.8.");
    Input flip = gateIn("Flip").help(
        "High exchanges the upper and lower triangles, major and minor with the starting ratios.");
    Output pitch = pitchOut("Pitch").help(
        "Three pitches. The first is the selected point, the second the colour tone, the third its "
        "X neighbour.");
    Output gate = gateOut("Gate").help(
        "Strike on all three parts, or 1 ms triggers when the point, shape or root key changes.");
    Output velocity =
        unipolarOut("Vel").help("Each part's Touch at attack, or live without Strike.");
    Output tonic = pitchOut("Tonic").help(
        "The selected point alone, to play a line or steer another instrument.");

    struct Axis {
        int over = 0;
        int under = 0;
        double distance = 0.0;
        double tune(int a, int b, double blend) {
            if (a != over || b != under) {
                distance = log2(a * 1.0 / b);
                over = a;
                under = b;
            }
            return lerp(distance, round(12.0 * distance) / 12.0, blend);
        }
    };
    Axis horizontal;
    Axis vertical;
    Trigger key;
    Trigger reverse;
    Pulse onset;
    Array<double, 3> tones;
    Array<double, 3> levels;
    bool ready = false;
    int prior = 0;
    int rootKey = 0;
    Shared<int> livePoint;
    Shared<int> liveShape;
    Shared<double> liveOrigin;

    double octave(double x) { return x - floor(x + 1.0e-10); }

    void process(int frames) {
        pitch.setChannels(3);
        gate.setChannels(3);
        velocity.setChannels(3);
        tonic.setChannels(1);
        const bool played = strike.connected();
        for (int i = 0; i < frames; ++i) {
            const bool attack = key.rose(strike[0][i]);
            reverse.rose(flip[0][i]);
            if (!ready || !played || attack) {
                const int x = roundToInt(column.at(i, 0));
                const int y = roundToInt(row.at(i, 0));
                const double amount = temper.at(i, 0);
                const double dx = horizontal.tune(roundToInt(xOver.at(i, 0)),
                                                  roundToInt(xUnder.at(i, 0)), amount);
                const double dy =
                    vertical.tune(roundToInt(yOver.at(i, 0)), roundToInt(yUnder.at(i, 0)), amount);
                const int span = roundToInt(range.at(i, 0));
                const int selected = roundToInt(shape.at(i, 0));
                const int form = selected < 2 && reverse.high() ? 1 - selected : selected;
                const double point = x * dx + y * dy;
                const double base =
                    span == 2 ? point : (span == 1 ? octave(point + 0.5) - 0.5 : octave(point));
                tones[0] = in[0][i] + base;
                tones[1] = tones[0] + octave(form == 0 ? dy : (form == 1 ? dx - dy : -dx));
                tones[2] = tones[0] + octave(dx);
                const int cell = (y + 2) * 7 + x + 3;
                const int id = cell + form * 35;
                const int note = roundToInt(12.0 * tones[0]);
                if (!played && (!ready || prior != id || rootKey != note)) onset.fire();
                for (int c = 0; c < 3; ++c) levels[c] = clamp(touch[c][i], 0.0, 1.0);
                prior = id;
                rootKey = note;
                ready = true;
                livePoint.set(cell + 1);
                liveShape.set(form);
                liveOrigin.set(in[0][i]);
            }
            const double trigger = onset.next();
            const double high = played ? (key.high() ? 1.0 : 0.0) : trigger;
            for (int c = 0; c < 3; ++c) {
                pitch[c][i] = tones[c];
                velocity[c][i] = levels[c];
                gate[c][i] = high;
            }
            tonic[0][i] = tones[0];
        }
    }

    void panel(Panel& p) {
        p.size(284, 432);
        p.display(8, 32, 268, 136);
        p.choice(shape, 10, 177, 126, 23);
        p.choice(range, 148, 177, 126, 23);
        p.knob(column, 48, 230);
        p.knob(row, 142, 230);
        p.knob(temper, 236, 230);
        p.knob(xOver, 37, 294);
        p.knob(xUnder, 107, 294);
        p.knob(yOver, 177, 294);
        p.knob(yUnder, 247, 294);
        p.input(in, 37, 348);
        p.input(strike, 107, 348);
        p.input(touch, 177, 348);
        p.input(flip, 247, 348);
        p.output(pitch, 37, 398);
        p.output(gate, 107, 398);
        p.output(velocity, 177, 398);
        p.output(tonic, 247, 398);
    }

    void draw(Canvas& g) {
        Array<const char*, 12> names;
        names[0] = "C";
        names[1] = "Db";
        names[2] = "D";
        names[3] = "Eb";
        names[4] = "E";
        names[5] = "F";
        names[6] = "Gb";
        names[7] = "G";
        names[8] = "Ab";
        names[9] = "A";
        names[10] = "Bb";
        names[11] = "B";
        const int col = column.index();
        const int level = row.index();
        const int form = livePoint.get() > 0 ? liveShape.get() : shape.index();
        const double a = log2(xOver.value() / xUnder.value()) * 12.0;
        const double b = log2(yOver.value() / yUnder.value()) * 12.0;
        const double dx = lerp(a, round(a), temper.value());
        const double dy = lerp(b, round(b), temper.value());
        g.shadedWell(8, 32, 268, 136, Theme::ground, Theme::recess);
        g.monoFont(10);
        g.align(TextAlign::Center, TextBaseline::Middle);
        for (int y = -2; y <= 2; ++y) {
            for (int x = -3; x <= 3; ++x) {
                const double px = 142.0 + 36.0 * x;
                const double py = 90.0 - 21.0 * y;
                const int note = wrap(roundToInt(liveOrigin.get() * 12.0 + x * dx + y * dy), 12);
                const bool mainPoint = x == col && y == level;
                const bool colour = form == 0 ? (x == col && y == level + 1)
                                              : (form == 1 ? (x == col + 1 && y == level - 1)
                                                           : (x == col - 1 && y == level));
                const bool nearby = colour || (x == col + 1 && y == level);
                g.fillStyle(mainPoint ? Theme::accent
                                      : (nearby ? Theme::modulation : Theme::raised));
                g.fillRoundRect(px - 16, py - 8.5, 32, 17, 3);
                g.fillStyle(mainPoint || nearby ? Theme::ground : Theme::text);
                g.fillText(names[note], px, py);
                if (livePoint.get() == 1 + (y + 2) * 7 + x + 3) {
                    g.setStroke(Theme::accent2, 1.5);
                    g.strokeRoundRect(px - 16, py - 8.5, 32, 17, 3);
                }
            }
        }
        g.fillStyle(Theme::textMuted);
        g.fillText(format("X %.1f ct", dx * 100.0), 73, 154);
        g.fillText(format("Y %.1f ct", dy * 100.0), 210, 154);
    }
    void pointer(const Pointer& p) {
        if ((p.action() == PointerAction::Press || p.action() == PointerAction::Drag) &&
            p.over(16, 38, 252, 105)) {
            column.edit(round((p.x() - 142.0) / 36.0));
            row.edit(round((90.0 - p.y()) / 21.0));
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Lower triangle").set(shape, 1);
        p.add("Seven limit").set(yOver, 7).set(yUnder, 4).set(row, 1);
        p.add("Temper halfway").set(column, -1).set(row, 1).set(temper, 50);
        p.add("Open fourths").set(shape, 2).set(column, 1);
    }
};

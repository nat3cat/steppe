// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Join the straight path to a flat rail with a quadratic. The derivative
// falls from one to zero across the knee. A zero width is an exact clip.
struct Contact {
    double amount = 0.0;
    double slope = 1.0;
    void press(double x, double limit, double bend) {
        const double radius = limit * bend;
        if (x >= limit + radius) {
            amount = x - limit;
            slope = 0.0;
        } else if (x > limit - radius) {
            const double travel = x - (limit - radius);
            const double fraction = travel / (2.0 * radius);
            amount = 0.5 * travel * fraction;
            slope = 1.0 - fraction;
        } else {
            amount = 0.0;
            slope = 1.0;
        }
    }
};

struct Clipper : Module {
    static constexpr ModuleInfo info = {
        .name = "Rail Clipper",
        .id = "com.suppleaudio.rack.clipper",
        .vendor = "Supple Audio",
        .description =
            "Set hard or soft clipping for each polarity and process just the discarded peaks.",
        .tags = {"shaper", "clipper", "distortion", "saturation"}};

    Param top = continuous("Top", 0, 2, 0.75)
                    .smoothed(5)
                    .in("Positive")
                    .help("Upper voltage above Ref. Drag above the centre line to move this rail.");
    Param positive = percent("Knee +", 25)
                         .smoothed(5)
                         .in("Positive")
                         .help(
                             "Width on each side of the upper rail, as a percentage of its height. "
                             "Zero hard clips.");
    Param bottom =
        continuous("Bottom", -2, 0, -0.75)
            .smoothed(5)
            .in("Negative")
            .help("Lower voltage relative to Ref. Drag below the centre line to move this rail.");
    Param negative =
        percent("Knee -", 25)
            .smoothed(5)
            .in("Negative")
            .help("Lower bend. At 100% it begins at Ref and reaches the limit at twice the depth.");

    Input in =
        audioIn("In").help("Audio or CV. This stage is memoryless and works inside a 4x bus.");
    Input reference = audioIn("Ref").help(
        "Move both limits around another signal, normally zero. Try a low-passed copy of In.");
    Input rail = unipolarIn("Rail").normal(1).help(
        "Scale both distances from Ref. At zero Out follows Ref. Try a Power Supply.");
    Output out = audioOut("Out").help(
        "The signal between the two limits, unaltered before either knee begins.");
    Output peaks = audioOut("Peaks").help(
        "Signed peaks removed from In. Add to Out for the original or send to an effect.");
    Output slope = unipolarOut("Slope").help(
        "Local slope, from one in the clean region to zero at a flat rail.");
    Output above = gateOut("Above").help("High while the upper knee is removing peaks.");
    Output below = gateOut("Below").help("High while the lower knee is removing peaks.");

    Shared<double> point;
    Shared<double> sag;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            for (int i = 0; i < frames; ++i) {
                const double source = in[c][i];
                const double delta = source - reference[c][i];
                const double span = clamp(rail[c][i], 0.0, 1.0);
                const bool up = delta >= 0.0;
                const double limit = (up ? top.at(i, c) : -bottom.at(i, c)) * span;
                Contact hit;
                hit.press(abs(delta), limit, up ? positive.at(i, c) : negative.at(i, c));
                const double removed = up ? hit.amount : -hit.amount;
                out[c][i] = source - removed;
                peaks[c][i] = removed;
                slope[c][i] = hit.slope;
                above[c][i] = removed > 0.0 ? 1.0 : 0.0;
                below[c][i] = removed < 0.0 ? 1.0 : 0.0;
            }
        }
        point.set(in[0][frames - 1] - reference[0][frames - 1]);
        sag.set(1.0 - clamp(rail[0][frames - 1], 0.0, 1.0));
    }

    void factoryPatches(Patches& p) {
        p.add("Square corners").set(top, 0.5).set(bottom, -0.5).set(positive, 0).set(negative, 0);
        p.add("One soft shoulder")
            .set(top, 0.4)
            .set(positive, 100)
            .set(bottom, -2)
            .set(negative, 0);
        p.add("Positive half").set(top, 2).set(bottom, 0).set(positive, 0);
        p.add("Pick off transients")
            .set(top, 0.25)
            .set(bottom, -0.25)
            .set(positive, 75)
            .set(negative, 75);
    }

    void panel(Panel& p) {
        p.size(242, 326);
        p.display(8, 32, 226, 113);
        p.knob(bottom, 34, 173);
        p.knob(negative, 92, 173);
        p.knob(positive, 150, 173);
        p.knob(top, 208, 173);
        p.input(in, 42, 231);
        p.input(reference, 121, 231);
        p.input(rail, 200, 231);
        p.output(out, 28, 284);
        p.output(peaks, 74, 284);
        p.output(slope, 121, 284);
        p.output(above, 168, 284);
        p.output(below, 214, 284);
    }

    double curve(double x, double span) {
        const bool up = x >= 0.0;
        Contact hit;
        hit.press(abs(x), span * (up ? top.value() : -bottom.value()),
                  up ? positive.value() : negative.value());
        return x - (up ? hit.amount : -hit.amount);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 226, 113, 4);
        for (int j = -2; j <= 2; ++j) {
            g.setStroke(j == 0 ? Theme::lineLit : Theme::line, 1);
            g.strokeLine(17, 88 + 23 * j, 225, 88 + 23 * j);
            g.strokeLine(121 + 52 * j, 42, 121 + 52 * j, 134);
        }
        g.setStroke(Theme::textFaint, 1);
        g.strokeLine(17, 134, 225, 42);
        for (int j = 0; j < 2; ++j) {
            const double y = 88.0 - 23.0 * (j == 0 ? bottom.value() : top.value());
            g.setStroke(Theme::modulation, 1);
            g.strokeLine(j == 0 ? 17 : 121, y, j == 0 ? 121 : 225, y);
            g.fillStyle(Theme::modulation);
            g.fillCircle(j == 0 ? 17 : 225, y, 3);
        }
        const double span = 1.0 - sag.get();
        g.setStroke(Theme::accent, 2);
        g.beginPath();
        g.moveTo(17, 88 - 23 * curve(-2, span));
        for (int j = -51; j <= 52; ++j) g.lineTo(121 + 2 * j, 88 - 23 * curve(j / 26.0, span));
        g.stroke();
        const double x = clamp(point.get(), -2.0, 2.0);
        g.fillStyle(Theme::text);
        g.fillCircle(121 + 52 * x, 88 - 23 * curve(x, span), 3);
    }

    bool upper = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) upper = p.y() <= 88;
        if (p.action() == PointerAction::Press || p.action() == PointerAction::Drag) {
            const double y = (88.0 - p.y()) / 23.0;
            if (upper)
                top.edit(p.doubleClick() ? 0.75 : clamp(y, 0.0, 2.0));
            else
                bottom.edit(p.doubleClick() ? -0.75 : clamp(y, -2.0, 0.0));
        }
    }
};

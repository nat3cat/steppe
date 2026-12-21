// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

// A lane occupies a unit interval. Measure the overlap with a sliding
// window so a single-band scan also crossfades on fractional positions.
double overlap(int lane, double position, double width) {
    const double first = position * (16.0 - width);
    return clamp(min(first + width - lane, lane + 1.0 - first), 0.0, 1.0);
}

struct Resonance {
    double priorLoss = 0.0;
    double u = 0.0, v = 0.0, meter = 0.0;
    double run(double x, double g, double k) {
        // Widening the band increases its output multiplier. Rescale
        // the ringing state about the DC equilibrium (0, x) so a sudden
        // Q drop cannot turn stored resonance into a much louder pulse.
        if (priorLoss > 0.0 && k > priorLoss) {
            const double scale = priorLoss / k;
            u *= scale;
            v = x + (v - x) * scale;
        }
        priorLoss = k;
        const double y = (u + g * (x - v)) / (1.0 + g * (g + k));
        u = 2.0 * y - u;
        v += 2.0 * g * y;
        return k * y;
    }
};

struct BandBank : Module {
    static constexpr ModuleInfo info = {
        .name = "Band Scanner",
        .id = "com.suppleaudio.rack.bandbank",
        .vendor = "Supple Audio",
        .description = "Scan a row of 16 tuned filters and patch each band on a polyphonic cable.",
        .tags = {"filter", "filterbank", "vocoder", "resonance"}};

    Param base = frequency("Base", 16, 8000, 100)
                     .smoothed(8)
                     .help("First center in Hz. Set to 261.63 with Step zero to follow a chord.");
    Param step = semitones("Step", -12, 12, 5)
                     .smoothed(8)
                     .help("Semitones between adjacent bands. Negative steps descend.");
    Param q = continuous("Q", 0.3, 48, 3.4)
                  .curved(Curve::Log)
                  .smoothed(8)
                  .help("Higher Q isolates narrower bands with more ringing.");
    Param scan = percent("Scan", 45)
                     .smoothed(8)
                     .help("Slide the window across the bank. Drag sideways on the display.");
    Param width = continuous("Width", 1, 16, 5)
                      .smoothed(8)
                      .help("Number of bands in the mix. Drag up on the display to widen it.");

    Input in = audioIn("In").help("Mono feeds all 16 bands. Poly feeds one voice per band.");
    Input pitch = pitchIn("Pitch").help("Octave shifts per band. A mono pitch moves every band.");
    Output bands = audioOut("Bands").help(
        "One band on each of 16 channels before the window. Patch to a follower for a vocoder.");
    Output weight = unipolarOut("Window").help("The 16 window levels for a parallel VCA bank.");
    Output tuned = pitchOut("Tuned").help("The 16 requested center pitches in octaves from C4.");
    Output mix = audioOut("Mix").help(
        "Mono sum of selected bands, scaled by the square root of their count.");

    Array<Resonance, 16> filters;
    SharedArray<double, 16> meters;

    void process(int frames) {
        const double sr = sampleRate();
        const double decay = exp(-1.0 / (0.085 * sr));
        bands.setChannels(16);
        weight.setChannels(16);
        tuned.setChannels(16);
        mix.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            double sum = 0.0, count = 0.0;
            for (int c = 0; c < 16; ++c) {
                Resonance& v = filters[c];
                const double oct =
                    clamp(step.at(i, c) * c / 12.0 + finiteSample(pitch[c][i]), -20.0, 20.0);
                const double root = base.at(i, c);
                const double hz = root * exp2(oct);
                // Fade bands beyond the useful range instead of piling
                // many identical peaks at the last available frequency.
                const double audible =
                    clamp((0.48 - hz / sr) / 0.06, 0.0, 1.0) * clamp((hz - 4.0) / 4.0, 0.0, 1.0);
                const double g = tan(pi * clamp(hz / sr, 4.0 / sr, 0.48));
                const double y = audible * v.run(finiteSample(in[c][i]), g, 1.0 / q.at(i, c));
                const double w = overlap(c, scan.at(i, c), width.at(i, c));
                v.meter = max(abs(y), v.meter * decay);
                bands[c][i] = y;
                weight[c][i] = w;
                tuned[c][i] = log2(root / 261.6255653005986) + oct;
                sum += w * y;
                count += w;
            }
            mix[0][i] = sum / sqrt(max(1.0, count));
        }
        for (int j = 0; j < 16; ++j) meters[j] = filters[j].meter;
    }

    void factoryPatches(Patches& p) {
        p.add("Speech bands").set(base, 120).set(step, 5).set(width, 16);
        p.add("Chromatic sweep").set(base, 440).set(step, 1).set(q, 24).set(width, 1);
        p.add("Fifths").set(base, 65.4064).set(step, 7).set(q, 13).set(scan, 20).set(width, 4);
    }

    void panel(Panel& p) {
        p.size(260, 252);
        p.display(8, 32, 244, 90);
        p.knob(base, 30, 150);
        p.knob(step, 80, 150);
        p.knob(q, 130, 150);
        p.knob(scan, 180, 150);
        p.knob(width, 230, 150);
        p.input(in, 22, 216);
        p.input(pitch, 62, 216);
        p.output(bands, 112, 216);
        p.output(weight, 154, 216);
        p.output(tuned, 196, 216);
        p.output(mix, 238, 216);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 244, 90, Theme::ground, Theme::recess);
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        for (int j = 0; j < 16; ++j) {
            const double x = 25.0 + 14.0 * j;
            const double selected = overlap(j, scan.value(), width.value());
            const double h = 48.0 * clamp(1.0 + gainToDb(meters[j]) / 54.0, 0.0, 1.0);
            g.fillStyle(Theme::line);
            g.fillRoundRect(x - 4, 42, 8, 48, 2);
            if (h > 0.0) {
                g.fillStyle(selected > 0.0 ? Theme::accent : Theme::textMuted);
                g.fillRect(x - 4, 90 - h, 8, h);
            }
            g.fillStyle(Theme::accent2);
            g.fillRect(x - 5, 101 - 8 * selected, 10, 8 * selected);
            g.fillStyle(Theme::textMuted);
            if (j == 0 || j % 4 == 3) g.fillText(format("%d", j + 1), x, 111);
        }
    }

    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) dragging = false;
        if (p.action() == PointerAction::Press && p.over(8, 32, 244, 90)) {
            dragging = !p.doubleClick();
            if (!dragging) {
                scan.reset();
                width.reset();
            }
        }
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            if (p.action() == PointerAction::Drag)
                width.edit(clamp(width.value() - p.dy() / 5.0, 1.0, 16.0));
            const double w = width.value();
            if (w < 16.0)
                scan.editNormalized(
                    clamp(((p.x() - 18.0) / 14.0 - 0.5 * w) / (16.0 - w), 0.0, 1.0));
        }
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Analyzer : Module {
    static constexpr ModuleInfo info = {
        .name = "Spectrum Tap",
        .id = "com.suppleaudio.rack.analyzer",
        .vendor = "Supple Audio",
        .description = "Drag across the spectrum to extract a control signal from a band of sound.",
        .tags = {"analysis", "spectral", "fft", "meter"}};

    Param center =
        frequency("Center", 20, 20000, 1000)
            .smoothed(5)
            .help("Middle of the listening band in Hz. Drag horizontally on the spectrum.");
    Param width = continuous("Octaves", 0.15, 10, 1)
                      .curved(Curve::Log)
                      .help(
                          "Full band width in octaves. Wheel over the plot to change it. The band "
                          "includes at least the closest bin.");
    Param threshold = decibels("Thresh", -90, 0, -30)
                          .help(
                              "Open Gate when the loudest bin in the band reaches this level. Drag "
                              "vertically to set it.");
    Param decay = milliseconds("Decay", 0, 3000, 400)
                      .help("Peak fall time in ms for a 60 dB drop in the graph and Band output.");
    Input in = audioIn("In").help(
        "Signal to inspect. Averages poly channels. The analysis takes about 43 ms at 48 kHz.");
    Output band = unipolarOut("Band").help(
        "Loudest magnitude in the selected region with Decay applied. A full-scale sine on a bin "
        "reads one.");
    Output gate = gateOut("Gate").help(
        "High while Band reaches Thresh. Feed a selective sidechain or trigger.");
    Output peak = pitchOut("Peak").help(
        "Frequency of the strongest partial in octaves from C4. Held when quiet.");
    Output centroid = pitchOut("Center").help(
        "Frequency weighted by spectral power in octaves from C4. Holds the last reading during "
        "silence.");
    Output share = unipolarOut("Share").help(
        "Fraction of total spectral power within the selected band before decay.");

    Stft transform;
    Buffer<int> column;
    SharedArray<double, 112> chart;
    Shared<double> measured;
    double amount = 0.0, note = 0.0, brightness = 0.0, fraction = 0.0;
    void prepare() {
        const double sr = sampleRate();
        const int n =
            sr <= 12000 ? 512
                        : (sr <= 24000 ? 1024 : (sr <= 48000 ? 2048 : (sr <= 96000 ? 4096 : 8192)));
        transform.prepareAnalysis(n, 4);
        column.resize(transform.bins());
        for (int k = 1; k < transform.bins(); ++k)
            column[k] = clamp(floorToInt(hzToX(transform.binHz(k), 20, 20000, 0, 112)), 0, 111);
    }
    void analyse(int i) {
        const double hz = center.at(i, 0);
        const double radius = exp2(width.at(i, 0) * 0.5);
        const double step = transform.binHz(1);
        const double ms = decay.at(i, 0);
        const double fall =
            ms <= 0 ? 0.0 : exp(-6907.755278982137 * transform.hop() / (ms * sampleRate()));
        for (int k = 0; k < 112; ++k) chart[k] *= fall;
        const int closest = max(1, roundToInt(hz / step));
        double total = 0.0, sum = 0.0, partial = 0.0, highest = 0.0;
        int best = 0;
        amount *= fall;
        for (int k = 1; k < transform.bins(); ++k) {
            const double f = transform.binHz(k);
            const double a = transform.magnitude(k);
            const double power = a * a;
            total += power;
            sum += power * f;
            if (f <= 20000) chart[column[k]] = max(chart[column[k]], a);
            if (a > highest) {
                best = k;
                highest = a;
            }
            if (k == closest || (f >= hz / radius && f <= hz * radius)) {
                partial += power;
                amount = max(amount, a);
            }
        }
        fraction = total <= 1e-14 ? 0.0 : partial / total;
        if (highest > 1e-7) {
            double bin = best;
            if (best > 1 && best + 1 < transform.bins()) {
                const double left = gainToDb(transform.magnitude(best - 1));
                const double right = gainToDb(transform.magnitude(best + 1));
                bin +=
                    clamp(0.5 * (right - left) / max(0.0001, 2 * gainToDb(highest) - left - right),
                          -0.5, 0.5);
            }
            note = (ftom(bin * step) - 60.0) / 12.0;
            brightness = (ftom(sum / total) - 60.0) / 12.0;
            measured.set(bin * step);
        } else
            measured.set(0.0);
    }
    void process(int frames) {
        band.setChannels(1);
        gate.setChannels(1);
        peak.setChannels(1);
        centroid.setChannels(1);
        share.setChannels(1);
        const int count = max(1, in.channels());
        for (int i = 0; i < frames; ++i) {
            double x = 0;
            for (int c = 0; c < count; ++c) x += in[c][i];
            if (transform.push(x / count)) analyse(i);
            band[0][i] = amount;
            gate[0][i] = amount >= dbToGain(threshold.at(i, 0)) ? 1.0 : 0.0;
            peak[0][i] = note;
            centroid[0][i] = brightness;
            share[0][i] = fraction;
        }
    }
    void panel(Panel& p) {
        p.size(254, 270);
        p.display(8, 32, 238, 114);
        p.knob(center, 34, 172);
        p.knob(width, 96, 172);
        p.knob(threshold, 158, 172);
        p.knob(decay, 220, 172);
        p.input(in, 25, 232);
        p.output(band, 69, 232);
        p.output(gate, 108, 232);
        p.output(peak, 147, 232);
        p.output(centroid, 188, 232);
        p.output(share, 229, 232);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 238, 114, 4);
        const double d = exp2(width.value() * 0.5);
        const double x1 = hzToX(max(20.0, center.value() / d), 20, 20000, 15, 224);
        const double x2 = hzToX(min(20000.0, center.value() * d), 20, 20000, 15, 224);
        const double y = dbToY(threshold.value(), -90, 0, 38, 86);
        g.fillStyle(Theme::line);
        g.fillRect(x1, 38, x2 - x1, 86);
        g.setStroke(Theme::lineLit, 0.7);
        for (int k = 1; k <= 3; ++k) g.strokeLine(15, 38 + 21.5 * k, 239, 38 + 21.5 * k);
        for (int k = 0; k < 112; ++k) {
            const double x = 16 + 2 * k;
            const double h = 86 * clamp((gainToDb(chart[k]) + 90.0) / 90.0, 0.0, 1.0);
            g.fillStyle(x >= x1 && x <= x2 ? Theme::accent : Theme::modulation);
            if (h > 0) g.fillRect(x - 0.9, 124 - h, 1.8, h);
        }
        g.setStroke(Theme::text, 1);
        g.strokeLine(x1, y, x2, y);
        g.monoFont(10);
        g.fillStyle(Theme::textMuted);
        g.fillText("20", 15, 139);
        g.textAlign(TextAlign::Right);
        g.fillText("20k", 239, 139);
        g.textAlign(TextAlign::Center);
        g.fillStyle(Theme::text);
        if (measured.get() > 0)
            g.fillText(format("Peak %.1f Hz", measured.get()), 127, 139);
        else
            g.fillText("Drag to select", 127, 139);
    }
    bool moving = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) moving = p.over(8, 32, 238, 114);
        if (p.action() == PointerAction::Wheel && p.over(8, 32, 238, 114))
            width.edit(width.value() * exp2(-0.25 * p.wheel()));
        if (moving && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            center.edit(xToHz(clamp(p.x(), 15.0, 239.0), 20, 20000, 15, 224));
            threshold.edit(yToDb(p.y(), -90, 0, 38, 86));
        }
        if (p.action() == PointerAction::Release) moving = false;
    }
    void factoryPatches(Patches& p) {
        p.add("Low end").set(center, 80).set(width, 2).set(decay, 240);
        p.add("Sibilance").set(center, 7500).set(width, 1.4).set(decay, 90).set(threshold, -40);
    }
};

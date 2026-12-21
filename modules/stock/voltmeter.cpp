// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Voltmeter : Module {
    static constexpr ModuleInfo info = {
        .name = "Poly Meter",
        .id = "com.suppleaudio.rack.voltmeter",
        .vendor = "Supple Audio",
        .description = "See every voice and measure DC, RMS and peak level between two beats.",
        .tags = {"analysis", "meter", "poly", "utility"}};
    Param voice =
        integer("Voice", 1, 16, 1).help("Click any bar for a precise readout of that channel.");
    Param span = milliseconds("Average", 1, 5000, 150)
                     .curved(Curve::Log)
                     .help(
                         "Averaging time in ms for DC and RMS. A reset cable switches to exact "
                         "averages between triggers.");
    Param retain = milliseconds("Hold", 0, 5000, 500)
                       .help(
                           "Time in ms to hold a sample peak before it falls. With Reset, the "
                           "highest peak stays until the next reset.");
    Param limit = continuous("Limit", 0.01, 16, 1)
                      .curved(Curve::Log)
                      .help("Display range and threshold for Over. One is full scale for audio.");
    Input in = cvIn("In").help(
        "Audio, pitches, gates or CV. All outputs follow the input's channel count.");
    Input reset = gateIn("Reset").help(
        "A rising edge starts a new measurement window including the sample at the edge.");
    Output dc = cvOut("DC").help("Signed mean. Subtract from In to remove DC.");
    Output rms = unipolarOut("RMS").help("Root mean square including DC, in linear units.");
    Output peak = unipolarOut("Peak").help("Largest absolute sample, in linear units.");
    Output over = gateOut("Over").help("High while the held peak exceeds Limit.");

    struct Reading {
        Trigger restart;
        double mean = 0, power = 0, high = 0, count = 0;
        int hold = 0;
        bool clocked = false;
    };
    Array<Reading, 16> stats;
    SharedArray<double, 16> values, means, sizes, tops;
    Shared<int> voices;
    void process(int frames) {
        const int n = max(1, in.channels());
        dc.setChannels(n);
        rms.setChannels(n);
        peak.setChannels(n);
        over.setChannels(n);
        const double perMs = sampleRate() * 0.001;
        const double release = exp(-1.0 / (perMs * 250.0));
        const bool timed = reset.connected();
        for (int c = 0; c < n; ++c) {
            auto& r = stats[c];
            for (int i = 0; i < frames; ++i) {
                const double x = in[c][i];
                if (r.restart.rose(reset[c][i]) || r.clocked != timed) {
                    r.count = 0;
                    r.mean = 0;
                    r.power = 0;
                    r.high = 0;
                    r.hold = 0;
                    r.clocked = timed;
                }
                r.count += 1.0;
                const double weight =
                    timed ? 1.0 / r.count : 1.0 - exp(-1.0 / (span.at(i, c) * perMs));
                r.mean += (x - r.mean) * weight;
                r.power += (x * x - r.power) * weight;
                if (!timed) {
                    if (r.hold > 0)
                        --r.hold;
                    else
                        r.high *= release;
                }
                if (abs(x) >= r.high) {
                    r.high = abs(x);
                    r.hold = roundToInt(retain.at(i, c) * perMs);
                }
                dc[c][i] = r.mean;
                rms[c][i] = sqrt(max(0.0, r.power));
                peak[c][i] = r.high;
                over[c][i] = r.high > limit.at(i, c) ? 1.0 : 0.0;
            }
            values[c] = in[c][frames - 1];
            means[c] = r.mean;
            sizes[c] = sqrt(max(0.0, r.power));
            tops[c] = r.high;
        }
        voices.set(in.channels());
    }
    void panel(Panel& p) {
        p.size(222, 258);
        p.display(7, 32, 208, 102);
        p.knob(voice, 32, 160);
        p.knob(span, 85, 160);
        p.knob(retain, 138, 160);
        p.knob(limit, 190, 160);
        p.input(in, 21, 222);
        p.input(reset, 57, 222);
        p.output(dc, 93, 222);
        p.output(rms, 129, 222);
        p.output(peak, 165, 222);
        p.output(over, 201, 222);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(7, 32, 208, 102, 4);
        const int selected = voice.index() - 1;
        for (int c = 0; c < 16; ++c) {
            const double x = 21 + 12 * c;
            g.fillStyle(c == selected ? Theme::lineLit : Theme::line);
            g.fillRoundRect(x - 4, 38, 8, 59, 2);
            if (c >= voices.get()) continue;
            const double a = limit.value();
            const double top = 28 * min(1.0, tops[c] / a);
            const double bar = 28 * min(1.0, sizes[c] / a);
            g.fillStyle(Theme::modulation);
            if (bar > 0.1) g.fillRect(x - 3, 67 - bar, 6, 2 * bar);
            g.fillStyle(tops[c] > a ? Theme::alert : Theme::text);
            g.fillRect(x - 4, 66 - top, 8, 1.5);
            g.fillRect(x - 4, 67 + top, 8, 1.5);
            g.fillStyle(Theme::accent);
            g.fillCircle(x, 67 - 28 * clamp(values[c] / a, -1.0, 1.0), 2.4);
        }
        g.monoFont(10);
        g.fillStyle(Theme::text);
        if (selected < voices.get()) {
            g.fillText(format("%02d %+.4f", selected + 1, values[selected]), 15, 112);
            g.fillText(format("DC %+.4f", means[selected]), 115, 112);
            g.fillStyle(Theme::modulation);
            g.fillText(format("RMS %.1f dB", gainToDb(sizes[selected])), 15, 126);
            g.fillStyle(tops[selected] > limit.value() ? Theme::alert : Theme::text);
            g.fillText(format("PK %.1f dB", gainToDb(tops[selected])), 115, 126);
        } else
            g.fillText(format("No signal on voice %d", selected + 1), 15, 118);
    }
    void pointer(const Pointer& p) {
        if ((p.action() == PointerAction::Press || p.action() == PointerAction::Drag) &&
            p.over(15, 36, 192, 64))
            voice.edit(1 + floor((p.x() - 15) / 12));
    }
};

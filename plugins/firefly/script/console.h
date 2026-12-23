// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Each pickup keeps its own load. Changing actions under the pedal leaves
// the old notes connected to the right circuit.
struct Load {
    OnePole a;
    OnePole b;
    OnePole c;
    Biquad top;
    OnePole cap;

    void prepare(int kind) {
        a.setCutoff(kind == kHammer ? 31.5 : kind == kPluck ? 35.0 : 19.0);
        b.setCutoff(31.5);
        c.setCutoff(31.5);
        top.lowpass(kind == kHammer ? 2360.0 : 1030.0, kind == kHammer ? 0.345 : 0.714);
        cap.setCutoff(6150.0);
    }

    double step(int kind, double input) {
        double out = a.highpass(input);
        if (kind == kGrand) return out;
        if (kind == kPluck) return top.process(out);
        out = b.highpass(out);
        out = c.highpass(out);
        return cap.lowpass(top.process(out));
    }
};

struct Rail {
    Buffer<double> mono;
    Buffer<double> side;
    Array<double, 256> endMono;
    Array<double, 256> endSide;
    Load first;
    Load second;

    void prepare(int kind, int n) {
        mono.resize(n);
        side.resize(n);
        first.prepare(kind);
        second.prepare(kind);
    }

    void add(int frame, double value, double pan) {
        mono[frame] += value;
        side[frame] += value * pan;
    }

    void read(int kind, int frame, int at, double& l, double& r) {
        const double m = mono[frame] + endMono[at];
        const double s = side[frame] + endSide[at];
        mono[frame] = 0.0;
        side[frame] = 0.0;
        endMono[at] = 0.0;
        endSide[at] = 0.0;
        l += first.step(kind, m - s);
        r += second.step(kind, m + s);
    }
};

// A steal can also happen at the beginning of a one-frame block. Turn
// back along the actual motion, taper it, and leave it on the old rail.
struct RunOut {
    Array<double, 256> recent;
    int write = 0;
    int valid = 0;

    void push(double x) {
        recent[write] = x;
        write = (write + 1) & 255;
        valid = min(256, valid + 1);
    }

    void leave(Rail& bus, double pan, int start, double sampleRateHz) {
        const int n = min(valid, roundToInt(0.0026 * sampleRateHz));
        for (int j = 0; j < n; ++j) {
            const double t = 1.0 - static_cast<double>(j) / n;
            const double m = recent[(write + 255 - j) & 255] * t * t * (3.0 - 2.0 * t);
            const int target = (start + j) & 255;
            bus.endMono[target] += m;
            bus.endSide[target] += m * pan;
        }
        valid = 0;
    }
};

struct Amplifier {
    OnePole contour;
    OnePole coupling;
    double previous = 0.17;
    double primitive = 1.0;

    void prepare() {
        contour.setCutoff(710.0);
        coupling.setCutoff(13.5);
        primitive = sqrt(1.0 + previous * previous);
    }

    double process(double sample, double body, double edge, double drive, double makeup) {
        const double bass = contour.lowpass(sample);
        const double signal = bass * body + (sample - bass) * edge;
        // Average the biased input stage's transfer over the line from
        // the previous voltage. Rationalizing the difference of the two
        // square roots also handles equal consecutive voltages exactly.
        const double voltage = signal * drive + 0.17;
        const double area = sqrt(1.0 + voltage * voltage);
        const double load = (voltage + previous) / (area + primitive);
        previous = voltage;
        primitive = area;
        return coupling.highpass((load - 0.17 / sqrt(1.0 + 0.17 * 0.17)) * makeup);
    }
};

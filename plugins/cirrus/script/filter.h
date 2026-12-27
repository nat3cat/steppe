// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Each section is a continuous-time numerator over two integrators. The
// trapezoidal state stays meaningful through changes of damping or tuning.

constexpr int kBell = 0, kLowShelf = 1, kHighShelf = 2, kTilt = 3;
constexpr int kLowCut = 4, kHighCut = 5, kNotch = 6, kPass = 7, kPhase = 8;
constexpr int kStereo = 0, kMid = 1, kSide = 2, kLeft = 3, kRight = 4;

bool isEdge(int type) { return type == kLowCut || type == kHighCut; }
bool hasGain(int type) { return type <= kTilt; }

double qLimit(int type) {
    if (isEdge(type)) return 4.0;
    return type == kLowShelf || type == kHighShelf || type == kTilt ? 3.0 : 40.0;
}

int poles(int index) {
    const Array<int, 8> order = {1, 2, 3, 4, 6, 8, 12, 16};
    return order[index];
}

struct Phasor {
    double re = 1.0, im = 0.0;
    void times(double x, double y) {
        const double a = re * x - im * y;
        im = im * x + re * y;
        re = a;
    }
    double power() const { return re * re + im * im; }
};

struct Section {
    double g = 1.0, damping = 1.0;
    double a = 0.0, b = 0.0, c = 0.0;
    double direct = 1.0, band = 0.0, low = 0.0;
    bool single = false;

    void tune(double corner, double k, double m0, double m1, double m2) {
        g = corner;
        damping = k;
        direct = m0;
        band = m1;
        low = m2;
        single = k == 0.0;
        a = single ? g / (1.0 + g) : 1.0 / (1.0 + g * (g + k));
        b = a * g;
        c = b * g;
    }

    // A peak has four anchors. Pin DC and Nyquist, the centre (level and
    // zero derivative), and the lower half-gain point. In tan² frequency
    // the numerator minus peak power times the denominator must have a
    // double root at the centre. Exchanging gain with its reciprocal then
    // exchanges poles and zeros exactly, even in the last octave.
    void peak(double normalized, double q, double gain, bool notch) {
        const double w = pi * normalized;
        const double t = tan(w);
        const double z = 0.5 / normalized;
        const double u = 1.0 / (q * (z - 1.0 / z));
        const double shoulder = 1.0 / (hypot(1.0, 0.5 / q) + 0.5 / q);
        const double r = tan(w * shoulder) / t;
        const double v = (1.0 / r - r) * (1.0 / r - r) - u * u * r * r;
        const double d = sqrt(1.0 + u * u / gain);
        const double n = notch ? 1.0 : sqrt(1.0 + u * u * gain);
        const double high = n / d;
        const double kd = sqrt(max(0.0, (v / gain + 2.0 * (d - 1.0)) / d));
        const double kn = notch ? 0.0 : sqrt(max(0.0, (v * gain + 2.0 * (n - 1.0)) / d));
        tune(t / sqrt(d), kd, high, kn - high * kd, 1.0 - high);
    }

    void ring(Decay& d) const { d.integrators(g, single ? 0.0 : damping); }

    // The transfer evaluated with the very same mixer as the audio.
    void multiply(Phasor& h, double t) const {
        const double x = t / g;
        const double dx = single ? 1.0 : 1.0 - x * x;
        const double dy = single ? x : damping * x;
        const double nx = direct * dx + low;
        const double ny = direct * dy + band * x;
        const double den = dx * dx + dy * dy;
        h.times((nx * dx + ny * dy) / den, (ny * dx - nx * dy) / den);
    }
};

struct Charge {
    double u = 0.0, v = 0.0;
    void clear() {
        u = 0.0;
        v = 0.0;
    }
    double run(const Section& s, double x) {
        if (s.single) {
            const double delta = (x - v) * s.a;
            const double l = v + delta;
            v = l + delta;
            return s.direct * x + s.low * l;
        }
        const double input = x - v;
        const double m = s.a * u + s.b * input;
        const double l = v + s.b * u + s.c * input;
        u = 2.0 * m - u;
        v = 2.0 * l - v;
        return s.direct * x + s.band * m + s.low * l;
    }
};

struct Shape {
    Array<Section, 8> sections;
    int count = 0;
    void design(int type, double f, double q, double db, int slope) {
        count = 1;
        auto& s = sections[0];
        const double hz = clamp(f, 0.00001, 0.45);
        const double gain = dbToGain(db);
        q = min(qLimit(type), q);
        if (type == kBell || type == kNotch) {
            s.peak(hz, q, type == kNotch ? 1.0 : gain, type == kNotch);
            return;
        }
        const double t = tan(pi * hz);
        if (type == kPass || type == kPhase) {
            const double k = 1.0 / q;
            s.tune(t, k, type == kPhase ? 1.0 : 0.0, type == kPhase ? -2.0 * k : k, 0.0);
        } else if (isEdge(type)) {
            const int n = poles(slope);
            const bool hp = type == kLowCut;
            // Cascading the most damped pairs first bounds internal levels.
            count = 0;
            if (imod(n, 2) != 0) {
                s.tune(t, 0.0, hp ? 1.0 : 0.0, 0.0, hp ? -1.0 : 1.0);
                ++count;
            }
            for (int j = idiv(n, 2); j > 0; --j) {
                double k = 2.0 * sin((j - 0.5) * pi / n);
                if (j == 1) k /= q;
                sections[count].tune(t, k, hp ? 1.0 : 0.0, hp ? -k : 0.0, hp ? -1.0 : 1.0);
                ++count;
            }
        } else {
            const double top = type == kHighShelf ? gain : type == kTilt ? sqrt(gain) : 1.0;
            const double bottom = type == kLowShelf ? gain : type == kTilt ? 1.0 / top : 1.0;
            const double k = sqrt(2.0) / q;
            s.tune(t * sqrt(sqrt(top / bottom)), k, top, k * (sqrt(top * bottom) - top),
                   bottom - top);
        }
    }

    void response(Phasor& h, double t) const {
        h.re = 1.0;
        h.im = 0.0;
        for (int j = 0; j < count; ++j) sections[j].multiply(h, t);
    }
};

struct Memory {
    Array<Charge, 8> cell;
    void clear() {
        for (auto& s : cell) s.clear();
    }
    double filter(const Shape& shape, double x) {
        double y = x;
        for (int j = 0; j < shape.count; ++j) y = cell[j].run(shape.sections[j], y);
        return y;
    }
};

// The projection is unity for centre material on Mid. Add just the change
// back to each channel so a neutral band preserves the input's exact bits.
double projected(double l, double r, int channel) {
    if (channel == kMid) return (l + r) * 0.5;
    if (channel == kSide) return (l - r) * 0.5;
    return channel == kRight ? r : l;
}

void addProjection(double& l, double& r, int channel, double delta) {
    if (channel != kRight) l += delta;
    if (channel != kLeft) r += channel == kSide ? -delta : delta;
}

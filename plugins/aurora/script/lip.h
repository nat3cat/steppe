// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The lips and the ringing air move together near the played resonance.
// Solve their slow motion in a frame turning at the key's frequency. The
// fast motion, including the pressure front, is built at the audio rate.
constexpr int kNotes = 12;
constexpr int kModes = 56;

double sq(double x) { return x * x; }

double ease(double x) {
    const double t = clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double family(int kind, double trumpet, double horn, double slide, double tuba) {
    if (kind == 0) return trumpet;
    if (kind == 1) return horn;
    if (kind == 2) return slide;
    return tuba;
}

double openPedal(int kind) { return family(kind, 116.54, 43.65, 58.27, 29.14); }

// Allow the lip to tune a nearby open resonance before lengthening the pipe.
double slot(double ratioToPedal) { return max(2.0, ceil(ratioToPedal * 0.982)); }

int extension(int kind, int key) {
    const double pedal = openPedal(kind);
    return clamp(roundToInt(ftom(slot(mtof(key) / pedal) * pedal) - key), 0, 6);
}

bool pressed(int distance, int i) {
    if (i == 0) return distance == 2 || distance == 3 || distance >= 5;
    if (i == 1) return distance == 1 || distance == 3 || distance == 4 || distance == 6;
    return distance >= 4;
}

struct Valve {
    double x = 0.0, y = 0.0;
    double bx = 0.0, by = 0.0;
    double radius = 0.0, offset = 0.0;

    void start() {
        x = 0.062;
        y = 0.0;
        bx = 0.0;
        by = 0.0;
        radius = 0.0;
        offset = 0.0;
    }

    // Exponential splitting. A saturating aerodynamic negative resistance
    // drives the lip. In between, the two resonators exchange energy by
    // passive steps. The bell follows the phase of the air, not the lip.
    void blow(double dt, double hz, double detune, double pressure, double growth) {
        const double band = 1.0 / (0.0028 + 0.68 / hz);
        const double load = 1.0 - exp(-0.57 * dt * band);
        const double w = twoPi * dt * clamp(detune, -38.0, 38.0);
        const double c = cos(w), s = sin(w);
        const double u = lerp(c * x - s * y, bx, load);
        const double v = lerp(s * x + c * y, by, load);
        const double e = exp(-2.0 * dt * growth);
        const double p2 = sq(pressure);
        // Exact radial solution of dr/dt = growth * r * (1 - r² / p²).
        const double scale = pressure / sqrt(e * p2 + (1.0 - e) * (u * u + v * v) + 1.0e-18);
        x = u * scale;
        y = v * scale;
        if (pressure > 0.0 && x * x + y * y < 1.0e-10) x = min(pressure, 0.0001);
        const double oldX = bx, oldY = by;
        const double follow = 1.0 - exp(-dt * band);
        bx += follow * (x - bx);
        by += follow * (y - by);
        radius = sqrt(bx * bx + by * by);
        const double cross = oldX * by - oldY * bx;
        const double dot = oldX * bx + oldY * by;
        offset = atan2(cross, dot + 1.0e-15) / (twoPi * dt);
    }
};

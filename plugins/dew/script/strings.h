// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kVoices = 32;
constexpr int kModes = 44;
constexpr int kDirections = 7;
constexpr int kStep = 32;

struct Scale {
#include "scale.h"

    int lower = 0;
    double between = 0.0;
    void at(double key) {
        lower = 0;
        while (lower < 21 && key > law[(lower + 1) * 8]) ++lower;
        const double a = law[lower * 8], b = law[(lower + 1) * 8];
        between = clamp((key - a) / (b - a), 0.0, 1.0);
    }
    double read(int index) const {
        const int j = 8 * lower + index;
        return lerp(law[j], law[j + 8], between);
    }
    double coupling(int index) const {
        const int j = 11 * lower + index;
        return lerp(drive[j], drive[j + 11], between);
    }
    double held(int n) const {
        const int j = 7 * lower + n - 1;
        return lerp(hold[j], hold[j + 7], between);
    }
    double level(int n) const {
        if (n <= 7) return coupling(n - 1);
        const double x = log2(n / 7.0);
        const double db = x <= 1.0 ? lerp(coupling(7), coupling(8), max(0.0, x))
                                   : lerp(coupling(8), coupling(9), x - 1.0);
        return db - ((n & 1) ? 0.0 : coupling(10));
    }
};

// A transverse mode is an oscillator in two energy-normalized coordinates.
// Retuning changes only the direction of its next step. Neither phase nor
// stored energy jumps when a pedal turns.
struct Motion {
    double x = 0.0, y = 0.0, c = 0.0, s = 0.0, ratio = 0.0, radius = 0.0;
    double gain = 1.0;
    void excite(double pitch, double amplitude, double phase, double loss, double sr) {
        x = amplitude * cos(phase);
        y = amplitude * sin(phase);
        ratio = pitch;
        radius = exp(-loss * 0.11512925464970229 / sr);
    }
    void tune(double w) {
        const double omega = ratio * w;
        gain = clamp((0.975 * pi - omega) * (10.0 / pi), 0.0, 1.0);
        c = radius * cos(omega);
        s = radius * sin(omega);
    }
    double step() {
        const double tmp = c * x - s * y;
        y = s * x + c * y;
        x = tmp;
        return y * gain;
    }
    double energy() const { return x * x + y * y; }
};

struct String {
    Array<Motion, kModes> motion;
    int count = 0, age = 0, tick = 0, key = 0;
    double pitch = 0.0, tuneOffset = 0.0, gain = 0.0, ring = 0.0;
    double finger = 0.0, felt = 0.0, contact = 0.0, force = 0.0;
    double scrape = 0.0, friction = 0.0, grit = 0.0;
    double rise = 0.0, speed = 0.0, build = 0.0, arrival = 0.0;
    double decay = 1.0, relax = 1.0, separation = 0.0, target = 1.0;
    double left = 0.0, right = 0.0;
    int main = 0;
    Random noise;

    void strike(const Scale& scale, int midi, double hz, double sr, double velocity, double place,
                double nail, double color, double length, double drift, bool harmonic, int seed) {
        noise.seed(seed);
        main = 0;
        age = 0;
        tick = 0;
        key = midi;
        count = 0;
        pitch = -999.0;
        ring = 1.0;
        decay = 1.0;
        relax = 1.0;
        left = 0.0;
        right = 0.0;
        target = 1.0;
        separation = clamp((midi - 62.0) * 0.011 + 0.045 * noise.bipolar(), -0.55, 0.55);
        const double v = clamp(velocity, 0.01, 1.0);
        const double high = clamp((midi - 59.0) / 38.0, 0.0, 1.0);
        const double wire = clamp((48.0 - midi) / 10.0, 0.0, 1.0);
        const double bright = color + (v - 0.73) * 10.0 + 0.85 * noise.bipolar();
        const double position = clamp(place + 0.014 * noise.bipolar(), 0.06, 0.5);
        const double stiffness = scale.read(2) * 0.000001;
        const double fall = scale.read(3) * (1.0 - 0.2 * high) / length;
        const double slow = scale.read(4) / length;
        const double retained = clamp(scale.read(5) + noise.bipolar() * 0.026, 0.04, 0.96);
        tuneOffset = (drift * scale.read(1) + 0.75 * noise.bipolar()) / 100.0;
        const double split = (1.0 + 1.25 * noise.next()) * (1.0 - 0.55 * high - 0.65 * wire);
        const double strength = 0.147 * pow(v / 0.8, 1.46) * (1.0 - 0.075 * wire - 0.105 * high);
        double total = 0.0;
        for (int n = 1; n <= kModes - kDirections; ++n) {
            const double ratio = n * sqrt(1.0 + stiffness * (n * n - 1.0));
            const double f = hz * ratio;
            if (f > min(18500.0, sr * 0.49)) break;
            if (harmonic && (n & 1)) continue;
            const double shift = (position - .34) * pi * n;
            const double places =
                (.23 + .77 * abs(sin(.34 * pi * n + shift))) / (.23 + .77 * abs(sin(.34 * pi * n)));
            const double tilt = bright * min(log2(n), 3.2);
            const double db = scale.level(n) + tilt + noise.bipolar() * (n < 5 ? 0.62 : 2.9);
            const double excitation = dbToGain(clamp(db, -78.0, 18.0)) * places;
            if (n > 5 && excitation < 0.0016) continue;
            // The second polarization has less contact with the board. It
            // loses energy more slowly and beats with the first one.
            const double transfer = n <= kDirections ? dbToGain(.91 * scale.held(n)) : 1.0;
            // The board can hear the two axes with opposite polarity.
            // An initial cancellation uncovers the slower mode later.
            const double fraction = n <= kDirections ? min(1.85, retained * transfer) : 0.0;
            const double air = n > 1 ? ((n - 1) * (.15 + 0.00064 * f) * (1.0 - .70 * wire) +
                                        (.0000045 + high * .0000090) * f * f) /
                                           length
                                     : 0.0;
            const double phase = -atan((f - 196.0) / 34.0) - atan((f - 391.0) / 61.0) +
                                 noise.bipolar() * min(1.6, n * .12) +
                                 (sin(position * pi * n) < 0.0 ? pi : 0.0);
            motion[count].excite(ratio, excitation * (1.0 - fraction), phase, fall + air, sr);
            ++count;
            if (fraction > 0.0) {
                const double other = ratio * exp2((split + 0.35 * noise.bipolar()) / 1200.0);
                motion[count].excite(other, excitation * fraction, phase + 0.40 * noise.bipolar(),
                                     slow / clamp(transfer, 0.37, 1.22) + air * .52, sr);
                ++count;
            }
            if (n == 1) main = count;
            total += excitation * excitation;
        }
        gain = strength / sqrt(max(total, 0.0000001));
        force = strength;
        rise = 0.0;
        speed = 1.0 - exp(-1.0 / ((.00073 + wire * .0026 - high * .00026) * sr));
        contact = dbToGain(scale.read(6)) * (1.95 + v * 1.55) * nail;
        friction = nail * (0.029 + .103 * wire + .1 * high * high) * (.54 + v);
        scrape = 0.0;
        grit = 0.0;
        felt = 0.0;
        finger = 0.0;
        build = .85 * clamp((59.0 - midi) / 15.0, 0.0, 1.0);
        arrival = exp(-1.0 / ((.029 + .032 * wire) * sr));
    }

    void retune(double note, double sr) {
        if (note == pitch || count == 0) return;
        pitch = note;
        const double w = twoPi * mtof(note + tuneOffset) / sr;
        for (int i = 0; i < count; ++i) motion[i].tune(w);
    }

    void damp(double coefficient) { decay = min(decay, coefficient); }
    bool ringing() {
        if (ring < 0.000006) return false;
        double power = 0.0;
        for (int i = 0; i < count; ++i) power += motion[i].energy();
        target = sqrt(power) * gain * ring;
        return target > 0.0000008 || age < 1024;
    }

    double play(double contactFade, double gritFade, double c, double r2, double low, double high,
                double touch) {
        double y = 0.0;
        for (int j = 0; j < main; ++j) y += motion[j].step();
        y *= 1.0 - build;
        build *= arrival;
        for (int j = main; j < count; ++j) y += motion[j].step();
        rise += speed * (1.0 - rise);
        double pluck = 0.0;
        if (contact > 0.00001 || friction > 0.00001) {
            const double n = noise.bipolar();
            finger += low * (n - finger);
            felt += high * (n - felt);
            const double band = n + c * scrape - r2 * grit;
            const double rasp = (band - grit) * .175;
            grit = scrape;
            scrape = band;
            pluck = ((felt - finger) * contact + rasp * friction) * force * rise;
            friction *= gritFade;
            contact *= contactFade;
        }
        decay *= relax;
        ring *= decay * touch;
        if (age < 1024) ++age;
        return (y * gain * rise + pluck) * ring;
    }
};

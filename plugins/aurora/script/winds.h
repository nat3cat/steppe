// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Modes on either side of the played slot respond to a burst of wind
// before the air locks to the lip. Keep their free decay through a slur.
struct FreeMode {
    double x = 0.0, y = 0.0, u = 0.0, v = 0.0;
    double radius = 0.0, drive = 0.0;

    void start(double rate, double seconds) {
        radius = exp(-1.0 / (rate * seconds));
        drive = sqrt(6.0 * (1.0 - radius * radius));
        x = 0.0;
        y = 0.0;
    }

    void tune(double turns) {
        const double angle = twoPi * min(0.44, turns);
        u = radius * cos(angle);
        v = radius * sin(angle);
    }

    double next(double force) {
        const double a = u * x - v * y + force * drive;
        y = v * x + u * y;
        x = a;
        return y;
    }
};

// Turbulence passes through the same length of air. A round trip stores
// breath and tongue noise between closures, building a pitched rasp. Both
// interpolants are convex, even on a slur or a fall.
struct Jet {
    Buffer<float> pipe;
    int mask = 0, at = 0, written = 0;
    double low = 0.0, high = 0.0, middle = 0.0, shell = 0.0;
    double kLow = 0.0, kHigh = 0.0;
    double eddy = 0.0, kEddy = 0.0, transit = 0.0;
    double driftNoise = 0., kDrift = 0., trapped = 0., dTrapped = 0.;
    double delay = 0.0, drift = 0.0, amplitude = 0.0, rise = 0.0;
    FreeMode lower, upper;
    double pedal = 0.0, burst = 0.0, attack = 0.0;
    Random noise;

    void prepare(double rate) {
        int n = 256;
        while (n < rate / 18.0 + 4.0) n *= 2;
        pipe.resize(n);
        mask = n - 1;
    }

    void start(double rate, int seed, int kind, int mute) {
        noise.seed(seed);
        pedal = openPedal(kind) / rate;
        lower.start(rate, 0.013);
        upper.start(rate, 0.008);
        burst = 0.0;
        at = 0;
        written = 0;
        low = 0.0;
        high = 0.0;
        middle = 0.0;
        shell = 0.0;
        eddy = 0.0;
        driftNoise = 0.;
        trapped = 0.;
        kDrift = 1. - exp(-twoPi * family(kind, 3910., 1220., 3700., 820.) / rate);
        kLow = 1.0 - exp(-twoPi * family(kind, 285.0, 165.0, 165.0, 85.0) / rate);
        const double top = family(kind, 3200.0, 1010.0, 2210.0, 825.0);
        kHigh = 1.0 - exp(-twoPi * min(top * (mute == 0 ? 1.0 : 1.87), rate * 0.41) / rate);
        kEddy = 1.0 - exp(-twoPi * 123.0 / rate);
        // A random change in transit time perturbs the higher modes more
        // than the fundamental. Hold its rms in seconds across rates.
        const double us = family(kind, 6.7, 4.1, 6.2, 12.0);
        transit = 1.0e-6 * us * rate * sqrt(3.0 * (2.0 - kEddy) / kEddy);
        delay = 0.0;
        amplitude = 0.0;
    }

    void drive(double period, double gain, double noiseGain, int frames) {
        const double length = clamp(period, 2.0, mask - 1.0);
        if (delay == 0.0) delay = length;
        drift = (length - delay) / frames;
        rise = (gain - amplitude) / frames;
        const double f = 1.0 / period;
        const double spacing = f / slot(f / pedal);
        // At the foot of the range the lower slot falls below
        // bell cut-on. It shakes the air but projects very little.
        const double loss = .041 + .63 * ease((f / pedal - 2.) / 4.);
        dTrapped = (loss - trapped) / frames;
        lower.tune(f - spacing);
        upper.tune(2.0 * f + spacing);
        attack = (noiseGain - burst) / frames;
    }

    double next(double opening) {
        delay += drift;
        amplitude += rise;
        burst += attack;
        const int back = floorToInt(delay);
        double wave = 0.0;
        if (written > back) {
            wave = lerp(pipe[(at - back) & mask], pipe[(at - back - 1) & mask], delay - back);
        }
        const double turbulence = noise.bipolar();
        driftNoise += kDrift * (turbulence - driftNoise);
        eddy += kEddy * (driftNoise - eddy);
        const double wind = turbulence * (0.37 + 0.63 * opening) + 0.81 * wave;
        high += kHigh * (wind - high);
        middle += kHigh * (high - middle);
        shell += kHigh * (middle - shell);
        low += kLow * (shell - low);
        pipe[at] = static_cast<float>(high);
        at = (at + 1) & mask;
        written = min(mask, written + 1);
        trapped += dTrapped;
        const double rough = trapped * lower.next(turbulence) + .99 * upper.next(turbulence);
        return (shell - low) * amplitude + burst * rough;
    }
};

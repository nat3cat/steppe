// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Normalized allpass lattice. Each step rotates the input and one
// stored sample without adding energy, even when tuning changes.
struct Allpass {
    double a = 0.0, b = 1.0, state = 0.0;

    double set(double delay, double t) {
        a = (1.0 - delay) / (1.0 + delay);
        b = sqrt(max(0.0, 1.0 - a * a));
        return delay * (1.0 + t * t) / (1.0 + delay * delay * t * t);
    }
    double tick(double x) {
        const double y = a * x + b * state;
        state = b * x - a * state;
        return y;
    }
};

// A two-pole loss filter whose maximum gain is exactly one at the
// fundamental. This lets the decay control set that mode's lifetime
// independently of the tone. t and d are bilinear prewarped frequencies.
struct Loss {
    double g1 = 0.0, g2 = 0.0, g3 = 0.0, scale = 0.0;
    double s1 = 0.0, s2 = 0.0;

    void set(double t, double d) {
        const double k = t * t + d * d;
        g1 = 1.0 / (1.0 + k + sqrt(2.0) * d);
        g2 = sqrt(k) * g1;
        g3 = k * g1;
        scale = d * sqrt(d * d + 2.0 * t * t) / k;
    }
    double tick(double x) {
        const double diff = x - s2;
        const double band = g1 * s1 + g2 * diff;
        const double low = s2 + g2 * s1 + g3 * diff;
        s1 = 2.0 * band - s1;
        s2 = 2.0 * low - s2;
        return low * scale;
    }
};

struct StringPath {
    DelayLine line;
    Allpass fraction, dispersion;
    Loss loss;
    Trigger edge;
    double lastPeriod = 0.0, lastTone = 0.0, lastStiff = 0.0;
    double delay = 0.0, travel = 0.0;
    double dc = 0.0;
    Array<double, 24> amplitude;
    int count = 0;
    double phase = 1.0, increment = 0.0, energy = 0.0;

    void tune(double period, double tone, double stiffness) {
        if (period == lastPeriod && tone == lastTone && stiffness == lastStiff) return;
        lastPeriod = period;
        lastTone = tone;
        lastStiff = stiffness;

        const double w = twoPi / period;
        const double t = tan(0.5 * w);
        const double d = tan(pi * tone);
        loss.set(t, d);
        const double stretch = 1.0 + stiffness * 0.044 * period;

        // Keep the round trip exactly one cycle at the requested pitch.
        // read() before push() already contributes one frame. Allocate
        // the rest after subtracting both filters' actual phase delays.
        const double lossPhase = atan(sqrt(2.0) * t / d);
        const double dispersionPhase = 2.0 * atan(stretch * t);
        const double target = period - 1.0 - (lossPhase + dispersionPhase) / w;
        delay = floor(target - 0.5);
        const double trim = tan(0.5 * w * (target - delay)) / t;
        // The envelope travels at group velocity.
        travel = 1.0 + delay + (1.0 + t * t) / (sqrt(2.0) * d);
        travel += fraction.set(trim, t);
        travel += dispersion.set(stretch, t);
    }

    // Launch one period of the odd extension of a displaced string.
    // A hard pick weights velocity (1/k), a soft pick displacement
    // (1/k squared). Picking at a node leaves that partial absent.
    void release(double period, double position, double hardness, double velocity) {
        phase = 0.0;
        increment = 1.0 / period;
        count = min(24, floorToInt(0.46 * period));
        double total = 0.0;
        for (int k = 1; k <= count; ++k) {
            const double amp = sin(pi * position * k) * lerp(1.0 / k, 1.0, hardness) / k;
            amplitude[k - 1] = amp;
            total += abs(amp);
        }
        energy = velocity / max(0.4, total);
    }

    double excitation() {
        if (phase >= 1.0) return 0.0;
        const double angle = twoPi * phase;
        const double twice = 2.0 * cos(angle);
        double last = 0.0, y = sin(angle), sum = 0.0;
        for (int j = 0; j < count; ++j) {
            sum += y * amplitude[j];
            const double next = twice * y - last;
            last = y;
            y = next;
        }
        phase += increment;
        return sum * energy;
    }
};

struct Wire : Module {
    static constexpr ModuleInfo info = {
        .name = "Wire",
        .id = "com.suppleaudio.rack.wire",
        .vendor = "Supple Audio",
        .description =
            "Pluck a tuned string or drive it with audio and move the pickup along its length.",
        .tags = {"instrument", "string", "waveguide", "karplus-strong"}};

    Param tune =
        semitones("Tune", -36, 36, 0)
            .in("String")
            .help("Transpose by semitones. The string tunes from 16 Hz to 18% of the sample rate.");
    Param decay = milliseconds("Decay", 60, 15000, 2400)
                      .in("String")
                      .help("Approximate time for the fundamental to lose 60 dB, in ms.");
    Param tone = frequency("Tone", 250, 20000, 7300)
                     .smoothed(6)
                     .in("String")
                     .help("Bandwidth of the bridge in Hz. Lower it to damp high partials faster.");
    Param stiff = percent("Stiff", 13)
                      .smoothed(6)
                      .in("String")
                      .help("Stretch the upper partials while holding the fundamental in tune.");
    Param pick = percent("Pick", 21, 2, 98)
                     .in("Playing")
                     .help("Pluck position along the string. At 50% even harmonics drop out.");
    Param hard = percent("Hard", 56)
                     .in("Playing")
                     .help("Move from soft displacement toward a brighter velocity impulse.");
    Param pickup =
        percent("Pickup", 32, 2, 98)
            .smoothed(6)
            .in("Playing")
            .help("Listening point along the string. Move it to sweep the harmonic nulls.");
    Param drive = decibels("Drive", -30, 24, 0)
                      .smoothed(5)
                      .in("Playing")
                      .help("Level of external excitation in dB, independent of Pluck.");

    Input pitch = pitchIn("Pitch").help("String pitch in octaves from C4 before Tune.");
    Input pluck = gateIn("Pluck").help("A rising edge releases the string at Pick.");
    Input velocity = unipolarIn("Vel").normal(1.0).help("Strength sampled at Pluck. Normally 1.");
    Input in = audioIn("In").help("Feed vibration into the bridge, alone or with a pluck.");
    Input damp =
        unipolarIn("Damp").help("Touch the string to shorten its sustain. Full pressure mutes it.");
    Output out = audioOut("Out").help("Difference between the traveling waves at Pickup.");
    Output bridge = audioOut("Bridge").help("Wave returning to the bridge, independent of Pickup.");
    Output attack =
        audioOut("Attack").help("One cycle of the plucking force. Try it on another resonator.");

    Array<StringPath, 16> strings;
    double reject = 0.0;

    void prepare() {
        const int size = ceilToInt(sampleRate() / 16.0) + 4;
        for (int c = 0; c < 16; ++c) strings[c].line.prepare(size);
        reject = 1.0 - exp(-twoPi * 9.0 / sampleRate());
    }

    void process(int frames) {
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = strings[c];
            for (int i = 0; i < frames; ++i) {
                const double oct = pitch[c][i] + tune.at(i, c) / 12.0;
                const double hz =
                    clamp(261.6255653005986 * exp2(clamp(oct, -24.0, 16.0)), 16.0, sr * 0.18);
                const double period = sr / hz;
                v.tune(period, min(0.43, tone.at(i, c) / sr), stiff.at(i, c));
                if (v.edge.rose(pluck[c][i]))
                    v.release(period, pick.at(i, c), hard.at(i, c),
                              clamp(velocity[c][i], 0.0, 1.0));

                const double x = clamp(in[c][i], -8.0, 8.0);
                v.dc += reject * (x - v.dc);
                const double push = (x - v.dc) * dbToGain(drive.at(i, c)) * 0.12;
                const double force = v.excitation();
                const double returning = v.line.read(v.delay);
                const double aligned = v.fraction.tick(returning);
                const double stretched = v.dispersion.tick(aligned);
                const double reflection = v.loss.tick(stretched);
                const double touch = clamp(damp[c][i], 0.0, 1.0);
                const double lossRate = 1000.0 / decay.at(i, c) + 50.0 * touch;
                const double gain = exp(-6.907755278982137 * v.travel * lossRate / sr);
                const double wave = clamp(force + push + gain * reflection, -1.0, 1.0);
                v.line.push(wave);
                out[c][i] = 0.48 * (wave - v.line.read(period * pickup.at(i, c)));
                bridge[c][i] = wave;
                attack[c][i] = force;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Nylon").set(tone, 4100).set(stiff, 2).set(hard, 22).set(pick, 36).set(pickup, 47);
        p.add("Piano wire").set(decay, 5400).set(stiff, 42).set(pick, 12).set(tone, 14200);
        p.add("Koto bend")
            .set(decay, 1670)
            .set(stiff, 57)
            .set(pick, 8)
            .set(hard, 92)
            .set(pickup, 19);
    }
};

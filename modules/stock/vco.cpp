// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Integrate a windowed sinc twice, from the outside in. The first integral
// corrects a jump in value and the second a jump in slope. A little of a
// second, lower cutoff keeps the leading overshoot small at unity gain.
// Both tails are shared by all the oscillators, including the sub.
constexpr int kRadius = 16;
constexpr int kGrid = 128;
constexpr int kEnd = kRadius * kGrid;

struct Kernel {
    Array<double, kEnd + 1> step;
    Array<double, kEnd + 1> ramp;

    double impulse(double t) {
        const double a = pi * t;
        if (t == 0.0) return 0.9 * 0.77 + 0.1 * 0.18;
        const double z = a / kRadius;
        const double window =
            0.35875 + 0.48829 * cos(z) + 0.14128 * cos(2.0 * z) + 0.01168 * cos(3.0 * z);
        return window * (0.9 * sin(0.77 * a) + 0.1 * sin(0.18 * a)) / a;
    }
    void build() {
        double next = impulse(kRadius);
        for (int i = kEnd - 1; i >= 0; --i) {
            const double sample = impulse(i * (1.0 / kGrid));
            step[i] = step[i + 1] + sample + next;
            next = sample;
        }
        const double scale = 0.5 / step[0];
        for (int i = kEnd - 1; i >= 0; --i) {
            step[i] *= scale;
            ramp[i] = ramp[i + 1] + (step[i] + step[i + 1]) * (0.5 / kGrid);
        }
    }
};

// Each sample stays open for corrections from the next 16 frames. Keeping
// the phase in the same ring makes it a useful driver for other oscillators.
struct Frame {
    double sinValue = 0.0, tri = 0.0, saw = 0.0, square = 0.0, sub = 0.0, phase = 0.0;
};

struct Cycle {
    Array<Frame, 2 * kRadius> ring;
    int head = 0;
    double pos = 0.0, divider = 1.0;
    double previous = 0.0, width = 0.5;
    bool first = true;
    Random random;
    double from = 0.0, to = 0.0, age = 1.0, speed = 0.0;

    double wander(double rate) {
        if (age >= 1.0) {
            age -= 1.0;
            from = to;
            to = random.bipolar();
            speed = (1.2 + 2.5 * random.next()) / rate;
        }
        const double t = age;
        age += speed;
        return lerp(from, to, t * t * (3.0 - 2.0 * t));
    }

    // The boundary is u of the way from the last sample to this one.
    void edge(const Kernel& kernel, double u, double sineJump, double sineSlope, double triJump,
              double triSlope, double sawJump, double pulseJump, double subJump) {
        const double shift = clamp(u, 0.0, 1.0) * kGrid;
        const int whole = min(kGrid - 1, floorToInt(shift));
        const double mix = shift - whole;
        for (int j = 0; j < 2 * kRadius; ++j) {
            const bool before = j < kRadius;
            const int index = (kRadius - 1 - j) * kGrid + whole;
            const int a = before ? index : -index;
            const int b = before ? a + 1 : a - 1;
            const double jump = lerp(kernel.step[a], kernel.step[b], mix) * (before ? 1.0 : -1.0);
            const double slope = lerp(kernel.ramp[a], kernel.ramp[b], mix);
            auto& f = ring[(head + j) % (2 * kRadius)];
            f.sinValue += sineJump * jump + sineSlope * slope;
            f.tri += triJump * jump + triSlope * slope;
            f.saw += sawJump * jump;
            f.square += pulseJump * jump;
            f.sub += subJump * jump;
        }
    }

    // Work in unwrapped coordinates. In the moving frame of the pulse edge,
    // even a stationary or reversing oscillator can cross two boundaries.
    void advance(const Kernel& kernel, double step, double start, double end, double oldWidth,
                 double newWidth) {
        const double q = pos + step * (end - start);
        const double turn = floor(q);
        if (turn != 0.0) {
            const double at = start + ((turn > 0.0 ? 1.0 : 0.0) - pos) / step;
            edge(kernel, at, 0.0, 0.0, 0.0, 8.0 * abs(step), -2.0 * turn, 2.0 * turn,
                 -2.0 * divider);
            divider = -divider;
        }
        if ((pos < 0.5) != (q < 0.5)) {
            edge(kernel, start + (0.5 - pos) / step, 0.0, 0.0, 0.0, -8.0 * abs(step), 0.0, 0.0,
                 0.0);
        }
        const double a = pos - oldWidth;
        const double b = q - newWidth;
        const int lo = floorToInt(min(a, b));
        const int hi = floorToInt(max(a, b));
        for (int k = lo + 1; k <= hi; ++k) {
            const double at = start + (end - start) * (k - a) / (b - a);
            edge(kernel, at, 0.0, 0.0, 0.0, 0.0, 0.0, b > a ? -2.0 : 2.0, 0.0);
        }
        pos = q - turn;
        // A tiny negative q can round to 1 after subtracting -1. Keep
        // this sample on the high side of the seam we just crossed.
        if (pos >= 1.0) pos = 0.9999999999999999;
    }

    void tick(const Kernel& kernel, double step, double duty, double sync) {
        if (first) {
            width = duty;
            first = false;
        }
        if (sync > 0.0 && previous <= 0.0) {
            const double at = -previous / (sync - previous);
            const double cut = lerp(width, duty, at);
            advance(kernel, step, 0.0, at, width, cut);
            edge(kernel, at, -sin(twoPi * pos), twoPi * step * (1.0 - cos(twoPi * pos)),
                 -4.0 * min(pos, 1.0 - pos), pos < 0.5 ? 0.0 : 8.0 * step, -2.0 * pos,
                 pos < cut ? 0.0 : 2.0, 1.0 - divider);
            pos = 0.0;
            divider = 1.0;
            advance(kernel, step, at, 1.0, cut, duty);
        } else {
            advance(kernel, step, 0.0, 1.0, width, duty);
        }
        width = duty;
        previous = sync;
        auto& f = ring[(head + kRadius) % (2 * kRadius)];
        f.sinValue += sin(twoPi * pos);
        f.tri += 4.0 * min(pos, 1.0 - pos) - 1.0;
        f.saw += 2.0 * pos - 1.0;
        f.square += pos < width ? 1.0 : -1.0;
        f.sub += divider;
        f.phase = pos;
    }
};

struct Vco : Module {
    static constexpr ModuleInfo info = {
        .name = "VCO",
        .id = "com.suppleaudio.rack.vco",
        .vendor = "Supple Audio",
        .description = "Five band-limited waves share hard sync, pulse width and through-zero FM.",
        .tags = {"oscillator", "analog", "subtractive", "fm"}};

    Param coarse =
        semitones("Coarse", -48, 48, 0).in("Pitch").help("Transpose by up to four octaves.");
    Param fine = cents("Fine", -100, 100, 0).in("Pitch").help("Detune by up to one semitone.");
    Param pulseWidth = percent("Width", 50, 2, 98)
                           .in("Shape")
                           .smoothed(3)
                           .help("High part of the pulse in percent. Cable here for PWM.");
    Param fmDepth = octaves("FM Depth", -4, 4, 1)
                        .in("Modulation")
                        .help("Octaves of pitch bend at 1 on Exp FM.");
    Param fmIndex = percent("FM Index", 100, 0, 1000)
                        .in("Modulation")
                        .help("Frequency change at 1 on Lin FM in percent of the tuned frequency.");
    Param drift = percent("Drift", 0)
                      .in("Modulation")
                      .help("Pitch wanders independently on each voice, up to ten cents at 100%.");

    Input pitch = pitchIn("Pitch").help("Octaves from C4. Each channel plays one oscillator.");
    Input expFm = cvIn("Exp FM").help("Exponential pitch bend set by FM Depth.");
    Input linFm =
        audioIn("Lin FM").help("Linear FM. At 100% index, -1 stops the cycle and -2 reverses it.");
    Input sync =
        audioIn("Sync").help("A rising crossing of zero restarts all waves and the divider.");

    Output sine = audioOut("Sine").help("Pure sine, rising from zero at the cycle start.");
    Output triangle =
        audioOut("Tri").help("Soft odd harmonics. The peak falls halfway through the cycle.");
    Output saw = audioOut("Saw").help("Rising sawtooth with both odd and even harmonics.");
    Output pulse = audioOut("Pulse").help("Variable duty pulse. Square at 50% width.");
    Output sub =
        audioOut("Sub").help("Square one octave down, high for the first cycle after sync.");
    Output phase = phaseOut("Phase").help("Ramp from 0 to 1, delayed 16 frames with the audio.");

    Kernel kernel;
    Array<Cycle, 16> voices;

    void prepare() {
        kernel.build();
        for (int c = 0; c < 16; ++c) voices[c].random.seed(seed() + c * 7951);
    }

    void process(int frames) {
        const double rate = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const double detune = fine.at(i, c) + 10.0 * drift.at(i, c) * v.wander(rate);
                const double oct = pitch[c][i] + coarse.at(i, c) / 12.0 + detune / 1200.0 +
                                   expFm[c][i] * fmDepth.at(i, c);
                const double base = 261.6255653005986 * exp2(clamp(oct, -24.0, 16.0));
                const double hz = base * (1.0 + linFm[c][i] * fmIndex.at(i, c));
                v.tick(kernel, clamp(hz / rate, -0.475, 0.475), pulseWidth.at(i, c), sync[c][i]);
                auto& f = v.ring[v.head];
                sine[c][i] = f.sinValue;
                triangle[c][i] = f.tri;
                saw[c][i] = f.saw;
                pulse[c][i] = f.square;
                sub[c][i] = f.sub;
                phase[c][i] = f.phase;
                f.sinValue = 0.0;
                f.tri = 0.0;
                f.saw = 0.0;
                f.square = 0.0;
                f.sub = 0.0;
                v.head = (v.head + 1) % (2 * kRadius);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Hollow bass").set(coarse, -12).set(pulseWidth, 32).set(drift, 16);
        p.add("Fifth above").set(coarse, 7).set(fine, 2).set(pulseWidth, 20);
        p.add("Through zero").set(fmIndex, 250).set(fmDepth, 0.25);
    }
};

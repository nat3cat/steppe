// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct TransposeFx : Module {
    static constexpr ModuleInfo info = {
        .name = "Pitch Pair",
        .id = "com.suppleaudio.rack.transposefx",
        .vendor = "Supple Audio",
        .description =
            "Shift a signal up and down together, matching the splice to an optional root pitch.",
        .tags = {"delay", "pitch", "transpose", "harmonizer"}};

    Param tune = semitones("Tune", -24, 24, 7)
                     .smoothed(10)
                     .help("Interval of Out in semitones. Twin plays the opposite interval.");
    Param fine = cents("Fine", -100, 100, 0)
                     .smoothed(10)
                     .help("Fine tuning in cents before adding the pitch cable.");
    Param window = milliseconds("Window", 8, 60, 40)
                       .smoothed(40)
                       .help("Head sweep in ms. Short for attacks, long for sustained bass.");
    Param mix =
        percent("Mix", 100)
            .smoothed(10)
            .help("Blend Centre into each shifted part. At 100% only shifted sound remains.");

    Input in = audioIn("In").help("Audio to harmonise, one pair per channel.");
    Input shift = pitchIn("Shift").help(
        "Extra interval in octaves. Combined shift is limited to two octaves each way.");
    Input root = pitchIn("Root").help(
        "Source pitch, 0 at C4. Above 34 Hz the heads meet a whole number of cycles apart.");
    Input reset =
        gateIn("Reset").help("Return both pairs to the centre of the sweep on a rising edge.");
    Output out = audioOut("Out").help("Signal shifted by the chosen interval.");
    Output twin =
        audioOut("Twin").help("Signal shifted by the same interval in the other direction.");
    Output centre =
        audioOut("Centre").help("Unshifted signal delayed by half a sweep plus two samples.");
    Output phase =
        phaseOut("Phase").help("First read head's sweep, running backwards for upward shifts.");

    struct Lane {
        DelayLine raw;
        DelayLine low;
        Biquad first;
        Biquad second;
        Trigger sync;
        double a = 0.0;
        double b = 0.0;
        int counter = 0;

        double pair(double position, double length, bool up) {
            double other = position < 0.5 ? position + 0.5 : position - 0.5;
            double d = 2.0 + position * length;
            double e = 2.0 + other * length;
            double w = 0.5 - 0.5 * cos(twoPi * position);
            if (up) return w * low.read(d) + (1.0 - w) * low.read(e);
            return w * raw.read(d) + (1.0 - w) * raw.read(e);
        }
    };
    Array<Lane, 16> lanes;

    void prepare() {
        int n = ceilToInt(0.06 * sampleRate()) + 3;
        for (auto& lane : lanes) {
            lane.raw.prepare(n);
            lane.low.prepare(n);
        }
    }

    void process(int frames) {
        double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = lanes[c];
            for (int i = 0; i < frames; ++i) {
                double oct = tune.at(i, c) / 12.0 + fine.at(i, c) / 1200.0 + shift[c][i];
                double speed = exp2(clamp(oct, -2.0, 2.0));
                double faster = max(speed, 1.0 / speed);
                // Only the head reading faster needs the anti-alias filter.
                // The pair shares one filtered tape and an untouched original.
                if (v.counter == 0) {
                    double cutoff = 0.445 * sr / faster;
                    v.first.lowpass(cutoff, 0.5411961);
                    v.second.lowpass(cutoff, 1.306563);
                }
                v.counter = (v.counter + 1) % 16;
                double x = in[c][i];
                double filtered = v.second.process(v.first.process(x));
                v.raw.push(x);
                v.low.push(lerp(x, filtered, min(1.0, 4.0 * (faster - 1.0))));

                double length = window.at(i, c) * sr * 0.001;
                if (root.connected()) {
                    double hz = max(34.0, 261.6255653005986 * exp2(clamp(root[c][i], -12.0, 8.0)));
                    double cycles = clamp(round(length * hz / (2.0 * sr)), 1.0, floor(0.03 * hz));
                    length = 2.0 * sr * cycles / hz;
                }
                if (v.sync.rose(reset[c][i])) {
                    v.a = 0.0;
                    v.b = 0.0;
                }
                double dry = v.raw.read(2.0 + 0.5 * length);
                double amount = mix.at(i, c);
                centre[c][i] = dry;
                phase[c][i] = v.a;
                out[c][i] = (1.0 - amount) * dry + amount * v.pair(v.a, length, speed > 1.0);
                twin[c][i] = (1.0 - amount) * dry + amount * v.pair(v.b, length, speed < 1.0);
                v.a += (1.0 - speed) / length;
                v.b += (1.0 - 1.0 / speed) / length;
                v.a -= floor(v.a);
                v.b -= floor(v.b);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Two neighbours").set(tune, 0).set(fine, 13).set(window, 16).set(mix, 57);
        p.add("Octave choir").set(tune, 12).set(window, 54).set(mix, 62);
        p.add("Low answer").set(tune, -5).set(fine, -3).set(window, 27);
    }
};

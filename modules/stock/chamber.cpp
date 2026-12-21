// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Chamber : Module {
    static constexpr ModuleInfo info = {
        .name = "Chamber",
        .id = "com.suppleaudio.rack.chamber",
        .vendor = "Supple Audio",
        .description =
            "Grow a stereo reverb from eight circulating paths and hold its tail with a gate.",
        .tags = {"space", "reverb", "stereo", "freeze"}};

    Param predelay = milliseconds("Lead", 0, 150, 17)
                         .in("Room")
                         .smoothed(24)
                         .help("Time in ms before sound enters the room.");
    Param size = percent("Size", 100, 35, 200)
                     .in("Room")
                     .smoothed(70)
                     .help("Path lengths relative to a medium room. Moving Size bends the tail.");
    Param drift = milliseconds("Drift", 0, 1, 0.21)
                      .in("Room")
                      .smoothed(36)
                      .help("Depth of the slow independent sweeps in ms.");
    Param decay = milliseconds("Decay", 120, 18000, 2350)
                      .in("Tail")
                      .smoothed(36)
                      .help("Approximate time in ms for the lows to fall by 60 dB.");
    Param air = frequency("Air", 450, 20000, 6800)
                    .in("Tail")
                    .smoothed(24)
                    .help("Low pass on each pass in Hz. Turn down for a darker tail.");
    Param mix =
        percent("Mix", 31).in("Tail").smoothed(12).help("Blend from direct sound to reverb alone.");

    Input inL = audioIn("In L").help("Left input. Each audio jack averages its channels.");
    Input inR = audioIn("In R").help("Right input, or In L when empty. Controls use channel 1.");
    Input hold = gateIn("Hold").help(
        "Close the room to new sounds and sustain the current tail while high.");
    Output outL = audioOut("Out L").help("Left mix.");
    Output outR = audioOut("Out R").help("Right mix.");
    Output tail = unipolarOut("Tail").help("Peak envelope of the stereo return before Mix.");

    struct Entry {
        DelayLine lead;
        Array<DelayLine, 3> scatter;
        Array<int, 3> lengths;

        void init(double sr, int a, int b, int c) {
            lead.prepare(ceilToInt(0.15 * sr));
            lengths[0] = roundToInt(a * sr / 48000.0);
            lengths[1] = roundToInt(b * sr / 48000.0);
            lengths[2] = roundToInt(c * sr / 48000.0);
            for (int j = 0; j < 3; ++j) scatter[j].prepare(lengths[j]);
        }

        double diffuse(double x, double time) {
            lead.push(x);
            double y = lead.read(time);
            for (int j = 0; j < 3; ++j) {
                double u = scatter[j].read(lengths[j] - 1);
                double g = j == 1 ? -0.63 : 0.63;
                double z = u - g * y;
                scatter[j].push(y + g * z);
                y = z;
            }
            return y;
        }
    };

    struct Path {
        DelayLine line;
        double phase = 0.0;
        double length = 0.0;
        double distance = 0.0;
        double step = 0.0;
        double loss = 0.0;
        double drive = 0.0;
        double stopped = 1.0;
        double dark = 0.0;
    };

    Entry left;
    Entry right;
    Array<Path, 8> paths;
    Trigger freeze;
    double held = 0.0;
    double envelope = 0.0;
    double release = 0.0;
    int counter = 0;
    bool first = true;

    void prepare() {
        double sr = sampleRate();
        left.init(sr, 113, 173, 379);
        right.init(sr, 127, 223, 307);
        paths[0].length = 941.0;
        paths[1].length = 1103.0;
        paths[2].length = 1283.0;
        paths[3].length = 1493.0;
        paths[4].length = 1699.0;
        paths[5].length = 1931.0;
        paths[6].length = 2179.0;
        paths[7].length = 2477.0;
        for (int j = 0; j < 8; ++j) {
            auto& p = paths[j];
            p.length *= sr / 48000.0;
            p.phase = (j * 5 % 8) * 0.125;
            p.line.prepare(ceilToInt(2.0 * p.length + 0.001 * sr));
        }
        release = exp(-1.0 / (0.12 * sr));
    }

    // Evaluate slow sweeps every 16 samples from startup and interpolate
    // the distances. Each path loses the same amount per second.
    void plan(int i) {
        double sr = sampleRate();
        double stretch = size.at(i, 0);
        double depth = drift.at(i, 0) * 0.001 * sr;
        double slope = -6.907755278982137 / (decay.at(i, 0) * 0.001 * sr);
        for (int j = 0; j < 8; ++j) {
            auto& p = paths[j];
            double base = stretch * p.length;
            double u = 2.0 * abs(2.0 * p.phase - 1.0) - 1.0;
            double target = base + depth * u * (1.5 - 0.5 * u * u);
            if (first) p.distance = target;
            p.step = (target - p.distance) / 16.0;
            p.phase += (0.137 + 0.071 * j) * 16.0 / sr;
            if (p.phase >= 1.0) p.phase -= 1.0;
            p.loss = exp(slope * base);
            p.drive = 0.46 * sqrt(1.0 - p.loss * p.loss);
        }
        first = false;
    }

    double mono(const Input& jack, int i) {
        int n = max(1, jack.channels());
        double sum = jack[0][i];
        for (int c = 1; c < n; ++c) sum += jack[c][i];
        return sum / n;
    }

    void process(int frames) {
        outL.setChannels(1);
        outR.setChannels(1);
        tail.setChannels(1);
        double sr = sampleRate();
        Array<double, 8> v;
        for (int i = 0; i < frames; ++i) {
            if (counter == 0) plan(i);
            counter = (counter + 1) % 16;
            bool latch = freeze.rose(hold[0][i]);
            double shift = 1.0 / (0.012 * sr);
            held = clamp(held + (freeze.high() ? shift : -shift), 0.0, 1.0);
            double x = mono(inL, i);
            double y = inR.connected() ? mono(inR, i) : x;
            double lead = predelay.at(i, 0) * sr * 0.001;
            double l = left.diffuse(x * (1.0 - held), lead);
            double r = right.diffuse(y * (1.0 - held), lead);
            double k = 1.0 - exp(-twoPi * air.at(i, 0) / sr);
            double wl = 0.0;
            double wr = 0.0;
            for (int j = 0; j < 8; ++j) {
                auto& p = paths[j];
                p.distance += p.step;
                if (latch) p.stopped = round(p.distance);
                // Fixed integer taps, unity gain and no filtering on Hold.
                double u = held < 1.0 ? (1.0 - held) * p.line.read(p.distance - 1.0) : 0.0;
                if (held > 0.0) u += held * p.line.read(p.stopped - 1.0);
                p.dark += k * (u - p.dark);
                v[j] = (1.0 - held) * p.dark * p.loss + held * u;
                double pickup = j < 4 ? u : -u;
                if (j % 2 == 0)
                    wl += pickup;
                else
                    wr += pickup;
            }
            // Eight-way orthogonal butterfly followed by a cyclic permutation.
            for (int span = 1; span <= 4; span *= 2) {
                for (int base = 0; base < 8; base += 2 * span) {
                    for (int j = base; j < base + span; ++j) {
                        double a = v[j];
                        double b = v[j + span];
                        v[j] = a + b;
                        v[j + span] = a - b;
                    }
                }
            }
            for (int j = 0; j < 8; ++j) {
                auto& p = paths[j];
                double input = j % 2 == 0 ? l : r;
                if (j % 4 >= 2) input = -input;
                p.line.push(0.3535533905932738 * v[(j + 3) % 8] + (1.0 - held) * p.drive * input);
            }
            double blend = mix.at(i, 0);
            outL[0][i] = (1.0 - blend) * x + blend * 0.5 * wl;
            outR[0][i] = (1.0 - blend) * y + blend * 0.5 * wr;
            envelope = max(envelope * release, 0.5 * max(abs(wl), abs(wr)));
            tail[0][i] = min(1.0, envelope);
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Wood booth")
            .set(predelay, 3)
            .set(size, 44)
            .set(decay, 580)
            .set(drift, 0.04)
            .set(air, 4200)
            .set(mix, 23);
        p.add("Glass roof")
            .set(predelay, 34)
            .set(size, 145)
            .set(decay, 3800)
            .set(air, 12800)
            .set(mix, 36);
        p.add("Under ice")
            .set(predelay, 62)
            .set(size, 185)
            .set(decay, 11500)
            .set(air, 2400)
            .set(drift, 0.84)
            .set(mix, 67);
    }
};

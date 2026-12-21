// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Equal-power lowpasses logarithmically spaced in frequency give a
// half-order slope when summed. They all hear the same white sample,
// so include their cross terms when matching the RMS of the colors.
struct Spectrum {
    Array<double, 12> pole, feed;
    double pinkGain = 1.0, blueGain = 1.0;

    void build(double rate) {
        const double spacing = log2(0.4 * rate / 12.0) / 11.0;
        for (int i = 0; i < 12; ++i) {
            const double hz = 12.0 * exp2(spacing * i);
            pole[i] = exp(-twoPi * hz / rate);
            feed[i] = sqrt(1.0 - pole[i] * pole[i]);
        }
        double power = 0.0, diffPower = 0.0;
        for (int i = 0; i < 12; ++i) {
            for (int j = 0; j < 12; ++j) {
                const double cross = feed[i] * feed[j] / (1.0 - pole[i] * pole[j]);
                power += cross;
                diffPower += cross * (2.0 - pole[i] - pole[j]);
            }
        }
        pinkGain = 1.0 / sqrt(power);
        blueGain = 1.0 / sqrt(diffPower);
    }
};

struct Strand {
    Random rng;
    Array<double, 12> state;
    double sum = 0.0, white = 0.0, pink = 0.0, red = 0.0;

    void start(int id) {
        rng.seed(id);
        state.fill(0.0);
        sum = 0.0;
        white = 0.0;
    }

    double next(const Spectrum& scale, double tone) {
        const double previous = white;
        white = 0.31 * rng.bipolar();
        double total = 0.0;
        for (int i = 0; i < 12; ++i) {
            state[i] = scale.pole[i] * state[i] + scale.feed[i] * white;
            total += state[i];
        }
        red = state[0];
        pink = total * scale.pinkGain;
        const double blue = (total - sum) * scale.blueGain;
        const double violet = (white - previous) * 0.7071067811865476;
        sum = total;
        if (tone < -1.0) return lerp(red, pink, tone + 2.0);
        if (tone < 0.0) return lerp(pink, white, tone + 1.0);
        if (tone < 1.0) return lerp(white, blue, tone);
        return lerp(blue, violet, tone - 1.0);
    }
};

struct Field {
    Strand a, b;
    Trigger edge;
    int base = 0, pattern = 0;

    void restart(int id) {
        const int start = base + 1299709 * id;
        a.start(start);
        b.start(start + 5237);
        pattern = id;
    }
};

struct Static : Module {
    static constexpr ModuleInfo info = {
        .name = "Static",
        .id = "com.suppleaudio.rack.static",
        .vendor = "Supple Audio",
        .description =
            "Blend five noise colors, link the stereo channels or replay a texture on each gate.",
        .tags = {"source", "noise", "pink", "stereo"}};

    Param color =
        decibels("Color", -6, 6, -3)
            .smoothed(8)
            .help("Approximate dB per octave. Red, pink, white, blue and violet sit 3 dB apart.");
    Param link = percent("Link", 0, -100, 100)
                     .smoothed(8)
                     .help(
                         "Stereo correlation. Zero is independent, +100 is mono and -100 reverses "
                         "polarity.");
    Param pattern =
        integer("Pattern", 0, 999, 0)
            .help("Choose a repeatable noise sequence. Changing it restarts both channels.");

    Input reset = gateIn("Reset").help(
        "Replay the current pattern on a rising edge. Try an audio-rate pulse.");
    Output out = audioOut("Left").help("Left or mono noise with Color applied.");
    Output right = audioOut("Right").help("Second noise stream with Color and Link applied.");
    Output white = audioOut("White").help("Flat spectrum from the left stream.");
    Output pink = audioOut("Pink").help("Roughly equal power per octave from the same stream.");
    Output red =
        audioOut("Red").help("Brown noise from the same stream, with a low corner at 12 Hz.");

    Spectrum scale;
    Array<Field, 16> fields;

    void prepare() {
        scale.build(sampleRate());
        for (int c = 0; c < 16; ++c) {
            fields[c].base = seed() + 7937 * c;
            fields[c].restart(0);
        }
    }

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& v = fields[c];
            for (int i = 0; i < frames; ++i) {
                const int id = roundToInt(pattern.at(i, c));
                if (v.edge.rose(reset[c][i]) || id != v.pattern) v.restart(id);
                const double tilt = color.at(i, c) / 3.0;
                const double corr = link.at(i, c);
                const double l = v.a.next(scale, tilt);
                const double r = v.b.next(scale, tilt);
                out[c][i] = l;
                right[c][i] = l * corr + r * sqrt(max(0.0, 1.0 - corr * corr));
                white[c][i] = v.a.white;
                pink[c][i] = v.a.pink;
                red[c][i] = v.a.red;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Low tide").set(color, -5.5).set(link, 65);
        p.add("Wide air").set(color, 3).set(link, -30);
        p.add("Mono white").set(color, 0).set(link, 100);
    }
};

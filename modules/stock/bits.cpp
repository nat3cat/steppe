// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Latch {
    Trigger clock, reset;
    Random rng;
    double elapsed = 0.0;
    double dry = 0.0, wet = 0.0, residue = 0.0;
    bool first = true;
};

struct Bits : Module {
    static constexpr ModuleInfo info = {
        .name = "Bit Sampler",
        .id = "com.suppleaudio.rack.bits",
        .vendor = "Supple Audio",
        .description = "Crush samples to a clock and listen to the discarded detail on its own.",
        .tags = {"shaper", "bitcrusher", "lofi", "sample-hold"}};

    Param bits = integer("Bits", 2, 16, 6)
                     .help("Signed resolution. Two bits give three steps at -1, zero and 1.");
    Param rate = frequency("Rate", 1, 48000, 12000)
                     .smoothed(4)
                     .help("Samples per second up to the project rate. A Clock cable takes over.");
    Param dither =
        percent("Dither", 0)
            .smoothed(4)
            .help("Triangular noise before rounding, up to one step in either direction.");
    Param feedback =
        percent("Recycle", 0)
            .smoothed(4)
            .help("Add back the last rounding error to shift its energy into the highs.");

    Input in = audioIn("In").help("Audio or CV to sample. Values outside -1 to 1 clip.");
    Input clock = gateIn("Clock").help("Sample on each rising edge instead of using Rate.");
    Input reset =
        gateIn("Reset").help("Sample now, restart the timer and clear the previous error.");
    Output out = audioOut("Out").help("Crushed values held between samples.");
    Output held = audioOut("Held").help("Same clock with the full resolution of the input.");
    Output error = audioOut("Error").help("What rounding removed. Add to Out to recover Held.");

    Array<Latch, 16> voices;

    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].rng.seed(seed() ^ (7919 * (1 + c)));
    }

    void process(int frames) {
        const double sr = sampleRate();
        const bool external = clock.connected();
        for (int c = 0; c < channels(); ++c) {
            Latch& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool start = v.reset.rose(reset[c][i]);
                const bool edge = v.clock.rose(clock[c][i]);
                const bool take = external ? edge : v.first || v.elapsed >= sr;
                if (start || take) {
                    if (start || external || v.first)
                        v.elapsed = 0.0;
                    else
                        v.elapsed -= sr;
                    const double raw = in[c][i];
                    v.dry = isFinite(raw) ? clamp(raw, -1.0, 1.0) : 0.0;
                    const double amount = dither.at(i, c);
                    // A half-step remainder at full feedback can otherwise
                    // alternate forever after the input falls silent.
                    if (start || (v.dry == 0.0 && amount == 0.0)) v.residue = 0.0;
                    const int top = shl(1, roundToInt(bits.at(i, c)) - 1) - 1;
                    const double a = v.rng.next();
                    const double noise = (a - v.rng.next()) * amount;
                    const double sample = clamp(v.dry + feedback.at(i, c) * v.residue, -1.0, 1.0);
                    v.wet = clamp(round(sample * top + noise) / top, -1.0, 1.0);
                    v.residue = sample - v.wet;
                }
                v.first = false;
                if (!external) v.elapsed += min(rate.at(i, c), sr);
                out[c][i] = v.wet;
                held[c][i] = v.dry;
                error[c][i] = v.dry - v.wet;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Pocket sampler").set(bits, 8).set(rate, 11025).set(dither, 65);
        p.add("Cracked glass").set(bits, 4).set(rate, 5300);
        p.add("Thin air").set(bits, 5).set(rate, 24000).set(feedback, 80).set(dither, 45);
    }
};

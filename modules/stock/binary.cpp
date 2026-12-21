// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A gate plugged into a bit overrides just that position in the incoming
// byte. Patching no bits is an ADC. Patching all of them is a DAC.
struct Binary : Module {
    static constexpr ModuleInfo info = {
        .name = "Bit Exchange",
        .id = "com.suppleaudio.rack.binary",
        .vendor = "Supple Audio",
        .description =
            "Turn CV into eight gates, replace individual bits and play the result as CV.",
        .tags = {"logic", "binary", "utility", "gate"}};

    Param word =
        integer("Byte", 0, 255, 0)
            .help("Starting number when CV is empty. Bit 1 has weight 1, bit 8 has weight 128.");
    Param mask = integer("Invert", 0, 255, 0)
                     .help("Flip the bits set in this number after applying gate overrides.");
    Param gray =
        toggle("Gray", false)
            .help("Encode and decode in Gray code so adjacent CV steps change just one gate.");
    Input in =
        unipolarIn("CV").help("Zero to one maps to the nearest of 256 levels. Overrides Byte.");
    Input clock =
        gateIn("Clock").help("Latch all inputs on a rise. With no cable, update every frame.");
    Inputs<8> pin =
        gateIn("In").help("Override this bit with a gate, least significant on the left.");
    Outputs<8> bits =
        gateOut("Bit").help("A bit of the resulting word. Least significant on the left.");
    Output out = unipolarOut("CV").help("Result divided by 255, after Gray decoding when enabled.");
    Output count = unipolarOut("Count").help("Fraction of the eight output gates that are high.");

    struct State {
        Trigger tick;
        Array<Trigger, 8> inputs;
        int byte = 0;
        double cv = 0.0;
    };
    Array<State, 16> states;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = states[c];
            for (int i = 0; i < frames; ++i) {
                const bool updateNow = s.tick.rose(clock[c][i]) || !clock.connected();
                for (int k = 0; k < 8; ++k) s.inputs[k].rose(pin[k][c][i]);
                if (updateNow) {
                    int v = in.connected() ? roundToInt(255.0 * clamp(in[c][i], 0.0, 1.0))
                                           : roundToInt(word.at(i, c));
                    if (gray.on()) v = v ^ shr(v, 1);
                    for (int k = 0; k < 8; ++k)
                        if (pin[k].connected()) {
                            const int b = shl(1, k);
                            v = s.inputs[k].high() ? v | b : v & ~b;
                        }
                    s.byte = v ^ roundToInt(mask.at(i, c));
                    v = s.byte;
                    if (gray.on()) {
                        v = v ^ shr(v, 1);
                        v = v ^ shr(v, 2);
                        v = v ^ shr(v, 4);
                    }
                    s.cv = v / 255.0;
                }
                for (int k = 0; k < 8; ++k) bits[k][c][i] = bit(s.byte, k);
                out[c][i] = s.cv;
                count[c][i] = popcount(s.byte) / 8.0;
            }
        }
    }
    void panel(Panel& p) {
        p.size(336, 196);
        p.knob(word, 44, 58);
        p.knob(mask, 100, 58);
        p.toggle(gray, 135, 48, 42, 20);
        p.input(in, 200, 58);
        p.input(clock, 246, 58);
        p.output(out, 293, 58);
        for (int k = 0; k < 8; ++k) {
            p.input(pin[k], 24 + k * 36, 111);
            p.output(bits[k], 24 + k * 36, 158);
        }
        p.output(count, 312, 158);
    }
};

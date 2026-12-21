// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Both directions share one address. A hard setting preserves pitch
// and gate values. In a scan, independent sends receive the same
// interpolation weights as the corresponding returns.
struct Router : Module {
    static constexpr ModuleInfo info = {
        .name = "Switchboard",
        .id = "com.suppleaudio.rack.router",
        .vendor = "Supple Audio",
        .description = "Select one of four sources and send a second signal to the matching jack.",
        .tags = {"routing", "switch", "multiplexer", "crossfade"}};

    Param first = integer("Start", 1, 4, 1).help("First active jack. Order wraps past jack 4.");
    Param length =
        integer("Length", 1, 4, 4).help("Number of positions before returning to Start.");
    Param smooth = toggle("Scan", false)
                       .help(
                           "Interpolate between positions on Pick. Off switches directly for "
                           "gates or pitch.");
    Input address = unipolarIn("Pick").help(
        "Move from the first position at 0 to the last at 1. Overrides Clock.");
    Input clock =
        gateIn("Clock").help("The first tick plays Start, then advances one position per rise.");
    Input reset = gateIn("Reset").help("Return to Start. The next tick plays Start.");
    Input send = cvIn("Send").normal(1.0).help(
        "Route this signal to the chosen output. Unpatched sends a unit gate.");
    Inputs<4> source = cvIn("In").help("One of four signals to select.");
    Output out = cvOut("Out").help("The selected input or crossfade.");
    Output position =
        unipolarOut("Index").help("Selected position within the active range, from first to last.");
    Outputs<4> dest = cvOut("To").help("Receives Send only when the matching input is selected.");

    struct State {
        int step = -1;
        Trigger edge, home;
    };
    Array<State, 16> states;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = states[c];
            for (int i = 0; i < frames; ++i) {
                const int n = roundToInt(length.at(i, c));
                if (s.home.rose(reset[c][i])) s.step = -1;
                if (s.edge.rose(clock[c][i])) s.step = imod(s.step + 1, n);
                double t = address.connected() ? clamp(address[c][i], 0.0, 1.0) * (n - 1)
                                               : imod(max(0, s.step), n);
                if (!smooth.on()) t = round(t);
                const int offset = roundToInt(first.at(i, c)) - 1;
                const int a = imod(floorToInt(t) + offset, 4);
                const int b = imod(a + 1, 4);
                const double w = t - floor(t);
                out[c][i] = lerp(source[a][c][i], source[b][c][i], w);
                for (int k = 0; k < 4; ++k)
                    dest[k][c][i] = send[c][i] * (k == a ? 1.0 - w : k == b ? w : 0.0);
                position[c][i] = t / max(1, n - 1);
            }
        }
    }
    void panel(Panel& p) {
        p.size(222, 245);
        p.knob(first, 43, 55);
        p.knob(length, 95, 55);
        p.toggle(smooth, 132, 44, 59, 22);
        for (int k = 0; k < 4; ++k) {
            p.input(source[k], 39 + 48 * k, 119);
            p.output(dest[k], 39 + 48 * k, 161);
        }
        p.input(address, 21, 211);
        p.input(clock, 57, 211);
        p.input(reset, 93, 211);
        p.input(send, 129, 211);
        p.output(out, 165, 211);
        p.output(position, 201, 211);
    }
};

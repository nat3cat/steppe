// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Unpack : Module {
    static constexpr ModuleInfo info = {
        .name = "Unpack",
        .id = "com.suppleaudio.rack.unpack",
        .vendor = "Supple Audio",
        .description = "Separate the first eight voices and pass the rest to another Unpack.",
        .tags = {"poly", "routing", "utility", "split"}};

    Input in = cvIn("Poly").help("Any poly cable. A single input appears only on Out 1.");
    Outputs<8> out = cvOut("Out").help("One mono signal, zero when its voice is missing.");
    Output more =
        cvOut("More").help("Channels 9 through 16, or a silent mono signal when there are none.");
    Output width =
        unipolarOut("Count").help("Input channel count divided by 16. Zero without a cable.");

    void process(int frames) {
        const int n = in.channels();
        width.setChannels(1);
        more.setChannels(max(1, n - 8));
        for (int k = 0; k < 8; ++k) {
            out[k].setChannels(1);
            if (k < n)
                for (int i = 0; i < frames; ++i) out[k][0][i] = in[k][i];
        }
        for (int i = 0; i < frames; ++i) {
            width[0][i] = n / 16.0;
            for (int k = 8; k < n; ++k) more[k - 8][i] = in[k][i];
        }
    }
    void panel(Panel& p) {
        p.size(184, 176);
        p.input(in, 29, 48);
        p.output(more, 92, 48);
        p.output(width, 155, 48);
        for (int k = 0; k < 8; ++k) p.output(out[k], 29 + 42 * imod(k, 4), 98 + 44 * (k / 4));
    }
};

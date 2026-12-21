// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Pack : Module {
    static constexpr ModuleInfo info = {
        .name = "Pack",
        .id = "com.suppleaudio.rack.pack",
        .vendor = "Supple Audio",
        .description = "Join eight separate signals as voices, with room for a second bank.",
        .tags = {"poly", "routing", "utility", "merge"}};

    Inputs<8> in = cvIn("In").help(
        "First channel becomes this voice. Gaps below the highest patched input are silent.");
    Input more = cvIn("More").help(
        "Connect a second Pack here to place up to eight additional voices at positions 9 through "
        "16.");
    Output out = cvOut("Poly").help(
        "One cable through the last patched jack, keeping empty positions as zero.");
    Output lanes = unipolarOut("Index").help(
        "A matching poly ramp from 0 on the first voice to 1 on the last, or 0 for one voice.");

    void process(int frames) {
        int n = 1;
        for (int k = 0; k < 8; ++k)
            if (in[k].connected()) n = k + 1;
        if (more.connected()) n = 8 + min(8, more.channels());
        out.setChannels(n);
        lanes.setChannels(n);
        for (int c = 0; c < n; ++c)
            for (int i = 0; i < frames; ++i) {
                out[c][i] = c < 8 ? in[c][0][i] : more[c - 8][i];
                lanes[c][i] = 1.0 * c / max(1, n - 1);
            }
    }
    void panel(Panel& p) {
        p.size(184, 176);
        for (int k = 0; k < 8; ++k) p.input(in[k], 29 + 42 * imod(k, 4), 48 + 44 * (k / 4));
        p.input(more, 29, 142);
        p.output(out, 92, 142);
        p.output(lanes, 155, 142);
    }
};

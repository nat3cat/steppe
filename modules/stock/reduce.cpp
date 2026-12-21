// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Reduce : Module {
    static constexpr ModuleInfo info = {
        .name = "Gather",
        .id = "com.suppleaudio.rack.reduce",
        .vendor = "Supple Audio",
        .description = "Extract peaks, sums or one selected voice from a polyphonic cable.",
        .tags = {"poly", "utility", "math", "mixer"}};

    Param voice = integer("Pick", 1, 16, 1)
                      .help("Voice to listen to, numbered from 1. A missing voice is silent.");
    Input in = cvIn("In").help("A polyphonic signal. All results are mono.");
    Input select = unipolarIn("Index").help(
        "Pick a voice with 0 to 1, from first to last. Overrides Pick. Connect Peak from another "
        "Gather.");
    Output out =
        cvOut("Pick").help("Selected channel, useful for following a voice's pitch or velocity.");
    Output sum = cvOut("Sum").help("Sum without compensation, as at a rack output.");
    Output mean = cvOut("Mean").help("Sum divided by the actual number of input channels.");
    Output low = cvOut("Min").help("Smallest value, useful for the bass note of a chord.");
    Output high = cvOut("Max").help("Largest value, useful for combining gates.");
    Output winner = unipolarOut("Peak").help(
        "Index of the largest absolute magnitude. Ties favor the first. Zero to one from first to "
        "last.");
    Output energy =
        unipolarOut("RMS").help("Root mean square across the channels at this instant.");

    void process(int frames) {
        out.setChannels(1);
        sum.setChannels(1);
        mean.setChannels(1);
        low.setChannels(1);
        high.setChannels(1);
        winner.setChannels(1);
        energy.setChannels(1);
        const int n = max(1, in.channels());
        for (int i = 0; i < frames; ++i) {
            double lo = in[0][i], hi = lo, peak = -1.0, total = 0.0, squares = 0.0;
            int index = 0;
            for (int c = 0; c < n; ++c) {
                const double x = in[c][i];
                if (abs(x) > peak) {
                    peak = abs(x);
                    index = c;
                }
                lo = min(lo, x);
                hi = max(hi, x);
                total += x;
                squares += x * x;
            }
            const int p = select.connected() ? roundToInt(clamp(select[0][i], 0.0, 1.0) * (n - 1))
                                             : roundToInt(voice.at(i, 0)) - 1;
            out[0][i] = p < n ? in[p][i] : 0.0;
            sum[0][i] = total;
            mean[0][i] = total / n;
            low[0][i] = lo;
            high[0][i] = hi;
            winner[0][i] = 1.0 * index / max(1, n - 1);
            energy[0][i] = sqrt(squares / n);
        }
    }
};

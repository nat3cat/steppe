// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Universal arithmetic is also useful inside feedback paths. Only the
// quotient has a guard range, to keep a moving denominator well defined.
struct Algebra : Module {
    static constexpr ModuleInfo info = {
        .name = "Arithmetic",
        .id = "com.suppleaudio.rack.algebra",
        .vendor = "Supple Audio",
        .description =
            "Calculate with any two signals, from ring modulation to envelopes in parallel.",
        .tags = {"utility", "math", "multiply"}};

    Input a = cvIn("A").help("First operand, an audio signal or a voltage.");
    Input b = cvIn("B").help("Second operand. Leave empty to compare A with zero.");
    Output sum = cvOut("A+B").help("A plus B.");
    Output delta = cvOut("A-B").help("A minus B.");
    Output product = cvOut("A x B").help("Multiply with sign, also called ring modulation.");
    Output quotient = cvOut("A/B").help(
        "Divide A by B. Zero divisor gives zero, with results limited to plus or minus 64.");
    Output lower = cvOut("Min").help("The lesser signal at this instant.");
    Output upper = cvOut("Max").help("The greater signal at this instant.");
    Output distance = unipolarOut("Gap").help("Absolute distance between A and B.");
    Output mean = cvOut("Mean").help("Half their sum. Use for a unity crossfade at the midpoint.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double x = a[c][i], y = b[c][i];
                sum[c][i] = x + y;
                delta[c][i] = x - y;
                product[c][i] = x * y;
                quotient[c][i] = y == 0.0 ? 0.0 : clamp(x / y, -64.0, 64.0);
                lower[c][i] = min(x, y);
                upper[c][i] = max(x, y);
                distance[c][i] = abs(x - y);
                mean[c][i] = 0.5 * (x + y);
            }
    }
};

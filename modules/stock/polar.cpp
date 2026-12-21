// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A phase signal alone traces a unit circle. Driving X and Y with an
// audio pair turns the same operation into an orthogonal stereo rotation.
struct Polar : Module {
    static constexpr ModuleInfo info = {
        .name = "Polar",
        .id = "com.suppleaudio.rack.polar",
        .vendor = "Supple Audio",
        .description = "Rotate two signals and convert between a pair of coordinates and phase.",
        .tags = {"utility", "math", "phase", "stereo"}};

    Param angle = degrees("Angle", -360, 360, 0)
                      .smoothed(5)
                      .help("Counterclockwise rotation added to the Phase input.");
    Input x = cvIn("X").normal(1.0).help("First coordinate or radius. Defaults to 1 for a circle.");
    Input y = cvIn("Y").help("Second coordinate. Defaults to 0.");
    Input phase = phaseIn("Phase").help(
        "One unit rotates a full turn. Patch only this jack to turn a phase into cosine and sine.");
    Output real = cvOut("X").help("Horizontal component after rotation.");
    Output imag = cvOut("Y").help("Vertical component after rotation.");
    Output radius =
        unipolarOut("Radius").help("Distance from zero, unchanged by rotation. Can exceed one.");
    Output turn =
        phaseOut("Angle").help("Direction after rotation in turns. A zero vector reports zero.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double a = x[c][i], b = y[c][i];
                const double p = phase[c][i] + angle.at(i, c) / 360.0;
                const double u = cos(twoPi * p), v = sin(twoPi * p);
                const double theta = a == 0.0 && b == 0.0 ? 0.0 : atan2(b, a) / twoPi + p;
                real[c][i] = a * u - b * v;
                imag[c][i] = a * v + b * u;
                radius[c][i] = hypot(a, b);
                turn[c][i] = theta - floor(theta);
            }
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The tuned desks. All pitches here are sounding pitches.

// Two coupled poles. Radiation from the short-lived one initially
// opposes the bar. The lower the pipe the longer it takes to fill.
void pipe(Body& b, double level, double t60, double fill, double cancellation) {
    const double f = b.fundamental;
    b.mode(f, level, t60);
    b.mode(f * 1.0014, -cancellation * level, kLogThousand / (kLogThousand / t60 + 1.0 / fill),
           true);
}

void woodenBar(Body& b, bool xylo) {
    const double f = b.fundamental;
    const double x = b.position * 0.32;
    // The collision overlaps alternate symmetric and antisymmetric
    // bending modes. The centre of a bar is a node of the second.
    const double first = 0.19 + 0.81 * abs(cos(1.81 * pi * x));
    const double second = sin(2.50 * pi * x);
    const double third = cos(3.50 * pi * x);
    const double fourth = sin(4.50 * pi * x);
    const double fifth = cos(4.74 * pi * x);
    const double force = b.strength;
    const double hardness = b.hardness;
    const double stiffness = exp2(1.68 * (hardness - 0.5) + 1.05 * (force - 0.9));
    const double cutoff = (xylo ? 3500.0 : 1860.0) * stiffness;
    // The deep scoop under the bass bars moves their low bending
    // frequencies furthest from those of a rectangular beam.
    const double treble = clamp((f - (xylo ? 980.0 : 520.0)) / (xylo ? 920.0 : 870.0), 0.0, 1.0);
    const double r2 = xylo ? lerp(3.008, 2.76, treble) : lerp(4.011, 3.02, treble);
    const double r3 =
        xylo ? clamp(7.66 - 0.00194 * f, 5.36, 6.96) : clamp(11.15 - 0.0057 * f, 5.4, 10.08);
    const double r4 = xylo ? 11.36 : clamp(21.0 - 0.015 * f, 10.3, 19.4);
    const double r5 = xylo ? 16.80 : 30.65;
    const double brilliance = clamp(0.42 + force * 0.48 + 0.45 * (hardness - 0.5), 0.2, 1.3);
    const double low = clamp((f - 118.0) / 214.0, 0.0, 1.0);
    const double a2 = second *
                      (xylo ? (0.73 + 3.68 * exp(-square((f - 1490.0) / 341.0)))
                            : lerp(0.24, 2.75, low * low * low)) *
                      b.contact(r2 * f, cutoff) * brilliance;
    const double a3 = third * (xylo ? (1.3 + 7.2 * clamp((807.0 - f) / 239.0, 0.0, 1.0)) : 5.3) *
                      b.contact(r3 * f, cutoff) * brilliance;
    const double a4 = fourth * (xylo ? 3.98 : 4.11) * b.contact(r4 * f, cutoff) * brilliance;
    const double a5 = fifth * 6.80 * b.contact(r5 * f, cutoff) * brilliance;
    // Below the lowest pipe cut-off, air and bar take longer to
    // exchange their energy. More of the note arrives after the knock.
    const double bass = 1.0 / (1.0 + square(square(f / 118.0)));
    const double fundamental = first * (xylo ? 0.88 : (1.16 + 1.48 * bass));
    const double resonance = xylo ? 60.0 / (5.65 + 0.042 * f) : 60.0 / (10.7 + 0.000049 * f * f);
    const double fill =
        xylo ? clamp(5500.0 / (f * f), 0.00055, 0.027) : clamp(2190.0 / (f * f), 0.00051, 0.188);
    const double gain =
        1.0 / sqrt(0.75 + 0.89 * (square(a2) + square(a3) + square(a4) + square(a5)));
    b.impact *= (xylo ? 0.72 : 0.66) * gain;
    b.collision((xylo ? 0.0014 : 0.0029) / (0.45 + hardness), xylo ? 0.36 : 0.54);
    pipe(b, fundamental, resonance, fill, xylo ? 0.72 : 0.87 + 0.10 * bass);
    b.mode(f * r2, a2, 60.0 / (37.0 + (xylo ? 0.039 : 0.050) * f * r2));
    b.mode(f * r3, -a3, 60.0 / (54.0 + (xylo ? 0.048 : 0.067) * f * r3));
    b.mode(f * r4, -a4, 60.0 / (55.0 + 0.080 * f * r4));
    b.mode(f * r5, a5, 60.0 / (96.0 + 0.067 * f * r5));

    // A short torsional response to an off-axis blow, and the sound of
    // the mallet and the frame, which need not track the bar's pitch.
    b.mode(f * (xylo ? 1.74 : 2.83), (xylo ? 0.060 : 0.126) * second * brilliance, 0.14);
    if (!xylo) b.mode(f * 1.009, -0.081 * first * (1.0 - low), 1.67);
    const double knock = (0.060 + 0.100 * hardness) * (0.52 + 0.59 * force);
    b.band((xylo ? 2300.0 : 1060.0) * (0.7 + 0.6 * hardness), 1.42, knock, 0.00022, 0.026);
    b.band(xylo ? 6700.0 : 3150.0, 1.43, knock * (xylo ? 0.97 : 0.47) * brilliance, 0.00035, 0.041);
    b.band(165.0, 1.65, xylo ? 0.021 : 0.043, 0.001, 0.128);
}

void steelBar(Body& b) {
    const double f = b.fundamental;
    const double x = b.position * 0.31;
    const double r2 = 2.644 + 0.42 * exp((680.0 - f) / 1170.0);
    const double r3 = 5.16 + 0.58 * exp((700.0 - f) / 1060.0);
    const double cutoff = 7340.0 * exp2((b.hardness - 0.5) * 1.74 + (b.strength - 0.78) * 1.23);
    const double lower = clamp((f - 760.0) / 1100.0, 0.0, 1.0);
    const double a1 =
        0.156 + 0.13 * abs(cos(1.8 * pi * x)) + 0.22 * exp(-square((f - 1000.0) / 297.0));
    const double a2 = lerp(0.63, 2.22, lower) * sin(2.5 * pi * x) * b.contact(f * r2, cutoff);
    const double a3 = lerp(2.88, 2.17, lower) * cos(3.5 * pi * x) * b.contact(f * r3, cutoff);
    const double a4 = 1.08 * sin(4.5 * pi * x) * b.contact(f * 8.93, cutoff);
    b.impact *= 0.55 / sqrt(0.23 + a2 * a2 + a3 * a3 + a4 * a4);
    b.collision(0.00129 - 0.00074 * b.hardness, 0.34);
    const double sustain = 60.0 / (5.9 + 0.00000154 * f * f);
    pipe(b, a1, sustain, 0.008, 0.58);
    // The other polarisation stays close enough to beat against it.
    b.mode(f * 0.99976, -0.11 * a1, 0.78 * sustain);
    b.mode(f * r2, a2, 60.0 / (17.0 + 0.0000028 * square(r2 * f)));
    b.mode(f * r3, -a3, 60.0 / (36.0 + 0.00000187 * square(r3 * f)));
    b.mode(f * 8.93, -a4, 0.65);
    b.mode(f * 9.62, 0.39 * b.contact(f * 9.62, cutoff), 0.35);
    b.mode(f * 3.64, 0.080 * b.contact(f * 3.64, cutoff), 0.48);
    b.band(8250.0, 1.26, 0.092 * (0.35 + b.hardness), 0.0002, 0.033);
    b.band(1220.0, 0.79, 0.021, 0.0002, 0.042);
}

void chime(Body& b) {
    const double f = b.fundamental;
    // A free tube bends in both planes. Rotary inertia and shear compress
    // the ladder at the top. Tune the fourth mode to the octave so modes
    // four, five and six suggest the pitch of the absent fundamental.
    const double shear = 0.0000094 * f;
    const double factor = (2.0 * f / 20.25) * sqrt(1.0 + 20.25 * shear);
    const double corner = clamp(4420.0 - 3.14 * f, 1870.0, 3420.0) *
                          exp2(1.45 * (b.hardness - 0.5) + 0.94 * (b.strength - 0.87));
    const double nearEnd = 0.004 + 0.045 * b.position;
    b.impact *= clamp(0.258 * sqrt(f / 385.0), 0.15, 0.36);
    b.collision(0.0043 - 0.0021 * b.hardness, 0.55);
    b.plate.start(b.rate, 0.26 * sqrt(b.ring), 0.61, 0.08);
    for (int n = 2; n <= 13; ++n) {
        const double root = n + 0.5;
        const double fMode = factor * root * root / sqrt(1.0 + shear * root * root);
        // In a low mode the opposing walls of the tube move together
        // and very little sound escapes between them.
        const double radiation = square(fMode) / (square(fMode) + square(1030.0));
        const double point = 0.24 + 0.76 * cos(pi * nearEnd * root);
        const double signAtMic = (n % 4 < 2) ? 1.0 : -1.0;
        const double leak = min(1.0, 0.19 + 0.81 * pow(root / 4.5, 3.0));
        const double g = signAtMic * radiation * leak * point * b.contact(fMode, corner);
        const double t60 = 60.0 / (2.16 + 2.09 * pow(fMode * 0.001, 3.17));
        b.mode(fMode, g, t60);
        if (n <= 8) b.mode(fMode + 0.00031 * fMode + 0.12, g * 0.28, t60 * 0.84);
    }
    b.band(1920.0, 1.58, 0.48, 0.00042, 0.059);
    b.band(4450.0, 1.31, 0.47 * (b.hardness + 0.28), 0.00011, 0.034);
    b.band(7320.0, 1.65, 0.214 * b.hardness, 0.00014, 0.066);
}

void kettle(Body& b) {
    const double f = b.fundamental;
    const double treble = clamp((f - 95.0) / 100.0, 0.0, 1.0);
    const double r = 0.34 + 0.60 * sqrt(b.position);
    const double forte = pow(b.strength, 2.6);
    const double contact = 0.24 + b.hardness * 0.93;
    const double high = forte * contact * b.strength;
    const double felt = b.rolling ? 1.47 : 1.0;
    const double life = lerp(4.12, 2.36, treble) * (1.0 - 0.21 * treble * square(1.0 - b.strength));
    b.collision(felt * (0.0136 - 0.0042 * b.strength) / (0.69 + 0.53 * b.hardness), 0.89);
    b.soften(590.0 + f * 3.37 + 2940.0 * high + (b.rolling ? 235.0 : 0.0));
    b.plate.start(b.rate, 0.82 * sqrt(b.ring), b.rolling ? 0.71 : 0.52, b.rolling ? 0.34 : 0.24);
    b.delay += b.stick * (b.rolling ? 0.217 : 0.081);
    b.impact *= 0.50 / (1.0 + 0.42 * high);
    b.stretch((0.002 + 0.069 * high) * (0.86 + 0.44 * treble), 0.057);

    // The central mode moves air in the closed kettle. The first
    // diametral mode supplies the note. Its two polarisations decay at
    // different rates and their frequencies separate under uneven tension.
    const double centre = 1.0 - r * r;
    const double main = r * centre * 2.78;
    b.mode(f * (0.665 + 0.12 * treble), centre * (0.091 + 0.82 * treble * treble), life * 0.46);
    b.mode(f, (b.rolling ? 0.367 : 0.34) * main, life);
    b.mode(f * 0.979, (b.rolling ? 0.53 : 0.93) * main, b.rolling ? 0.51 : 0.37);
    b.mode(f * 1.019, 0.165 * main * b.stick, life * 0.63);
    b.mode(f * 0.831, centre * (0.11 + 0.21 * high), 0.79);
    if (b.rolling) b.mode(f * 1.043, -0.151 * main * b.stick, 0.92);

    // Air loading brings the next diametral modes close to 3:2 and
    // 4:2. Their radial maxima move towards the rim as order increases.
    const double edge = b.rolling ? (0.072 + 0.35 * square(treble)) * (1.0 - b.strength) : 0.0;
    double radial = main;
    const double cutoff = f * (2.08 + 5.9 * high + 2.15 * b.hardness);
    for (int i = 1; i <= 7; ++i) {
        radial *= r * (1.15 + 0.24 / i);
        const double hz = f * (1.0 + i * (0.506 - 0.0126 * i));
        const double amount =
            i == 1 ? 0.048 + edge + (b.rolling ? 0.306 : 0.43) * pow(b.strength, 1.76) * contact
                   : (0.023 + 0.45 * high) * (i == 2 ? 1.0 : 0.77);
        const double a = amount * radial * b.contact(hz, cutoff);
        const double polarity = (i % 2 == 0 ? b.stick : 1.0) * (i % 4 < 2 ? 1.0 : -1.0);
        b.mode(hz, polarity * a, life * (i == 1 ? 1.49 : 0.98 - i * 0.081));
        if (i > 1) b.mode(hz * (0.942 + i * 0.006), -0.67 * a, life * 0.46);
    }
    b.mode(f * 1.643,
           main * (0.044 + 0.91 * edge * square(treble) + high * (b.rolling ? 0.32 : 0.23)), 0.73);
    b.mode(f * 2.195, -main * (0.022 + 0.19 * high) * b.stick, 1.42);
    b.mode(f * 3.285, centre * (0.026 + 0.50 * high), 1.57);
    b.mode(f * 4.329, -0.268 * high, 1.08);
    b.mode(f * 5.055, -0.263 * high * b.stick, 0.79);
    b.mode(f * 3.63, -0.20 * high, 0.917);
    b.mode(f * 2.61, (0.018 + 0.23 * high) * b.stick, 1.21);
    b.mode(f * 4.014, -0.24 * high, 0.84);
    b.mode(f * 6.19, 0.12 * high, 0.59);
    // Across a roll the diffuse rattle of the head overlaps the next
    // stroke. The long modes still receive each contact separately.
    const double rattle = b.rolling ? 1.94 : 1.0;
    // On a light roll, which fibres first brush the head makes a
    // larger difference than the compression of the whole felt tip.
    const double tuft = b.rolling ? b.noise.bipolar() : 0.0;
    const double brush = b.scatter * (0.43 * b.stick + 1.26 * tuft);
    const double flick = clamp(1.0 + (1.28 - b.strength) * brush, 0.26, 1.94);
    const double brushForce = (0.77 * high + 0.018 + 0.43 * treble * edge) * flick;
    const double tip = b.rolling ? brushForce * (b.first ? 0.68 : 1.0) : high;
    b.band(f * 1.13, b.rolling ? 5.7 : 3.0, b.rolling ? 0.261 : 0.163, 0.0099,
           b.rolling ? 0.97 : 0.53);
    b.band(f * 3.64, 2.8, 0.034 + 0.29 * tip + 0.11 * edge * treble, 0.0067 * felt, 0.52 * felt);
    b.band(f * 6.23, 1.55, 0.009 + 0.306 * tip, 0.0038 * rattle, 0.428 * rattle);
    b.band(1020.0, 2.23, 0.013 + tip * (0.135 + 0.184 * treble), 0.00262 * rattle, 0.32 * rattle);
    b.band(1490.0, 1.98, 0.009 + tip * (0.097 + 0.182 * treble), 0.00138 * rattle, 0.257 * rattle);
    b.band(2410.0, 1.68, 0.006 + tip * (0.081 + 0.146 * treble), 0.00079 * rattle, 0.196 * rattle);
}

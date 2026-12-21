// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A pressure-controlled reed at the end of a cylindrical bore. If A is
// mouth pressure minus twice the incoming pressure wave, the pressure
// drop d solves A = d + u(d), where u is the flow through the opening.
struct Reed {
    double flow = 0.0, integral = 0.0;
    double last = 0.0, opening = 0.0;

    void solve(double pressure, double aperture) {
        if (pressure >= 1.0 || aperture == 0.0) {
            flow = 0.0;
            integral = (4.0 / 15.0) * aperture;
            return;
        }
        // Solve in v = sqrt(abs(d)). The curve is monotone for an
        // aperture below one, including reverse flow. The initial
        // estimate solves the same problem at a fixed reed opening.
        const double a = abs(pressure);
        const double direction = pressure > 0.0 ? 1.0 : -1.0;
        double v = (2.0 * a) / (aperture + sqrt(aperture * aperture + 4.0 * a));
        for (int j = 0; j < 5; ++j) {
            const double delta = direction * v * v;
            const double error = v * v + aperture * v * (1.0 - delta) - a;
            v -= error / (2.0 * v + aperture * (1.0 - 3.0 * delta));
        }
        const double d = direction * v * v;
        flow = direction * aperture * v * (1.0 - d);
        // Integral of u dA = integral of u dd + u^2/2.
        integral = aperture * v * v * v * (2.0 / 3.0 - 0.4 * d) + 0.5 * flow * flow;
    }

    double average(double pressure, double aperture) {
        // Integrate over the actual change of pressure in one frame.
        // If the opening moves, evaluate both endpoints on the new curve.
        if (opening != aperture) solve(last, aperture);
        const double before = flow, area = integral, width = pressure - last;
        solve(pressure, aperture);
        opening = aperture;
        last = pressure;
        if (abs(width) < 0.00001) return 0.5 * (flow + before);
        return (integral - area) / width;
    }
};

struct Bore {
    DelayLine pipe;
    Random rng;
    Trigger gate;
    Reed reed;

    double lastFreq = 0.0, lastTone = 0.0;
    int span = 1;
    double blend = 0.0, delay = 0.0, frac = 0.0;
    double sum = 0.0, area = 0.0;
    double previous = 0.0, breath = 0.0;
    double dc = 0.0, flowDc = 0.0;

    void tune(double f, double tone) {
        if (f == lastFreq && tone == lastTone) return;
        lastFreq = f;
        lastTone = tone;
        const double width = max(1.0, 0.319 / max(3.0 * f, tone));
        span = floorToInt(width);
        blend = width - span;
        // Inversion at the open bell supplies half a cycle. The trip
        // includes one sample for the line and half for the reed average.
        const double trip = 0.5 / f - 1.5;
        delay = floor(trip);
        frac = trip - delay;
    }
    // The bell is a symmetric triangular filter in the delay line.
    // Take second differences of a twice-integrated waveform so its
    // cost is independent of width. Wrap both sums to preserve precision.
    // A difference spans at most 274^2 at 384 kHz and unit input.
    double wrapSum(double x) { return x - 262144.0 * round(x / 262144.0); }
    void send(double x) {
        sum = wrapSum(sum + x);
        area = wrapSum(area + sum);
        pipe.push(area);
    }
    double triangle(double pos, int n, double b) {
        const double a = pipe.read(pos + 1.0 - n);
        const double c = pipe.read(pos + 1.0 + n);
        return wrapSum(a - 2.0 * b + c) / (n * n);
    }
    double tap(double pos) {
        const double center = pipe.read(pos + 1.0);
        const double a = triangle(pos, span, center);
        if (blend > 0.0) return lerp(a, triangle(pos, span + 1, center), blend);
        return a;
    }
    // Cubic Lagrange interpolation sets the remaining fractional delay.
    double reflect(double amount) {
        const double a = tap(delay - 1.0), b = tap(delay);
        const double c = tap(delay + 1.0), d = tap(delay + 2.0);
        const double p = frac, q = 1.0 - frac;
        const double y = (1.0 + p) * (1.0 + q) * (b * q + c * p) * 0.5 -
                         p * q * ((1.0 + q) * a + (1.0 + p) * d) / 6.0;
        return -amount * y;
    }
};

struct Reeds : Module {
    static constexpr ModuleInfo info = {
        .name = "Reed Pipe",
        .id = "com.suppleaudio.rack.reeds",
        .vendor = "Supple Audio",
        .description =
            "Blow a pressure-sensitive reed or feed another sound through the tuned air column.",
        .tags = {"instrument", "wind", "waveguide", "reed"}};

    Param tune = semitones("Tune", -36, 24, 0)
                     .in("Bore")
                     .help("Transpose the pipe in semitones. Range 24 Hz to 16% of sample rate.");
    Param tone = frequency("Bell", 450, 18000, 4700)
                     .smoothed(5)
                     .in("Bore")
                     .help("Reflection cutoff in Hz, at least three times the played frequency.");
    Param loss = percent("Loss", 23)
                     .smoothed(4)
                     .in("Bore")
                     .help("Energy lost to the bell. Higher loss needs more wind to start a note.");
    Param pressure =
        percent("Blow", 57, 0, 115)
            .smoothed(5)
            .in("Mouth")
            .help("Mouth pressure. Start around 50%. Excess pressure closes the reed.");
    Param opening = percent("Opening", 58)
                        .smoothed(5)
                        .in("Mouth")
                        .help("Airflow through the reed. Zero leaves just the passive pipe.");
    Param attack = milliseconds("Attack", 0.5, 160, 6)
                       .in("Mouth")
                       .help("Breath response time in ms. Use a short attack for tongued notes.");
    Param air = percent("Air", 8).smoothed(4).in("Mouth").help(
        "Amount of turbulent noise carried by the breath.");

    Input pitch = pitchIn("Pitch").help("Octaves from C4 before Tune.");
    Input gate =
        gateIn("Gate").help("Blow while high. Breath works on its own if Gate is unpatched.");
    Input breath = unipolarIn("Breath").normal(1.0).help(
        "Continuous blowing strength. Normally 1 with Gate, silent if neither is patched.");
    Input in = audioIn("In").help("Inject sound into the bore, with or without breath.");
    Output out = audioOut("Out").help("Air pressure at the reed, with DC removed.");
    Output flow = audioOut("Flow").help("Changing airflow through the reed alone.");
    Output wind = unipolarOut("Wind").help("Breath envelope before the Blow control.");

    Array<Bore, 16> bores;
    double dcStep = 0.0;

    void prepare() {
        const int length = ceilToInt(sampleRate() / 46.0) + 4;
        for (int c = 0; c < 16; ++c) {
            bores[c].pipe.prepare(length);
            bores[c].rng.seed(seed() + 1069 * c);
        }
        dcStep = 1.0 - exp(-twoPi * 16.0 / sampleRate());
    }

    void process(int frames) {
        const double sr = sampleRate();
        const bool gated = gate.connected();
        const bool blown = breath.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = bores[c];
            for (int i = 0; i < frames; ++i) {
                v.gate.rose(gate[c][i]);
                const bool active = gated ? v.gate.high() : blown;
                const double target = active ? clamp(breath[c][i], 0.0, 1.0) : 0.0;
                const double speed = 1.0 - exp(-1000.0 / (sr * attack.at(i, c)));
                v.breath += (target - v.breath) * speed;
                if (v.breath < 1e-9) v.breath = 0.0;

                const double oct = pitch[c][i] + tune.at(i, c) / 12.0;
                const double f =
                    clamp(261.6255653005986 * exp2(clamp(oct, -24.0, 16.0)), 24.0, 0.16 * sr);
                v.tune(f / sr, tone.at(i, c) / sr);
                const double incident = v.reflect(0.993 - 0.18 * loss.at(i, c));
                const double turbulence = air.at(i, c);
                const double noise = v.rng.bipolar() * turbulence;
                const double mouth = v.breath * pressure.at(i, c) * (1.0 + 0.1 * noise);
                const double size = 0.78 * opening.at(i, c) * min(1.0, v.breath * 5.0);
                // At the peak of the flow curve a pressure fluctuation
                // alone barely disturbs the reed. Let an airy jet vary
                // the flow itself, falling silent when the reed closes.
                const double steady = v.reed.average(mouth - 2.0 * incident, size);
                const double jet = steady * (1.0 + 0.6 * turbulence * noise);
                const double reflected = 0.5 * (incident + v.previous);
                v.previous = incident;
                const double wave =
                    clamp(reflected + jet + 0.14 * clamp(in[c][i], -8.0, 8.0), -1.0, 1.0);
                v.send(wave);
                const double sound = 0.5 * (wave + reflected);
                v.dc += (sound - v.dc) * dcStep;
                v.flowDc += (jet - v.flowDc) * dcStep;
                out[c][i] = sound - v.dc;
                flow[c][i] = jet - v.flowDc;
                wind[c][i] = v.breath;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Hollow pipe").set(pressure, 49).set(opening, 71).set(tone, 2400).set(air, 3);
        p.add("Hard reed").set(pressure, 75).set(opening, 86).set(attack, 1.4).set(tone, 8300);
        p.add("Wind tunnel").set(pressure, 30).set(opening, 62).set(loss, 56).set(air, 98);
    }
};

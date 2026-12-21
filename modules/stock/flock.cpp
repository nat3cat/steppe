// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Coupled phase oscillators. Subtracting an offset before finding the
// average heading lets them settle into a travelling wave as well as unison.
struct Flock : Module {
    static constexpr ModuleInfo info = {
        .name = "Flock",
        .id = "com.suppleaudio.rack.flock",
        .vendor = "Supple Audio",
        .description =
            "Let a group of LFOs drift, pull into unison or settle into a travelling wave.",
        .tags = {"modulation", "lfo", "sync", "coupled"}};

    Param voices = integer("Voices", 2, 16, 6)
                       .in("Group")
                       .help(
                           "Minimum group size, read from channel one at grid lines. Wider cables "
                           "add more members.");
    Param rate = frequency("Rate", 0.01, 20, 0.65)
                     .in("Group")
                     .help("Central speed in Hz. Each channel can have its own rate cable.");
    Param drift =
        percent("Drift", 25)
            .in("Group")
            .help("Space the natural rates evenly in pitch, up to one octave either side at 100%.");
    Param pull = percent("Pull", 38, -100, 100)
                     .in("Interaction")
                     .help(
                         "Positive attracts each member towards the group. Negative makes them "
                         "repel each other.");
    Param space =
        percent("Space", 0)
            .in("Interaction")
            .help(
                "Target spacing. At zero the group seeks unison, at 100% an evenly divided cycle.");
    Param follow =
        percent("Follow", 72)
            .in("Interaction")
            .help("How strongly a connected Guide pulls the group's phase. Zero ignores it.");

    Input guide = phaseIn("Guide").help(
        "A 0 to 1 conductor phase to follow, such as LFO Phase. Space still applies.");
    Input reset = gateIn("Reset").help(
        "A rising edge on channel one scatters the group across half a circle.");
    Output out = cvOut("Out").help("One sine per member on a poly cable, from -1 to 1.");
    Output phase = phaseOut("Phase").help("Position of each member from 0 to 1.");
    Output mean =
        cvOut("Mean").help("The mono average of the sines. Voices cancel when evenly spaced.");
    Output unity = unipolarOut("Unity").help(
        "Mono alignment of the actual phases. One means unison and zero means balance.");

    struct Member {
        double phase = 0.0;
        double horizontal = 0.0;
        double vertical = 0.0;
        bool ready = false;
    };
    Array<Member, 16> group;
    Trigger restart;
    int count = 0;
    SharedArray<double, 16> bearings;
    Shared<int> active;

    void process(int frames) {
        const Transport t = gridTransport();
        if (count == 0 || t.offset == 0) count = roundToInt(voices.at(0, 0));
        const int n = max(count, channels());
        out.setChannels(n);
        phase.setChannels(n);
        mean.setChannels(1);
        unity.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            const bool scatter = restart.rose(reset[0][i]);
            double centreX = 0.0;
            double centreY = 0.0;
            double real = 0.0;
            double imag = 0.0;
            for (int c = 0; c < n; ++c) {
                Member& m = group[c];
                if (scatter || !m.ready) {
                    m.phase = 0.5 * (c + 0.5) / n;
                    m.ready = true;
                }
                const double angle = twoPi * m.phase;
                const double u = cos(angle);
                const double v = sin(angle);
                real += u;
                imag += v;
                phase[c][i] = m.phase;
                out[c][i] = v;
                const double offset = space.at(i, c) * c / n;
                m.horizontal = offset == 0.0 ? u : cos(angle - twoPi * offset);
                m.vertical = offset == 0.0 ? v : sin(angle - twoPi * offset);
                centreX += m.horizontal;
                centreY += m.vertical;
            }
            centreX /= n;
            centreY /= n;
            // Read the whole group before moving anyone. This avoids a
            // channel-order bias and keeps the work linear in voice count.
            for (int c = 0; c < n; ++c) {
                Member& m = group[c];
                const double bias = 2.0 * c / (n - 1) - 1.0;
                const double natural = exp2(drift.at(i, c) * bias);
                double force = pull.at(i, c) * (centreY * m.horizontal - centreX * m.vertical);
                if (guide.connected()) {
                    const double heading = twoPi * clamp(guide[c][i], 0.0, 1.0);
                    force +=
                        follow.at(i, c) * (sin(heading) * m.horizontal - cos(heading) * m.vertical);
                }
                m.phase += rate.at(i, c) * (natural + 1.5 * force) / sampleRate();
                m.phase -= floor(m.phase);
            }
            mean[0][i] = imag / n;
            unity[0][i] = min(1.0, hypot(real, imag) / n);
            if (i == frames - 1) {
                for (int c = 0; c < n; ++c) bearings[c] = phase[c][i];
            }
        }
        active.set(n);
    }

    void factoryPatches(Patches& p) {
        p.add("Gather").set(pull, 80).set(drift, 0).set(rate, 0.44);
        p.add("Roundabout").set(voices, 8).set(pull, 92).set(drift, 0).set(space, 100);
        p.add("Shy Voices").set(pull, -48).set(drift, 39).set(rate, 1.4);
    }

    void panel(Panel& p) {
        p.size(220, 408);
        p.display(8, 32, 204, 142);
        p.knob(voices, 37, 200);
        p.knob(rate, 110, 200);
        p.knob(drift, 183, 200);
        p.knob(pull, 37, 266);
        p.knob(space, 110, 266);
        p.knob(follow, 183, 266);
        p.input(guide, 38, 326);
        p.input(reset, 86, 326);
        p.output(out, 134, 326);
        p.output(phase, 182, 326);
        p.output(mean, 86, 372);
        p.output(unity, 134, 372);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 204, 142, Theme::ground, Theme::recess);
        g.setStroke(Theme::line, 1);
        g.strokeCircle(82, 103, 55);
        g.strokeCircle(82, 103, 28);
        g.strokeLine(20, 103, 144, 103);
        g.strokeLine(82, 41, 82, 165);
        const int n = active.get() > 0 ? active.get() : voices.index();
        double mx = 0.0;
        double my = 0.0;
        for (int k = 0; k < n; ++k) {
            const double turn = active.get() > 0 ? bearings[k] : 0.5 * (k + 0.5) / n;
            const double u = sin(twoPi * turn);
            const double v = -cos(twoPi * turn);
            mx += u / n;
            my += v / n;
            const double radius = 46.0 + 16.0 * k / (n - 1);
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(82, 103, 82 + radius * u, 103 + radius * v);
            g.fillStyle(k == 0 ? Theme::accent2 : Theme::modulation);
            g.fillCircle(82 + radius * u, 103 + radius * v, k == 0 ? 4.5 : 3.4);
        }
        g.setStroke(Theme::accent, 2.5);
        g.strokeLine(82, 103, 82 + 55 * mx, 103 + 55 * my);
        g.fillStyle(Theme::accent);
        g.fillCircle(82 + 55 * mx, 103 + 55 * my, 3);
        const double amount = min(1.0, hypot(mx, my));
        g.fillStyle(Theme::raised);
        g.fillRoundRect(173, 54, 10, 68, 4);
        g.fillStyle(Theme::accent);
        g.fillRect(174, 122 - 68 * amount, 8, 68 * amount);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(11);
        g.fillStyle(Theme::text);
        g.fillText(format("%.0f%%", 100 * amount), 178, 137);
        g.boldFont(9);
        g.fillStyle(Theme::textMuted);
        g.fillText("UNITY", 178, 152);
    }
};

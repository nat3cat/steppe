// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Follower : Module {
    static constexpr ModuleInfo info = {
        .name = "Follower",
        .id = "com.suppleaudio.rack.follower",
        .vendor = "Supple Audio",
        .description =
            "Follow audio level to open a gate, duck another sound or catch each attack.",
        .tags = {"modulation", "envelope", "sidechain", "onset"}};

    Param attack = milliseconds("Attack", 0.1, 500, 5)
                       .in("Response")
                       .help("Rise time in ms to cover 63% of a jump in level.");
    Param release = milliseconds("Release", 1, 5000, 150)
                        .in("Response")
                        .help("Fall time in ms to lose 63% of the level after silence.");
    Param detector = choice("Detector", {"Peak", "RMS"}, 0)
                         .keys({"peak", "rms"})
                         .in("Response")
                         .help("Peak tracks individual hits. RMS measures power over about 20 ms.");
    Param gain =
        decibels("Gain", -24, 24, 0)
            .smoothed(5)
            .in("Outputs")
            .help("Boost or cut the envelope in dB. The gate always hears the original level.");
    Param threshold = decibels("Thresh", -60, 0, -24)
                          .in("Gate")
                          .help("Gate opening level in dBFS. Drag across the meter to set it.");
    Param hysteresis = decibels("Hyst", 0, 12, 3)
                           .in("Gate")
                           .help(
                               "How many dB below Thresh the sound must fall to close. Shift-drag "
                               "the meter to set it.");

    Input in =
        audioIn("In").help("Each channel opens a separate gate and drives its own envelope.");
    Output envelope = unipolarOut("Env").help(
        "Linear level after Gain. Full scale is 1 and boosts can exceed it.");
    Output inverted = unipolarOut("Duck").help("One minus Env, floored at zero for ducking a VCA.");
    Output gate = gateOut("Gate").help("High from the opening threshold down to the closing mark.");
    Output onset = gateOut("Onset").help("A 1 ms trigger every time the gate opens.");

    struct Detector {
        double mean = 0.0;
        double amplitude = 0.0;
        bool high = false;
        Pulse hit;
    };
    Array<Detector, 16> analyser;
    Shared<double> level;
    Shared<bool> open;

    void process(int frames) {
        const double perMs = sampleRate() / 1000.0;
        const double memory = 1.0 - exp(-0.05 / perMs);
        for (int c = 0; c < channels(); ++c) {
            Detector& d = analyser[c];
            for (int i = 0; i < frames; ++i) {
                const double input = in[c][i];
                const double x = isFinite(input) ? min(abs(input), 1000000.0) : 0.0;
                d.mean += memory * (x * x - d.mean);
                const double target = detector.at(i, c) < 0.5 ? x : sqrt(max(0.0, d.mean));
                const double time = target > d.amplitude ? attack.at(i, c) : release.at(i, c);
                d.amplitude += (target - d.amplitude) * (1.0 - exp(-1.0 / (perMs * time)));

                const double edge = threshold.at(i, c) - (d.high ? hysteresis.at(i, c) : 0.0);
                const bool over = d.amplitude >= dbToGain(edge);
                if (over && !d.high) d.hit.fire();
                d.high = over;

                const double value = dbToGain(gain.at(i, c)) * d.amplitude;
                envelope[c][i] = value;
                inverted[c][i] = max(0.0, 1.0 - value);
                gate[c][i] = over ? 1.0 : 0.0;
                onset[c][i] = d.hit.next();
            }
        }
        level.set(analyser[0].amplitude);
        open.set(analyser[0].high);
    }

    void factoryPatches(Patches& p) {
        p.add("Drums").set(attack, 0.3).set(release, 56).set(threshold, -18).set(hysteresis, 5);
        p.add("Loudness").set(detector, "rms").set(attack, 26).set(release, 340);
        p.add("Ducking").set(gain, 8).set(attack, 1.5).set(release, 210);
    }

    void panel(Panel& p) {
        p.size(228, 272);
        p.display(8, 32, 212, 52);
        p.knob(attack, 40, 110);
        p.knob(release, 114, 110);
        p.knob(gain, 188, 110);
        p.choice(detector, 10, 166, 72, 22);
        p.knob(threshold, 114, 176);
        p.knob(hysteresis, 188, 176);
        p.input(in, 23, 236);
        p.output(envelope, 70, 236);
        p.output(inverted, 114, 236);
        p.output(gate, 158, 236);
        p.output(onset, 204, 236);
    }

    double meterX(double db) { return 18.0 + 192.0 * clamp(1.0 + db / 72.0, 0.0, 1.0); }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 212, 52, Theme::ground, Theme::recess);
        const double end = meterX(gainToDb(level.get()));
        const double on = meterX(threshold.value());
        const double off = meterX(threshold.value() - hysteresis.value());
        g.fillStyle(Theme::raised);
        g.fillRoundRect(18, 47, 192, 12, 3);
        g.fillStyle(open.get() ? Theme::accent : Theme::modulation);
        g.fillRect(18, 48, end - 18, 10);
        g.fillStyle(Theme::accent2);
        g.globalAlpha(0.35);
        g.fillRect(off, 42, on - off, 21);
        g.globalAlpha(1);
        g.setStroke(Theme::accent2, 1);
        g.strokeLine(off, 44, off, 63);
        g.setStroke(Theme::text, 1.5);
        g.strokeLine(on, 39, on, 63);
        g.fillStyle(Theme::text);
        g.fillCircle(on, 41, 3);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(9);
        g.fillStyle(Theme::textMuted);
        for (int k = -60; k <= 0; k += 12) g.fillText(format("%d", k), meterX(k), 72);
    }

    bool editing = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) editing = false;
        if (p.action() == PointerAction::Press) editing = p.over(8, 32, 212, 52);
        if (!editing || (p.action() != PointerAction::Press && p.action() != PointerAction::Drag))
            return;
        const double db = (p.x() - 210.0) * 72.0 / 192.0;
        if (p.shift())
            hysteresis.edit(clamp(threshold.value() - db, 0.0, 12.0));
        else
            threshold.edit(clamp(db, -60.0, 0.0));
    }
};

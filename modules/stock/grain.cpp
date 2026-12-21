// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Grain : Module {
    static constexpr ModuleInfo info = {
        .name = "Grain Field",
        .id = "com.suppleaudio.rack.grain",
        .vendor = "Supple Audio",
        .description =
            "Scatter tiny cuts of live audio across stereo or play each one with a trigger.",
        .tags = {"sampler", "granular", "stereo", "freeze"}};

    Param gap = milliseconds("Lookback", 0, 450, 80)
                    .in("Film")
                    .help("How far back in ms to put the newest edge of each cut.");
    Param spray = milliseconds("Spray", 0, 180, 90)
                      .in("Film")
                      .help("Maximum extra lookback in ms, drawn separately for every grain.");
    Param size = milliseconds("Size", 4, 130, 84)
                     .in("Film")
                     .help("Duration of each grain in ms, independent of pitch.");
    Param rate =
        frequency("Rate", 0.5, 75, 31).in("Film").help("Grains per second when Trigger is empty.");
    Param tune =
        semitones("Tune", -24, 24, 0).in("Voices").help("Base playback interval in semitones.");
    Param drift = cents("Drift", 0, 100, 9)
                      .in("Voices")
                      .help("Maximum detuning in cents either way at launch.");
    Param reverse =
        percent("Back", 24).in("Voices").help("Probability of reading a cut backwards.");
    Param width =
        percent("Width", 82).in("Voices").help("Random stereo spread, zero centres all grains.");

    Input in = audioIn("In").help("One shared recording of the average of all input channels.");
    Input hold =
        gateIn("Hold").help("Pause recording while high on channel 1. The voices keep playing.");
    Input trigger = gateIn("Trigger").help(
        "Launch instead of Rate. Mono plays a chord with poly Pitch. Full banks skip new cuts.");
    Input pitch = pitchIn("Pitch").help(
        "Octaves at launch, total range -3 to +2. Rate cycles through the notes.");
    Output outL = audioOut("Out L").help("Left mix of up to 16 grains.");
    Output outR = audioOut("Out R").help("Right mix of up to 16 grains.");
    Output hit = gateOut("Hit").help("1 ms pulse when a grain starts.");
    Output cover = unipolarOut("Cover").help("Sum of the grain windows, capped at one.");

    struct Cut {
        int length = 0;
        int age = 0;
        double delay = 0.0;
        double speed = 0.0;
        double l = 0.0;
        double r = 0.0;
        double pan = 0.0;
        double weight = 0.0;
    };

    DelayLine history;
    Array<Cut, 16> cuts;
    Trigger pause;
    Array<Trigger, 16> keys;
    Pulse pulse;
    Random dice;
    double beat = 1.0;
    int next = 0;
    int note = 0;
    SharedArray<double, 16> ageMs;
    SharedArray<double, 16> stereo;
    SharedArray<double, 16> light;
    Shared<bool> stopped;

    void prepare() {
        history.prepare(ceilToInt(1.3 * sampleRate()));
        dice.seed(seed());
    }

    void launch(int c, int i) {
        for (int k = 0; k < 16; ++k) {
            auto& g = cuts[next];
            next = (next + 1) % 16;
            if (g.age < g.length) continue;
            double ms = sampleRate() * 0.001;
            g.length = roundToInt(size.at(i, c) * ms);
            g.age = 0;
            double start = gap.at(i, c) + spray.at(i, c) * dice.next();
            double shift = tune.at(i, c) / 12.0 + drift.at(i, c) * dice.bipolar() / 1200.0;
            g.speed = exp2(clamp(shift + pitch[c][i], -3.0, 2.0));
            if (dice.next() < reverse.at(i, c)) g.speed = -g.speed;
            // The entire cut must already be on tape. A freeze mid-grain
            // can never run the read head through the writer. The extra
            // two frames leave room for the interpolator's newer sample.
            g.delay = 2.0 + ms * start + max(g.speed, 0.0) * (g.length - 1);
            g.pan = dice.bipolar() * width.at(i, c);
            g.l = sqrt(0.5 - 0.5 * g.pan);
            g.r = sqrt(0.5 + 0.5 * g.pan);
            pulse.fire();
            return;
        }
    }

    void process(int frames) {
        outL.setChannels(1);
        outR.setChannels(1);
        hit.setChannels(1);
        cover.setChannels(1);
        int n = max(1, in.channels());
        int tones = max(1, pitch.channels());
        for (int i = 0; i < frames; ++i) {
            pause.rose(hold[0][i]);
            bool live = !pause.high();
            if (live) {
                double sum = 0.0;
                for (int c = 0; c < n; ++c) sum += in[c][i];
                history.push(sum / n);
            }
            // Advance old heads in tape coordinates before opening new ones.
            for (auto& g : cuts)
                if (g.age < g.length) g.delay += (live ? 1.0 : 0.0) - g.speed;

            if (trigger.connected()) {
                for (int c = 0; c < max(tones, trigger.channels()); ++c)
                    if (keys[c].rose(trigger[c][i])) launch(c, i);
            } else {
                if (beat >= 1.0 - 1e-12) {
                    beat -= 1.0;
                    note = imod(note, tones);
                    launch(note, i);
                    note = imod(note + 1, tones);
                }
                beat += rate.at(i, 0) / sampleRate();
            }

            double l = 0.0;
            double r = 0.0;
            double sum = 0.0;
            for (auto& g : cuts) {
                if (g.age >= g.length) continue;
                g.weight = 0.5 - 0.5 * cos(twoPi * g.age / (g.length - 1));
                double value = history.read(g.delay) * g.weight;
                l += value * g.l;
                r += value * g.r;
                sum += g.weight;
                ++g.age;
            }
            outL[0][i] = l / max(1.0, sum);
            outR[0][i] = r / max(1.0, sum);
            hit[0][i] = pulse.next();
            cover[0][i] = min(1.0, sum);
        }
        for (int j = 0; j < 16; ++j) {
            auto& g = cuts[j];
            ageMs[j] = g.delay * 1000.0 / sampleRate();
            stereo[j] = g.pan;
            light[j] = g.age < g.length ? g.weight : 0.0;
        }
        stopped.set(pause.high());
    }

    void panel(Panel& p) {
        p.size(240, 372);
        p.display(10, 34, 220, 92);
        p.knob(gap, 36, 155);
        p.knob(spray, 92, 155);
        p.knob(size, 148, 155);
        p.knob(rate, 204, 155);
        p.knob(tune, 36, 221);
        p.knob(drift, 92, 221);
        p.knob(reverse, 148, 221);
        p.knob(width, 204, 221);
        p.input(in, 36, 282);
        p.input(hold, 92, 282);
        p.input(trigger, 148, 282);
        p.input(pitch, 204, 282);
        p.output(outL, 36, 329);
        p.output(outR, 92, 329);
        p.output(hit, 148, 329);
        p.output(cover, 204, 329);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 220, 92, 6);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        g.fillText("1.3 s", 18, 47);
        g.fillText("L", 18, 69);
        g.fillText("R", 18, 109);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(stopped.get() ? Theme::accent2 : Theme::textMuted);
        if (stopped.get())
            g.fillText("HOLD", 221, 47);
        else
            g.fillText("LIVE", 221, 47);
        double scale = 182.0 / 1300.0;
        double anchor = 215 - gap.value() * scale;
        g.fillStyle(Theme::surface);
        g.fillRect(anchor - spray.value() * scale, 62, spray.value() * scale, 54);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(33, 89, 215, 89);
        g.setStroke(Theme::accent2, 1);
        g.strokeLine(anchor, 60, anchor, 118);
        for (int j = 0; j < 16; ++j) {
            if (light[j] <= 0.0) continue;
            double x = 215.0 - scale * ageMs[j];
            double y = 89.0 + 20 * stereo[j];
            g.fillStyle(Theme::accent);
            g.globalAlpha(0.25 + 0.65 * light[j]);
            g.fillCircle(x, y, 1.5 + 4.5 * light[j]);
        }
        g.globalAlpha(1.0);
    }

    void factoryPatches(Patches& p) {
        p.add("Falling glass")
            .set(rate, 19)
            .set(size, 45)
            .set(tune, 12)
            .set(reverse, 65)
            .set(drift, 21);
        p.add("Threadbare")
            .set(rate, 7)
            .set(size, 109)
            .set(tune, -12)
            .set(gap, 325)
            .set(spray, 170);
        p.add("Still air")
            .set(rate, 42)
            .set(size, 127)
            .set(tune, 7)
            .set(reverse, 0)
            .set(spray, 16)
            .set(drift, 4);
    }
};

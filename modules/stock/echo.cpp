// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Echo : Module {
    static constexpr ModuleInfo info = {
        .name = "Turn Echo",
        .id = "com.suppleaudio.rack.echo",
        .vendor = "Supple Audio",
        .description = "Bounce stereo repeats across the room and patch effects into each return.",
        .tags = {"delay", "stereo", "feedback", "chorus"}};

    Param time = milliseconds("Time", 2, 1300, 310)
                     .smoothed(35)
                     .in("Heads")
                     .help("Longer delay in ms. Moving it bends the pitch of the repeats.");
    Param skew = percent("Skew", 25, -50, 50)
                     .smoothed(35)
                     .in("Heads")
                     .help("Shorten the right by up to half, or the left below zero.");
    Param motion = milliseconds("Motion", 0, 4, 0.32)
                       .smoothed(20)
                       .in("Heads")
                       .help("Travel in ms per head. Set to zero for fixed timing.");
    Param rate = frequency("Rate", 0.04, 8, 0.37)
                     .smoothed(20)
                     .in("Heads")
                     .help("Speed of the two offset sweeps in Hz. Each turn drifts a little.");
    Param feedback =
        percent("Feedback", 44, 0, 98)
            .smoothed(12)
            .in("Returns")
            .help("How much to record again. The heads soften signals above full scale.");
    Param cross = percent("Cross", 80)
                      .smoothed(12)
                      .in("Returns")
                      .help("Send this much of each return to the opposite head.");
    Param tone = frequency("Tone", 200, 20000, 5200)
                     .smoothed(12)
                     .in("Returns")
                     .help("Low pass in Hz on the returns. The first repeat stays clear.");
    Param mix = percent("Mix", 34).smoothed(10).in("Returns").help(
        "Blend from direct input to repeats only.");

    Input inL = audioIn("In L").help("Left input. Each audio jack averages its channels.");
    Input inR = audioIn("In R").help("Right input, or In L when empty. Controls use channel 1.");
    Input loopL =
        audioIn("Loop L").help("Replaces Wet L in the return path before Cross and Tone.");
    Input loopR =
        audioIn("Loop R").help("Replaces Wet R in the return path before Cross and Tone.");
    Output outL = audioOut("Out L").help("Left mix.");
    Output outR = audioOut("Out R").help("Right mix.");
    Output wetL = audioOut("Wet L").help("Left repeats. Try a filter from here to Loop L.");
    Output wetR = audioOut("Wet R").help("Right repeats before Mix.");
    Output sway = cvOut("Sway").help("Left sweep from -1 to 1, even at zero Motion.");

    DelayLine left;
    DelayLine right;
    Random turns;
    double phase = 0.0;
    double from = 0.0;
    double to = 0.0;
    double filteredL = 0.0;
    double filteredR = 0.0;

    void prepare() {
        left.prepare(ceilToInt(1.305 * sampleRate()));
        right.prepare(ceilToInt(1.305 * sampleRate()));
        turns.seed(seed());
        from = turns.bipolar();
        to = turns.bipolar();
    }

    double mono(const Input& jack, int i) {
        int n = max(1, jack.channels());
        double sum = jack[0][i];
        for (int c = 1; c < n; ++c) sum += jack[c][i];
        return sum / n;
    }

    // Leave quiet passes alone. A hot insert cannot drive the record heads unbounded.
    double record(double x) {
        double excess = abs(x) - 1.0;
        if (excess <= 0.0) return x;
        return sign(x) * (1.0 + 0.08 * tanh(excess / 0.08));
    }

    void process(int frames) {
        outL.setChannels(1);
        outR.setChannels(1);
        wetL.setChannels(1);
        wetR.setChannels(1);
        sway.setChannels(1);
        double sr = sampleRate();
        for (int i = 0; i < frames; ++i) {
            double x = mono(inL, i);
            double y = inR.connected() ? mono(inR, i) : x;
            double drift = lerp(from, to, phase * phase * (3.0 - 2.0 * phase));
            double u = 0.72 * sin(twoPi * phase) + 0.28 * drift;
            double v = 0.72 * cos(twoPi * phase) - 0.28 * drift;
            sway[0][i] = u;
            phase += rate.at(i, 0) / sr;
            if (phase >= 1.0) {
                phase -= 1.0;
                from = to;
                to = turns.bipolar();
            }
            double t = time.at(i, 0);
            double s = skew.at(i, 0);
            double depth = min(motion.at(i, 0), 0.45 * t * (1.0 - abs(s)));
            // The last sample pushed is already one frame old.
            double a = left.read((t * (1.0 + min(s, 0.0)) + depth * u) * sr * 0.001 - 1.0);
            double b = right.read((t * (1.0 - max(s, 0.0)) + depth * v) * sr * 0.001 - 1.0);
            double l = loopL.connected() ? mono(loopL, i) : a;
            double r = loopR.connected() ? mono(loopR, i) : b;
            double pan = cross.at(i, 0);
            double k = 1.0 - exp(-twoPi * tone.at(i, 0) / sr);
            filteredL += k * (lerp(l, r, pan) - filteredL);
            filteredR += k * (lerp(r, l, pan) - filteredR);
            double f = feedback.at(i, 0);
            left.push(record(x + f * filteredL));
            right.push(record(y + f * filteredR));
            wetL[0][i] = a;
            wetR[0][i] = b;
            double blend = mix.at(i, 0);
            outL[0][i] = (1.0 - blend) * x + blend * a;
            outR[0][i] = (1.0 - blend) * y + blend * b;
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Skipping stones")
            .set(time, 375)
            .set(skew, 33.333)
            .set(cross, 100)
            .set(feedback, 57)
            .set(motion, 0)
            .set(mix, 39);
        p.add("Double take")
            .set(time, 18)
            .set(skew, -18)
            .set(motion, 2.4)
            .set(rate, 0.61)
            .set(feedback, 8)
            .set(mix, 46);
        p.add("Under the pier")
            .set(time, 640)
            .set(skew, 12)
            .set(motion, 2.8)
            .set(rate, 0.17)
            .set(feedback, 74)
            .set(tone, 1450)
            .set(mix, 48);
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Timewarp : Module {
    static constexpr ModuleInfo info = {
        .name = "Slip Deck",
        .id = "com.suppleaudio.rack.timewarp",
        .vendor = "Supple Audio",
        .description =
            "Pull stereo audio into reverse and catch up to the live signal right on cue.",
        .tags = {"delay", "reverse", "tape", "stereo"}};

    Param time = milliseconds("Time", 10, 1400, 500)
                     .help("Whole gesture duration in ms, latched at launch.");
    Param pull = percent("Pull", 72, 0, 200)
                     .smoothed(24)
                     .help("100% brakes to a stop, 200% reaches full reverse before catching up.");
    Param spread = percent("Spread", 0, -100, 100)
                       .smoothed(24)
                       .help("Reduce the pull on the right, or the left below zero.");
    Param mix =
        percent("Mix", 100).smoothed(10).help("Blend from the live signal to the moving heads.");

    Input inL = audioIn("In L").help("Left input. Each audio jack averages its channels.");
    Input inR = audioIn("In R").help("Right input, or In L when empty. Controls use channel 1.");
    Input trigger = gateIn("Trigger").help(
        "Start a gesture when idle. Triggers during it are ignored. Empty repeats.");
    Output outL = audioOut("Out L").help("Left mix, meeting the live signal exactly at the end.");
    Output outR = audioOut("Out R").help("Right mix.");
    Output motion = cvOut("Motion").help(
        "Left speed relative to live, -1 full reverse, 0 live, 1 triple speed.");
    Output phase = phaseOut("Phase").help("Progress through the gesture, zero when idle.");
    Output land = gateOut("Catch").help("1 ms trigger on returning to the live signal.");

    struct Head {
        DelayLine line;
        double last = 0.0;
        double speed = 0.0;

        double read(double delay) {
            speed = last - delay;
            last = delay;
            if (delay < 1.0) return lerp(line.read(0), line.read(1), delay);
            double x = line.read(delay);
            if (speed <= 0.0 || delay < 3.0) return x;
            // A symmetric seven-tap low pass from the existing history
            // softens the top end on the fast return. No added delay.
            double pair1 = line.read(delay - 1) + line.read(delay + 1);
            double pair2 = line.read(delay - 2) + line.read(delay + 2);
            double pair3 = line.read(delay - 3) + line.read(delay + 3);
            double low = (20.0 * x + 15.0 * pair1 + 6.0 * pair2 + pair3) / 64.0;
            return lerp(x, low, min(min(1.0, speed), (delay - 3.0) * 0.5));
        }
    };

    Head left;
    Head right;
    Trigger cue;
    Pulse finish;
    int duration = 0;
    int elapsed = 0;

    void prepare() {
        int n = ceilToInt(0.9 * sampleRate()) + 4;
        left.line.prepare(n);
        right.line.prepare(n);
    }

    double mono(const Input& jack, int i) {
        int n = max(1, jack.channels());
        double sum = jack[0][i];
        for (int c = 1; c < n; ++c) sum += jack[c][i];
        return sum / n;
    }

    void process(int frames) {
        outL.setChannels(1);
        outR.setChannels(1);
        motion.setChannels(1);
        phase.setChannels(1);
        land.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            double l = mono(inL, i);
            double r = inR.connected() ? mono(inR, i) : l;
            left.line.push(l);
            right.line.push(r);
            bool edge = cue.rose(trigger[0][i]);
            if (duration > 0 && elapsed >= duration) {
                duration = 0;
                finish.fire();
            }
            if (duration == 0 && (edge || !trigger.connected())) {
                duration = roundToInt(time.at(i, 0) * 0.001 * sampleRate());
                elapsed = 0;
            }
            // d = pull * N/pi * sin²(pi*t/N). Its slope is a sine, so
            // the head starts and lands at live speed and zero lag.
            double t = duration > 0 ? static_cast<double>(elapsed) / duration : 0.0;
            double delay = pull.at(i, 0) * duration * (1.0 - cos(twoPi * t)) / twoPi;
            double width = spread.at(i, 0);
            double a = left.read(delay * (1.0 + min(0.0, width)));
            double b = right.read(delay * (1.0 - max(0.0, width)));
            double blend = mix.at(i, 0);
            outL[0][i] = (1.0 - blend) * l + blend * a;
            outR[0][i] = (1.0 - blend) * r + blend * b;
            motion[0][i] = clamp(0.5 * left.speed, -1.0, 1.0);
            phase[0][i] = t;
            land[0][i] = finish.next();
            if (duration > 0) ++elapsed;
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Deck stop").set(time, 750).set(pull, 100);
        p.add("Quick rewind").set(time, 250).set(pull, 200);
        p.add("Lopsided chorus").set(time, 390).set(pull, 3).set(spread, 72).set(mix, 48);
    }
};

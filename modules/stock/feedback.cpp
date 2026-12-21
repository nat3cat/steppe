// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A protected junction for building feedback systems. Keep gain reduction
// separate from the setting for loop gain, and the overload timer separate
// from both. The detector sees both polarities and follows the loudest side.
struct Feedback : Module {
    static constexpr ModuleInfo info = {
        .name = "Loop Guard",
        .id = "com.suppleaudio.rack.feedback",
        .vendor = "Supple Audio",
        .description =
            "Build a feedback path with a DC blocker, a linked stereo limiter and a kill gate.",
        .tags = {"dynamics", "feedback", "limiter", "stereo"}};
    Param amount = percent("Return", 50, -150, 150)
                       .smoothed(10)
                       .help(
                           "Signed gain on the feedback return. Keep below 100 percent for "
                           "decaying repeats at unity loop gain.");
    Param cut = frequency("DC", 2, 500, 18)
                    .help(
                        "Remove drift from the return at this frequency. The new input bypasses "
                        "this filter.");
    Param ceiling =
        decibels("Ceiling", -36, 0, -3)
            .smoothed(6)
            .help("Hard sample limit applied instantly to both sides of the summed signal.");
    Param release = milliseconds("Release", 1, 3000, 95)
                        .curved(Curve::Log)
                        .help("Time constant in ms for recovering the gain after a peak.");
    Param trip = milliseconds("Trip", 0, 2000, 0)
                     .help(
                         "Mute the return after this many consecutive ms of at least 12 dB gain "
                         "reduction. Zero disables the trip.");
    Input inL = audioIn("In L").help(
        "New audio to inject into the loop, or left input for stereo limiting.");
    Input inR = audioIn("In R").help("Second input, normally In L.");
    Input loopL = audioIn("Loop L").help(
        "Feed the processed signal back here. The rack supplies a sample of delay at each "
        "backwards cable.");
    Input loopR = audioIn("Loop R").help("Right return. Follows Loop L when empty.");
    Input kill =
        gateIn("Kill").help("Mute feedback while high. Rising edges also clear a tripped return.");
    Output outL = audioOut("L").help(
        "Limited sum. Patch through a delay, filter or other process to Loop L.");
    Output outR = audioOut("R").help("Right sum with the same gain reduction as L.");
    Output gain = unipolarOut("Gain").help("Instantaneous linked gain, one without limiting.");
    Output muted =
        gateOut("Cut").help("High while the feedback return is off, from Kill or a trip.");

    struct Guard {
        double left = 0.0, right = 0.0, factor = 1.0;
        bool tripped = false;
        int hot = 0;
        Trigger panic;
    };
    Array<Guard, 16> guards;
    Shared<double> minimum;
    Shared<bool> stopped;
    void process(int frames) {
        double minGain = 1;
        bool silent = false;
        for (int c = 0; c < channels(); ++c) {
            auto& s = guards[c];
            for (int i = 0; i < frames; ++i) {
                const double a = inL[c][i], b = inR.connected() ? inR[c][i] : a;
                const double x = clamp(loopL[c][i], -1000.0, 1000.0);
                const double y = loopR.connected() ? clamp(loopR[c][i], -1000.0, 1000.0) : x;
                if (s.panic.rose(kill[c][i]) || trip.at(i, c) <= 0) s.tripped = false;
                const bool blocked = s.tripped || s.panic.high();
                const double k = 1.0 - exp(-twoPi * cut.at(i, c) / sampleRate());
                s.left += k * (x - s.left);
                s.right += k * (y - s.right);
                const double fb = blocked ? 0.0 : amount.at(i, c);
                const double l = a + fb * (x - s.left), r = b + fb * (y - s.right);
                const double g = dbToGain(ceiling.at(i, c));
                const double ratio = g / max(g, max(abs(l), abs(r)));
                const double speed = 1.0 - exp(-1000.0 / (sampleRate() * release.at(i, c)));
                s.factor = min(ratio, s.factor + speed * (1.0 - s.factor));
                const double ms = trip.at(i, c);
                if (!blocked && ms > 0 && s.factor <= 0.251188643150958) {
                    if (++s.hot >= roundToInt(0.001 * ms * sampleRate())) s.tripped = true;
                } else
                    s.hot = 0;
                outL[c][i] = clamp(l * s.factor, -g, g);
                outR[c][i] = clamp(r * s.factor, -g, g);
                muted[c][i] = blocked ? 1.0 : 0.0;
                gain[c][i] = s.factor;
            }
            minGain = min(minGain, s.factor);
            silent = silent || s.panic.high() || s.tripped;
        }
        minimum.set(minGain);
        stopped.set(silent);
    }
    void panel(Panel& p) {
        p.size(238, 246);
        p.display(9, 32, 220, 24);
        p.knob(amount, 28, 82);
        p.knob(cut, 74, 82);
        p.knob(ceiling, 119, 82);
        p.knob(release, 164, 82);
        p.knob(trip, 210, 82);
        p.input(inL, 28, 148);
        p.input(inR, 74, 148);
        p.input(loopL, 119, 148);
        p.input(loopR, 164, 148);
        p.input(kill, 210, 148);
        p.output(outL, 28, 208);
        p.output(outR, 74, 208);
        p.output(gain, 164, 208);
        p.output(muted, 210, 208);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(9, 32, 220, 24, 4);
        g.monoFont(10);
        g.fillStyle(stopped.get() ? Theme::alert : Theme::text);
        if (stopped.get())
            g.fillText("CUT", 16, 48);
        else
            g.fillText("GR", 16, 48);
        const double db = minimum.get() > 0.0 ? gainToDb(minimum.get()) : 0.0;
        g.fillText(format("%.1f dB", db), 165, 48);
        for (int k = 0; k < 20; ++k) {
            g.fillStyle(-db > 1.2 * k ? (k > 9 ? Theme::alert : Theme::accent) : Theme::lineLit);
            g.fillRect(44 + 5.6 * k, 39, 4, 10);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Stereo stop").set(amount, 0).set(ceiling, -1).set(release, 60);
        p.add("Singing loop").set(amount, 102).set(ceiling, -9).set(trip, 120);
        p.add("Negative return").set(amount, -75).set(cut, 72);
    }
};

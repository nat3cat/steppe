// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Transpose : Module {
    static constexpr ModuleInfo info = {
        .name = "Transpose",
        .id = "com.suppleaudio.rack.transpose",
        .vendor = "Supple Audio",
        .description =
            "Transpose by semitones or an exact ratio and follow the motion of a second line.",
        .tags = {"pitch", "interval", "ratio", "transpose"}};

    Param octave =
        integer("Octave", -5, 5, 0).in("Interval").help("Add this many octaves to each pitch.");
    Param semi = integer("Semi", -12, 12, 0)
                     .in("Interval")
                     .help("Add whole semitones, in addition to the ratio and octaves.");
    Param fine = cents("Fine", -100, 100, 0)
                     .in("Interval")
                     .help("Fine tuning in cents. A hundred cents make one semitone.");
    Param numerator =
        integer("Over", 1, 64, 1)
            .in("Ratio")
            .help("Frequency multiplier. Set Over to 3 and Under to 2 for a pure fifth.");
    Param denominator =
        integer("Under", 1, 64, 1)
            .in("Ratio")
            .help("Frequency divisor. Exchanging Over and Under reverses the ratio.");
    Param follow = percent("Follow", 100, -200, 200)
                       .in("Reference")
                       .help(
                           "100% follows Ref exactly. Negative values reverse its motion and zero "
                           "ignores it.");
    Param lock =
        toggle("Lock", false)
            .in("Reference")
            .help("Sample the whole interval only at each Strike. Bends on In still pass through.");

    Input in = pitchIn("In").help("Notes in octaves from C4, or leave open for a constant pitch.");
    Input strike = gateIn("Strike").help(
        "Note gates, one per voice. Open generates a trigger on each new semitone.");
    Input touch = unipolarIn("Touch").normal(0.8).help("Velocity per voice, normally 0.8.");
    Input reference = pitchIn("Ref").help(
        "Add the movement of this second pitch since Anchor, or its distance from C4 before the "
        "first Anchor.");
    Input anchor = gateIn("Anchor").help(
        "Set the current Ref as zero on each rise, before a simultaneous Strike.");
    Output pitch = pitchOut("Pitch").help("In raised by the total interval, in octaves from C4.");
    Output gate =
        gateOut("Gate").help("Strike or a 1 ms pulse on semitone changes when Strike is open.");
    Output velocity = unipolarOut("Vel").help("Touch as a velocity from 0 to 1.");
    Output inverse =
        pitchOut("Inverse").help("The same interval in the opposite direction from In.");
    Output interval = pitchOut("Move").help(
        "The combined signed interval in octaves, ready to transpose another part.");

    struct Voice {
        Trigger key;
        Trigger learn;
        Pulse hit;
        double origin = 0.0;
        int over = 1;
        int under = 1;
        double tuning = 0.0;
        double distance = 0.0;
        bool ready = false;
        int last = 0;
    };
    Array<Voice, 16> voices;
    int previousWidth = 0;

    void process(int frames) {
        if (channels() < previousWidth) {
            Voice released;
            for (int c = channels(); c < previousWidth; ++c) voices[c] = released;
        }
        previousWidth = channels();
        const bool played = strike.connected();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool attack = v.key.rose(strike[c][i]);
                const double ref = reference[c][i];
                if (v.learn.rose(anchor[c][i])) v.origin = ref;
                if (!played || !lock.on() || attack || !v.ready) {
                    const int a = roundToInt(numerator.at(i, c));
                    const int b = roundToInt(denominator.at(i, c));
                    if (a != v.over || b != v.under) {
                        v.tuning = log2(a * 1.0 / b);
                        v.over = a;
                        v.under = b;
                    }
                    v.distance = roundToInt(octave.at(i, c)) + roundToInt(semi.at(i, c)) / 12.0 +
                                 fine.at(i, c) / 1200.0 + v.tuning +
                                 follow.at(i, c) * (ref - v.origin);
                }
                const double note = in[c][i] + v.distance;
                if (!played) {
                    const int k = roundToInt(12.0 * note);
                    if (!v.ready || k != v.last) v.hit.fire();
                    v.last = k;
                }
                pitch[c][i] = note;
                inverse[c][i] = in[c][i] - v.distance;
                interval[c][i] = v.distance;
                velocity[c][i] = clamp(touch[c][i], 0.0, 1.0);
                const double trigger = v.hit.next();
                gate[c][i] = played ? (v.key.high() ? 1.0 : 0.0) : trigger;
                v.ready = true;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Pure fifth").set(numerator, 3).set(denominator, 2);
        p.add("Harmonic seventh").set(numerator, 7).set(denominator, 4);
        p.add("Falling bass").set(octave, -1).set(follow, -100).set(lock, true);
        p.add("Wide double").set(octave, 1).set(fine, 7);
    }
};

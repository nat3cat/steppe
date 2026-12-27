// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/decay.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/ring.h"

#include "field.h"
#include "stone.h"

#include "panel.h"

// Butterworth cuts colour only the sound entering the chamber. Retuning a
// cut does not reach back into a note which is already dying away.
struct Cut {
    double band = 0.0, low = 0.0;
    double filter(double x, double g, bool highPass) {
        const double q = 1.4142135623730951;
        const double v = (band + g * (x - low)) / (1.0 + g * (q + g));
        const double p = low + g * v;
        band = 2.0 * v - band;
        low = 2.0 * p - low;
        return highPass ? x - q * v - p : p;
    }
};

struct PeakPair {
    double l = 0.0, r = 0.0;
    void see(double left, double right, double fall) {
        l = max(abs(left), l * fall);
        r = max(abs(right), r * fall);
    }
};

struct Cavern : Effect {
    static constexpr Info info = {.name = "Cavern",
                                  .id = "com.suppleaudio.cavern",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Stereo reverb with directional reflections, a diffuse swell "
                                      "and three coupled galleries.",
                                  .features = {"reverb", "stereo"},
                                  .channels = {2, 1}};

    Param decay =
        milliseconds("Decay", 180, 24000, 2250)
            .in("Chamber")
            .role({"time"})
            .help("Midrange time to fall 60 dB. Shorten it for a room, lengthen it for a hall.");
    Param size =
        continuous("Size", 2, kMaxSpan, 14, Unit::Meters)
            .curved(Curve::Log)
            .in("Chamber")
            .help("Span of the chamber. Larger spaces separate the echoes without changing Decay.");
    Param preDelay = milliseconds("Pre-delay", 0, kMaxGap, 14)
                         .in("Chamber")
                         .role({"time"})
                         .help(
                             "Extra space before the first reflection. Leave the consonants or "
                             "pick attack clear.");
    Param late = percent("Late", 72)
                     .in("Chamber")
                     .smoothed(20)
                     .help("Blend from the first reflections alone to the diffuse tail alone.");
    Param diffusion = percent("Diffusion", 77)
                          .in("Chamber")
                          .smoothed(20)
                          .help(
                              "Scatter each arrival into many. Lower it for sharper surfaces and "
                              "distinct echoes.");
    Param rise = milliseconds("Rise", 0, kMaxRise, 8)
                     .in("Chamber")
                     .role({"time"})
                     .help(
                         "Spread the start of the late sound over time. High settings swell behind "
                         "the note.");
    Param hold = toggle("Hold", false)
                     .in("Chamber")
                     .help(
                         "Catch the moving tail and stop feeding it. Size, Rise and Pre-delay wait "
                         "for release.");

    Param bassTime =
        percent("Bass time", 103, 25, 200)
            .in("Decay colour")
            .help("Low-frequency decay as a share of Decay. Shorten it to keep bass lines clear.");
    Param bassCorner = frequency("Bass corner", 65, 700, 215)
                           .in("Decay colour")
                           .help("Below this point the bass time takes over from the midrange.");
    Param airTime =
        percent("Air time", 52, 10, 100)
            .in("Decay colour")
            .role({"brightness"})
            .help("High-frequency decay as a share of Decay. Lower values soften the distance.");
    Param airCorner =
        frequency("Air corner", 1200, 12000, 4200)
            .in("Decay colour")
            .help("Above this point the air absorbs more of the high notes on every pass.");
    Param lowCut = frequency("Low cut", 20, 1200, 92)
                       .in("Send")
                       .help("Keep rumble out of the chamber with a 12 dB per octave high-pass.");
    Param highCut = frequency("High cut", 1000, 20000, 15800)
                        .in("Send")
                        .role({"brightness"})
                        .help(
                            "Roll off the top of the send at 12 dB per octave, including the first "
                            "reflections.");

    Param motion = percent("Motion", 24)
                       .in("Movement")
                       .smoothed(75)
                       .help(
                           "Let air currents change the shape and tuning of the tail, from still "
                           "to chorused.");
    Param speed =
        frequency("Speed", 0.035, 1.7, 0.29)
            .in("Movement")
            .role({"rate"})
            .smoothed(40)
            .activeAbove(motion, 0)
            .help("Pace of the independent currents. Slow them down for exposed sustained notes.");
    Param duck = decibels("Duck", 0, 18, 0)
                     .in("Ducking")
                     .smoothed(20)
                     .help(
                         "Maximum reduction of the return while the source plays. Half applies "
                         "near -28 dBFS.");
    Param recovery =
        milliseconds("Recovery", 65, 1800, 350)
            .in("Ducking")
            .role({"time"})
            .activeAbove(duck, 0)
            .help(
                "How slowly the detector relaxes so that the tail fills the gaps between phrases.");

    Param width =
        percent("Width", 100, 0, 160)
            .in("Return")
            .role({"width"})
            .smoothed(20)
            .help("Scale the stereo difference of the return. Its mono sum stays the same.");
    Param trim =
        decibels("Trim", -24, 12, 0)
            .in("Return")
            .role({"level"})
            .smoothed(20)
            .help("Level of the reverberation before the mix, leaving the dry signal alone.");
    Param mix = percent("Mix", 24).in("Return").role({"mix"}).smoothed(20).help(
        "Blend dry sound with the return at constant power. Choose 100% on an effect bus.");

    Param earlyPeak = decibels("Early peak", -120, 36, -120)
                          .in("Meters")
                          .meter()
                          .help("Peak of the first reflections after the early and late blend.");
    Param latePeak = decibels("Late peak", -120, 36, -120)
                         .in("Meters")
                         .meter()
                         .help("Peak of the galleries after the early and late blend.");
    Param wetLeft = decibels("Wet left", -120, 36, -120)
                        .in("Meters")
                        .meter()
                        .help("Left return peak before Mix.");
    Param wetRight = decibels("Wet right", -120, 36, -120)
                         .in("Meters")
                         .meter()
                         .help("Right return peak before Mix.");
    Param outputLeft = decibels("Output left", -120, 36, -120)
                           .in("Meters")
                           .meter()
                           .help("Left output peak after Mix.");
    Param outputRight = decibels("Output right", -120, 36, -120)
                            .in("Meters")
                            .meter()
                            .help("Right output peak after Mix.");
    Param reduction = decibels("Ducking", 0, 18, 0)
                          .in("Meters")
                          .meter()
                          .help("How far the source is pushing down the return now.");
    Param correlation = continuous("Correlation", -1, 1, 0)
                            .in("Meters")
                            .meter()
                            .help("Stereo correlation of the wet sound over a quarter second.");
    Param arrival = milliseconds("First arrival", 0, 200, 0)
                        .in("Meters")
                        .meter()
                        .help("Travel time of the nearest ray, including Pre-delay.");

    Approach front;
    Reservoir tail;
    Array<Cut, 2> highPass, lowPass;
    GainCache gain;
    Slope hp, lp, relax;
    PeakPair reflected, wet, output;
    double rate = 48000.0, spm = 48.0;
    double cutPosition = 1.0, cutStep = 0.0, held = 0.0, holdStep = 0.0;
    double detector = 0.0, attack = 0.0, reductionDb = 0.0;
    double lPower = 0.0, rPower = 0.0, lrPower = 0.0, average = 0.0, fall = 0.0;
    int untilWind = 0, adjust = 0, glideFrames = 0;
    bool fresh = true, waiting = false;

    SharedArray<float, 320> points;
    Shared<int> newest;
    Shared<double> displayRate;
    int point = 0, untilPoint = 0, spacing = 1;

    void prepare() {
        rate = sampleRate();
        spm = rate * 0.001;
        displayRate.set(rate);
        spacing = max(1, roundToInt(rate / 6000.0));
        front.prepare(spm);
        tail.prepare(spm);
        glideFrames = roundToInt(spm * 36.0);
        cutStep = 1.0 / (spm * 35.0);
        holdStep = 1.0 / (spm * 21.0);
        attack = 1.0 - exp(-1.0 / (spm * 7.0));
        average = 1.0 - exp(-1.0 / (spm * 250.0));
        fall = exp(-2.65 / rate);
    }

    void colour() {
        tail.absorb(rate, decay, bassTime, airTime, bassCorner, airCorner, fresh ? 0 : glideFrames);
    }

    void rebuild() {
        waiting = false;
        front.shape(spm, preDelay, size, rise);
        tail.shape(spm, size);
        cutPosition = fresh ? 1.0 : 0.0;
        colour();
    }

    void update() {
        if (fresh) {
            held = hold.on() ? 1.0 : 0.0;
            rebuild();
        } else {
            if (size.changed() || preDelay.changed() || rise.changed()) waiting = true;
            if (decay.changed() || bassTime.changed() || airTime.changed() ||
                bassCorner.changed() || airCorner.changed())
                colour();
        }
        if (fresh || lowCut.changed() || highCut.changed() || recovery.changed()) {
            adjust = fresh ? 0 : glideFrames;
            hp.aim(warp(lowCut, rate), adjust);
            lp.aim(warp(highCut, rate), adjust);
            relax.aim(1.0 - exp(-1.0 / (spm * recovery)), adjust);
        }
        const double longest = decay * max(1.0, bassTime.value());
        const double ends = 2.0 * longest + preDelay + 1300.0;
        setTail(hold.on() ? -1 : ceilToInt(ends * spm));
        // The ducking lets go of ten decades.
        setSettling(lasting(max(ends, 24.0 * recovery) * spm));
    }

    double send(int c, double x) {
        const double body = highPass[c].filter(x * (1.0 - held), hp.value, true);
        return lowPass[c].filter(body, lp.value, false);
    }

    void process(Block& io) {
        const bool stereo = io.channels == 2;
        if (fresh) tail.steer(rate, motion, speed, true);
        fresh = false;
        if (io.slept > 0.0) {
            // The wind blew on.
            const double due = io.slept - untilWind;
            if (due > 0.0) {
                const double steps = ceil(due / kWindStep);
                untilWind = toInt(steps * kWindStep - due);
                tail.blow(steps, kWindStep - untilWind, rate, motion, speed);
            } else {
                untilWind -= toInt(io.slept);
                for (auto& jet : tail.wind) jet.drift(io.slept);
            }
        }
        for (int i = 0; i < io.frames; ++i) {
            // A size edit during Hold must not drain the captured energy.
            if (waiting && cutPosition >= 1.0 && !hold.on()) rebuild();
            if (adjust > 0) {
                const bool last = --adjust == 0;
                hp.advance(last);
                lp.advance(last);
                relax.advance(last);
            }
            if (untilWind == 0) {
                tail.steer(rate, motion.at(i), speed.at(i), false);
                untilWind = kWindStep;
            }
            --untilWind;
            cutPosition = min(1.0, cutPosition + cutStep);
            const double cut = cutPosition * cutPosition * (3.0 - 2.0 * cutPosition);
            held = clamp(held + (hold.on() ? holdStep : -holdStep), 0.0, 1.0);

            const double x = io[0][i], y = stereo ? io[1][i] : x;
            const double l = isFinite(x) ? x : 0.0, r = isFinite(y) ? y : 0.0;
            // Even an unreasonable finite double must fit a float delay.
            const double safeL = clamp(l, -1e12, 1e12), safeR = clamp(r, -1e12, 1e12);
            const double inL = send(0, safeL);
            const double inR = send(1, safeR);
            front.process(inL, inR, diffusion.at(i), cut);
            tail.process(front.field, cut, held);

            const double deep = late.at(i), close = 1.0 - deep;
            const double scale = 1.0 / sqrt(close * close + deep * deep);
            const double earlyGain = scale * close * (1.0 - held);
            const double lateGain = scale * deep;
            const double a = earlyGain * front.left + lateGain * tail.left;
            const double b = earlyGain * front.right + lateGain * tail.right;
            reflected.see(earlyGain * max(abs(front.left), abs(front.right)),
                          lateGain * max(abs(tail.left), abs(tail.right)), fall);

            const double power = 0.5 * (safeL * safeL + safeR * safeR);
            detector += (power - detector) * (power > detector ? attack : relax.value);
            reductionDb = duck.at(i) * detector / (detector + 0.00158489319246111);
            const double level = 0.5 * gain.get(trim.at(i) - reductionDb);
            const double mid = (a + b) * level;
            const double side = stereo ? (a - b) * level * width.at(i) : 0.0;
            const double wl = mid + side, wr = mid - side;
            wet.see(wl, wr, fall);
            if (untilPoint == 0) {
                points[2 * point] = static_cast<float>(wl);
                points[2 * point + 1] = static_cast<float>(wr);
                point = (point + 1) % 160;
                untilPoint = spacing;
            }
            --untilPoint;
            lPower += average * (wl * wl - lPower);
            rPower += average * (wr * wr - rPower);
            lrPower += average * (wl * wr - lrPower);

            const double w = mix.at(i), d = 1.0 - w;
            const double norm = 1.0 / sqrt(d * d + w * w);
            // Adding a zero return can change the sign bit of a dry zero.
            const double outL = w == 0.0 ? l : (d * l + w * wl) * norm;
            const double outR = w == 0.0 ? r : (d * r + w * wr) * norm;
            io[0][i] = outL;
            if (stereo) io[1][i] = outR;
            output.see(outL, outR, fall);
        }
        newest.set(point);
        earlyPeak.set(gainToDb(reflected.l));
        latePeak.set(gainToDb(reflected.r));
        wetLeft.set(gainToDb(wet.l));
        wetRight.set(gainToDb(wet.r));
        outputLeft.set(gainToDb(output.l));
        outputRight.set(gainToDb(output.r));
        const double both = lPower * rPower;
        correlation.set(both < 1e-26 ? 0.0 : clamp(lrPower / sqrt(both), -1.0, 1.0));
        reduction.set(reductionDb);
        arrival.set(front.ray[0].close.to / spm);
    }

    void factoryPatches(Patches& p) {
        p.add("Stone chamber");
        p.add("Close drum room")
            .set(decay, 455)
            .set(size, 3.8)
            .set(preDelay, 1.5)
            .set(late, 61)
            .set(diffusion, 69)
            .set(rise, 0)
            .set(bassTime, 70)
            .set(airTime, 58)
            .set(lowCut, 120)
            .set(motion, 9)
            .set(width, 96)
            .set(mix, 28);
        p.add("Front row")
            .set(decay, 620)
            .set(size, 9.5)
            .set(late, 13)
            .set(diffusion, 76)
            .set(rise, 0)
            .set(bassTime, 88)
            .set(airTime, 59)
            .set(motion, 0)
            .set(airCorner, 2700)
            .set(width, 132)
            .set(mix, 26);
        p.add("Guitar loft")
            .set(decay, 985)
            .set(size, 7.6)
            .set(preDelay, 7)
            .set(late, 62)
            .set(diffusion, 73)
            .set(rise, 3)
            .set(airCorner, 3300)
            .set(airTime, 47)
            .set(lowCut, 147)
            .set(highCut, 9300)
            .set(motion, 18)
            .set(width, 82)
            .set(mix, 23);
        p.add("Silver snare")
            .set(decay, 1280)
            .set(size, 6.4)
            .set(preDelay, 11)
            .set(late, 86)
            .set(diffusion, 99)
            .set(rise, 0)
            .set(bassTime, 71)
            .set(airTime, 83)
            .set(airCorner, 6150)
            .set(lowCut, 235)
            .set(highCut, 18700)
            .set(motion, 11)
            .set(width, 119)
            .set(mix, 28);
        p.add("Piano in oak")
            .set(decay, 1680)
            .set(size, 11.5)
            .set(preDelay, 16)
            .set(late, 67)
            .set(diffusion, 87)
            .set(rise, 9)
            .set(bassTime, 85)
            .set(airTime, 45)
            .set(lowCut, 74)
            .set(highCut, 12300)
            .set(motion, 14)
            .set(speed, 0.18)
            .set(mix, 26);
        p.add("Lead vocal halo")
            .set(decay, 2600)
            .set(size, 13.2)
            .set(preDelay, 61)
            .set(late, 85)
            .set(diffusion, 94)
            .set(rise, 21)
            .set(bassTime, 72)
            .set(bassCorner, 310)
            .set(airTime, 60)
            .set(lowCut, 188)
            .set(highCut, 10900)
            .set(motion, 31)
            .set(speed, 0.33)
            .set(duck, 7.5)
            .set(recovery, 155)
            .set(width, 111)
            .set(mix, 33);
        p.add("Orchestra balcony")
            .set(decay, 2920)
            .set(size, 22)
            .set(late, 77)
            .set(rise, 16)
            .set(diffusion, 88)
            .set(bassTime, 112)
            .set(airTime, 61)
            .set(lowCut, 68)
            .set(motion, 16)
            .set(speed, 0.17)
            .set(mix, 32);
        p.add("Marble chapel")
            .set(decay, 4350)
            .set(size, 31)
            .set(preDelay, 23)
            .set(late, 79)
            .set(diffusion, 91)
            .set(rise, 29)
            .set(bassTime, 118)
            .set(bassCorner, 180)
            .set(airTime, 66)
            .set(lowCut, 88)
            .set(motion, 18)
            .set(speed, 0.16)
            .set(width, 107)
            .set(mix, 31);
        p.add("Echo at the well")
            .set(decay, 1460)
            .set(size, 49)
            .set(preDelay, 124)
            .set(late, 16)
            .set(diffusion, 7)
            .set(rise, 0)
            .set(bassTime, 58)
            .set(airTime, 76)
            .set(lowCut, 255)
            .set(highCut, 7350)
            .set(motion, 8)
            .set(width, 132)
            .set(mix, 22);
        p.add("Drowned bell")
            .set(decay, 5480)
            .set(size, 8.2)
            .set(preDelay, 22)
            .set(late, 94)
            .set(diffusion, 90)
            .set(rise, 44)
            .set(bassTime, 137)
            .set(bassCorner, 305)
            .set(airTime, 17)
            .set(airCorner, 1620)
            .set(lowCut, 68)
            .set(highCut, 2450)
            .set(motion, 53)
            .set(speed, 0.62)
            .set(width, 86)
            .set(mix, 47);
        p.add("Mercury ribbons")
            .set(decay, 3870)
            .set(size, 17)
            .set(preDelay, 32)
            .set(late, 89)
            .set(diffusion, 93)
            .set(rise, 67)
            .set(bassTime, 55)
            .set(airTime, 89)
            .set(lowCut, 265)
            .set(highCut, 17700)
            .set(motion, 96)
            .set(speed, 1.1)
            .set(width, 125)
            .set(duck, 2.5)
            .set(recovery, 120)
            .set(trim, 0.8)
            .set(mix, 53);
        p.add("Last light")
            .set(decay, 9500)
            .set(size, 42)
            .set(preDelay, 28)
            .set(late, 85)
            .set(diffusion, 96)
            .set(rise, 74)
            .set(bassTime, 89)
            .set(airTime, 71)
            .set(lowCut, 143)
            .set(motion, 42)
            .set(mix, 42);
        p.add("Glacial tide")
            .set(decay, 12700)
            .set(size, 34)
            .set(preDelay, 42)
            .set(late, 100)
            .set(diffusion, 100)
            .set(rise, 264)
            .set(bassTime, 72)
            .set(airTime, 77)
            .set(lowCut, 208)
            .set(highCut, 11500)
            .set(motion, 71)
            .set(speed, 0.31)
            .set(width, 134)
            .set(trim, -1.5)
            .set(mix, 51);
        p.add("Return - Amber hall")
            .set(decay, 2610)
            .set(size, 19)
            .set(preDelay, 29)
            .set(late, 74)
            .set(diffusion, 82)
            .set(rise, 15)
            .set(bassTime, 87)
            .set(airTime, 44)
            .set(airCorner, 3270)
            .set(lowCut, 135)
            .set(highCut, 13200)
            .set(width, 106)
            .set(trim, -2)
            .set(mix, 100);
        p.add("Return - Northern sky")
            .set(decay, 22100)
            .set(size, 54)
            .set(preDelay, 18)
            .set(late, 97)
            .set(diffusion, 96)
            .set(rise, 192)
            .set(bassTime, 64)
            .set(airTime, 63)
            .set(lowCut, 184)
            .set(highCut, 9500)
            .set(motion, 63)
            .set(speed, 0.089)
            .set(width, 125)
            .set(trim, -2.5)
            .set(mix, 100);
    }

#include "editor.h"
};

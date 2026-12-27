// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/decay.h"
#include "../../common/script/gain_cache.h"
#include "face.h"
#include "heads.h"

struct Tap {
    Param level = percent("Level", 0)
                      .defaults({27, 48, 100, 0, 32, 57, 0, 26, 0, 0, 0, 0, 0, 0, 0, 0})
                      .help("Strength of this echo within the pattern. Zero mutes it.");
    Param nudge = percent("Nudge", 0, -45, 45)
                      .help("Move this echo early or late by a fraction of one step, after swing.");
    Param pan = percent("Pan", 0, -100, 100)
                    .defaults({0, -54, 31, 0, -77, 58, 0, -23, 0, 0, 0, 0, 0, 0, 0, 0})
                    .help("Place the echo from left to right. Centre preserves its stereo image.");
    Param colour = percent("Colour", 0, -100, 100)
                       .defaults({0, -28, 0, 0, 27, -43, 0, -61, 0, 0, 0, 0, 0, 0, 0, 0})
                       .help("Soften the highs below centre or thin out the lows above it.");
    Param motion = percent("Motion", 0, -100, 100)
                       .defaults({0, 25, -11, 0, 41, -30, 0, 53, 0, 0, 0, 0, 0, 0, 0, 0})
                       .help("Share of Depth for this echo. Negative reverses the sweep.");
};

struct Estuary : Effect {
    static constexpr Info info = {
        .name = "Estuary",
        .id = "com.suppleaudio.estuary",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Paint up to sixteen echoes across one repeating cycle. Each has its own "
            "time, level, pan, colour and motion. The whole pattern feeds back together.",
        .features = {"delay", "chorus", "stereo"},
        .channels = {2, 1}};

    Param sync = toggle("Sync", true)
                     .in("Pattern")
                     .help("Follow the host tempo or set the cycle length in milliseconds.");
    Param division =
        choice("Cycle", {"1/64",   "1/32 T", "1/32",  "1/16 T", "1/32 D", "1/16",  "1/8 T",
                         "1/16 D", "1/8",    "1/4 T", "1/8 D",  "1/4",    "1/2 T", "1/4 D",
                         "1/2",    "1/1 T",  "1/2 D", "1/1",    "1/1 D",  "2/1"},
               14)
            .keys({"n64", "t32", "n32", "t16", "d32", "n16", "t8", "d16", "n8", "t4",
                   "d8",  "n4",  "t2",  "d4",  "n2",  "t1",  "d2", "n1",  "d1", "n2x"})
            .activeWhen(sync)
            .in("Pattern")
            .help(
                "One whole pattern in note values, up to eight seconds. T is triplet, D is "
                "dotted.");
    Param time = milliseconds("Time", 1, 8000, 480)
                     .activeUnless(sync)
                     .in("Pattern")
                     .help("One whole pattern, with at least one millisecond per step.");
    Param steps = integer("Steps", 1, 16, 8)
                      .in("Pattern")
                      .help("Divide the cycle equally. Hidden steps keep their settings.");
    Param swing = percent("Swing", 0, -33, 33)
                      .activeAbove(steps, 1)
                      .in("Pattern")
                      .help("Push or pull the first echo of each pair without moving the second.");

    Param rate = frequency("Rate", 0.025, 8.0, 0.42)
                     .smoothed(30)
                     .in("Motion")
                     .help("Speed of the stereo sweeps, with a different phase for each echo.");
    Param depth =
        milliseconds("Depth", 0, 24, 2.4)
            .curved(Curve::Pow, 2.0)
            .smoothed(35)
            .in("Motion")
            .help("Peak travel at full Motion. Fast sweeps and very short taps limit it.");
    Param drift = percent("Drift", 35)
                      .smoothed(35)
                      .in("Motion")
                      .help("Bend the regular sweep with a slower, independent wave.");
    Param spread = degrees("Spread", 0, 180, 90)
                       .in("Motion")
                       .activeAbove(depth, 0)
                       .help("Phase between stereo sweeps. Zero keeps the pitch together.");
    Param lowCut = frequency("Low Cut", 20, 1200, 115)
                       .in("Return")
                       .help("Roll off lows on the first echo and every repeat. Minimum is flat.");
    Param highCut =
        frequency("High Cut", 400, 22000, 9200)
            .in("Return")
            .help("Roll off highs on the first echo and every repeat. Maximum is flat.");
    Param feedback = percent("Feedback", 29, 0, 94)
                         .smoothed(20)
                         .in("Return")
                         .help("How much of the entire pattern comes back one cycle later.");
    Param cross =
        percent("Cross", 58)
            .smoothed(20)
            .activeAbove(feedback, 0)
            .in("Return")
            .help("Swap sides on each return. Half centres the repeats and full alternates them.");
    Param blur = percent("Blur", 12)
                     .smoothed(25)
                     .activeAbove(feedback, 0)
                     .in("Return")
                     .help("Scatter the returning sound in time, leaving the first pass clear.");
    Param duck =
        decibels("Duck", 0, 24, 5)
            .smoothed(20)
            .in("Output")
            .help("How far to tuck echoes under a loud input. They rise back into the gaps.");
    Param mix = percent("Mix", 20).smoothed(20).in("Output").help(
        "Equal-power blend. Use full wet for a send.");
    Param output = decibels("Output", -24, 12, 0)
                       .smoothed(20)
                       .in("Output")
                       .help("Final trim of both the dry signal and the echoes.");

    Group<Tap, 16> taps = group("Tap");

    Param span = milliseconds("Cycle Length", 1, 8000, 1000)
                     .meter()
                     .in("Readings")
                     .help("Pattern length at the host tempo, including its time limits.");
    Param decay = milliseconds("Decay", 0, 1000000, 0)
                      .meter()
                      .in("Readings")
                      .help("Time for Feedback alone to fall by 60 dB, before filtering and blur.");
    Param ducking = decibels("Duck Reduction", -24, 0, 0)
                        .meter()
                        .in("Readings")
                        .help("Current change in echo level from the input follower.");
    Param leftPeak = decibels("Left Peak", -120, 24, -120)
                         .meter()
                         .in("Readings")
                         .help("Left output peak in dBFS, or the mono output.");
    Param rightPeak = decibels("Right Peak", -120, 24, -120)
                          .meter()
                          .in("Readings")
                          .help("Right output peak in dBFS, or the mono output.");

    Shared<double> measuredTempo, renderRate;
    SharedArray<double, 16> activity, shiftLeft, shiftRight;
    SharedArray<float, 256> inputPeaks;
    Shared<int> headBin, validBins;
    Shared<double> binWidth;

    Kernel kernel;
    History inL, inR;
    Return outL, outR;
    Array<Voice, 16> voices;
    Splice repeat;
    Glide low, high, cutLow, cutHigh, spreadCos, spreadSin;
    GainCache trim, reduction;
    double sr = 48000.0, tempo = 120.0, glide = 0.0, fadeLevel = 0.0;
    int splice = 1, bin = 0, ready = 0;
    double binSamples = 1.0, collected = 0.0, maximum = 0.0;
    double attack = 0.0, release = 0.0, fall = 0.0, follower = 0.0;
    double phase = 0.0, wander = 0.0;
    double lPeak = 0.0, rPeak = 0.0, attenuation = 0.0;
    double lastMix = -1.0, dry = 1.0, wet = 0.0;
    bool fresh = true;

    void prepare() {
        sr = sampleRate();
        kernel.prepare();
        const int length = ceilToInt(kHeard * sr);
        inL.prepare(length);
        outL.prepare(sr, false);
        if (channels() > 1) {
            inR.prepare(length);
            outR.prepare(sr, true);
        }
        glide = 1.0 - exp(-1.0 / (sr * 0.014));
        fadeLevel = 1.0 - exp(-1.0 / (sr * 0.020));
        splice = max(1, roundToInt(sr * 0.024));
        attack = 1.0 - exp(-1.0 / (sr * 0.002));
        release = 1.0 - exp(-1.0 / (sr * 0.10));
        fall = exp(-1.0 / (sr * 0.19));
        for (int k = 0; k < 16; ++k) voices[k].start(k);
    }

    double requestedMs(double bpm) const {
        return sync.on() ? beatsIn(division.index()) * 60000.0 / bpm : time.value();
    }

    double lengthMs(double bpm, double sampleHz) const {
        return cycleMs(requestedMs(bpm), steps.index(), sampleHz);
    }

    double where(int k) const { return offsetAt(k, steps.index(), swing, taps[k].nudge); }

    // The time grid, splice and return are specified in docs/specs/estuary.md.
    void schedule() {
        const double ms = lengthMs(tempo, sr);
        const double samples = ms * 0.001 * sr;
        const int n = steps.index();
        repeat.aim(samples, fresh);
        // The centre of cell one is one division old. Keep enough input history
        // to cover the extra half cell after the end of the cycle.
        const double window = max(1.0, samples * (1.0 + 0.5 / n) / 256.0);
        if (window != binSamples) {
            binSamples = window;
            collected = 0.0;
            maximum = 0.0;
            ready = 0;
        }
        const double reach = travelLimit(depth, rate, sr);
        double last = 0.0;
        for (int k = 0; k < n; ++k) {
            auto& v = voices[k];
            const double at = samples * ((k + 1.0 + where(k)) / n);
            v.head.aim(at, fresh || v.level.value == 0.0);
            if (taps[k].level > 0.0)
                last = max(last, at + abs(taps[k].motion) * excursion(at, reach));
        }
        const double turns = feedback > 0.0 ? log(0.001) / log(feedback) : 0.0;
        span.set(ms);
        decay.set(turns * ms);
        // Allow 60 dB beyond the decay meter, and what the output adds. The
        // diffusers can add about 122 ms of group delay per pass at full
        // blend. Allow separately for ringing on the first diffused pass, even
        // at a very low blend.
        const double lap = samples + blur * 0.14 * sr;
        const double releaseTime = 0.18 + (blur > 0.0 && feedback > 0.0 ? 0.40 : 0.0);
        const double laps = ceil(turns * (2.0 + max(0.0, output.value() + 3.0) / 60.0));
        const double ends =
            max(last, fresh ? 0.0 : 0.5 * sr) + kWing + releaseTime * sr + laps * lap;
        setTail(ceilToInt(ends));
        // A longer cycle, another division or a slower song brings back whatever
        // the lines still hold: the input, and what was fed back at the end. The
        // ducking has let go long before.
        setSettling(lasting(max(ends + kFedBack * sr, kHeard * sr)));
    }

    void update() {
        double power = 0.0;
        const int n = steps.index();
        bool levels = fresh || steps.changed();
        bool timing = sync.changed() || time.changed() || division.changed() || swing.changed() ||
                      feedback.changed() || blur.changed() || depth.changed() || rate.changed() ||
                      output.changed();
        for (int k = 0; k < n; ++k) {
            power += taps[k].level * taps[k].level;
            levels = levels || taps[k].level.changed();
            timing = timing || taps[k].nudge.changed() || taps[k].motion.changed();
        }
        const double scale = levels ? 1.0 / sqrt(max(1.0, power)) : 1.0;
        for (int k = 0; k < 16; ++k) {
            auto& v = voices[k];
            const auto& t = taps[k];
            const bool snap = fresh || v.level.value == 0.0;
            if (levels) v.level.aim(k < n ? t.level * scale : 0.0, fresh);
            if (snap && (k >= n || t.level == 0.0)) continue;
            if (snap || t.pan.changed()) v.position(t.pan, snap);
            if (snap || t.motion.changed()) v.motion.aim(t.motion, snap);
            if (snap || t.colour.changed()) v.colour.aim(t.colour, sr, snap);
        }
        if (fresh || spread.changed()) {
            spreadCos.aim(cos(spread * pi / 180.0), fresh);
            spreadSin.aim(sin(spread * pi / 180.0), fresh);
        }
        if (fresh || lowCut.changed()) {
            low.aim(corner(lowCut, sr), fresh);
            cutLow.aim(lowCut <= 20.0 ? 0.0 : 1.0, fresh);
        }
        if (fresh || highCut.changed()) {
            high.aim(corner(highCut, sr), fresh);
            cutHigh.aim(highCut >= 22000.0 ? 0.0 : 1.0, fresh);
        }
        if (timing || levels) schedule();
    }

    void process(Block& io) {
        const bool stereo = io.channels > 1;
        const double bpm = io.transport.tempo;
        const double valid = isFinite(bpm) && bpm > 0.0 ? bpm : 120.0;
        if (valid != tempo) {
            tempo = valid;
            schedule();
        }
        // The heads may start anywhere when nothing is to be heard.
        const bool initial = fresh || io.slept > 0.0;
        fresh = false;
        if (io.slept > 0.0) {
            // The sweeps went on meanwhile.
            const double turn = twoPi * rate * io.slept / sr;
            phase = fmod(phase + turn, twoPi);
            wander = fmod(wander + 0.61803398875 * turn, twoPi);
        }
        for (int i = 0; i < io.frames; ++i) {
            const double a = io[0][i];
            const double b = stereo ? io[1][i] : a;
            const double l = isFinite(a) ? a : 0.0;
            const double r = isFinite(b) ? b : 0.0;
            const double peak = min(8.0, max(abs(l), abs(r)));
            maximum = max(peak, maximum);
            collected += 1.0;
            if (collected >= binSamples) {
                collected -= binSamples;
                inputPeaks[bin] = static_cast<float>(maximum);
                maximum = 0.0;
                bin = (bin + 1) & 255;
                ready = min(256, ready + 1);
            }
            follower += (peak - follower) * (peak > follower ? attack : release);
            if (follower < 1e-25) follower = 0.0;
            const double busy = min(1.0, follower * 4.0);
            attenuation = -duck.at(i) * busy * (2.0 - busy);

            const double hz = rate.at(i);
            const double amount = 0.5 * drift.at(i);
            const double sa = (1.0 - amount) * sin(phase), ca = (1.0 - amount) * cos(phase);
            const double sb = amount * sin(wander), cb = amount * cos(wander);
            phase += twoPi * hz / sr;
            wander += twoPi * hz * 0.61803398875 / sr;
            if (phase >= twoPi) phase -= twoPi;
            if (wander >= twoPi) wander -= twoPi;
            const double reach = travelLimit(depth.at(i), hz, sr);
            const double together = spreadCos.tick(glide), apart = spreadSin.tick(glide);

            double sumL = 0.0, sumR = 0.0;
            for (int k = 0; k < 16; ++k) {
                auto& v = voices[k];
                const bool waking = v.level.value == 0.0;
                if (waking && v.level.gate.goal == 0.0) continue;
                const double gain = v.level.tick(fadeLevel);
                if (gain == 0.0) {
                    v.peak = 0.0;
                    v.colour.left.state = 0.0;
                    v.colour.right.state = 0.0;
                    continue;
                }
                const bool start = waking || (initial && i == 0) || v.head.starting();
                const double fade = v.head.tick(splice);
                const double bend = v.motion.tick(glide);
                const double shiftL = bend * (sa * v.cp + ca * v.sp + sb * v.cw + cb * v.sw);
                v.colour.tick(glide);
                const double readL =
                    v.offsetL.hear(inL, kernel, v.head, fade, reach, shiftL, start);
                const double x = v.colour.paint(readL, v.colour.left);
                double vl = x * gain, vr = vl;
                if (stereo) {
                    const double normal = bend * (ca * v.cp - sa * v.sp - cb * v.cw + sb * v.sw);
                    const double shiftR = together * shiftL + apart * normal;
                    const double readR =
                        v.offsetR.hear(inR, kernel, v.head, fade, reach, shiftR, start);
                    const double y = v.colour.paint(readR, v.colour.right);
                    const double width = v.side.tick(glide);
                    const double toL = v.left.tick(glide), toR = v.right.tick(glide);
                    if (width == 1.0) {
                        vr = gain * y;
                    } else {
                        const double mid = 0.5 * (x + y), side = 0.5 * (x - y) * width;
                        vl = gain * (mid * toL + side);
                        vr = gain * (mid * toR - side);
                    }
                }
                sumL += vl;
                sumR += vr;
                v.peak = max(max(abs(vl), abs(vr)), v.peak * fall);
            }
            inL.push(clamp(l, -8.0, 8.0));
            if (stereo) inR.push(clamp(r, -8.0, 8.0));

            const double fade = repeat.tick(splice);
            const double fl = outL.listen(kernel, repeat, fade, blur.at(i));
            const double fr = stereo ? outR.listen(kernel, repeat, fade, blur.at(i)) : fl;
            const double f = feedback.at(i), swap = cross.at(i);
            const double lc = low.tick(glide), hc = high.tick(glide);
            const double bass = cutLow.tick(glide), treble = cutHigh.tick(glide);
            const double echoL = outL.send(sumL + f * lerp(fl, fr, swap), lc, hc, bass, treble);
            const double echoR =
                stereo ? outR.send(sumR + f * lerp(fr, fl, swap), lc, hc, bass, treble) : echoL;

            const double balance = mix.at(i);
            if (lastMix != balance) {
                lastMix = balance;
                dry = balance >= 1.0 ? 0.0 : cos(balance * 0.5 * pi);
                wet = balance <= 0.0 ? 0.0 : sin(balance * 0.5 * pi);
            }
            const double gain = trim.get(output.at(i));
            const double level = wet * reduction.get(attenuation);
            const double yL = gain * (balance <= 0.0 ? l : dry * l + level * echoL);
            const double yR = gain * (balance <= 0.0 ? r : dry * r + level * echoR);
            io[0][i] = yL;
            if (stereo) io[1][i] = yR;
            lPeak = max(abs(yL), lPeak * fall);
            rPeak = max(abs(yR), rPeak * fall);
        }
        leftPeak.set(gainToDb(lPeak));
        rightPeak.set(gainToDb(rPeak));
        ducking.set(attenuation);
        measuredTempo.set(tempo);
        renderRate.set(sr);
        headBin.set(bin);
        validBins.set(ready);
        binWidth.set(binSamples);
        for (int k = 0; k < 16; ++k) {
            const auto& v = voices[k];
            activity[k] = v.peak;
            shiftLeft[k] = v.offsetL.current;
            shiftRight[k] = stereo ? v.offsetR.current : v.offsetL.current;
        }
    }

    // The editor holds a brush stroke from press to release, even if it runs
    // off the lane. A fast stroke still paints every intervening division.
    // Rows take 0 to 5, dials 10 to 21 in panel order.
    static constexpr int kCycle = 22, kCount = 23, kSwing = 24, kSync = 25, kFree = 26;
    static constexpr int kReverse = 27, kEarlier = 28, kLater = 29, kClear = 30;
    int hover = -1, held = -1, cell = 0, previous = 0;
    double brush = 0.0, anchor = 0.0, dragX = 0.0, dragY = 0.0;
    bool fine = false, erasing = false, grabbed = false, slider = false;
    Array<double, 16> muted;

    void editor(Editor& e) { e.size(984, 614); }

    double spacing() const { return (kEnd - kStart) / steps.index(); }
    double centre(int k) const { return kStart + (k + 0.5) * spacing(); }
    double point(int k) const { return centre(k) + where(k) * spacing(); }
    double laneY(int row) const { return 322.0 + (row - 2) * 44.0; }
    double editorRate() const { return renderRate.get() > 0.0 ? renderRate.get() : 48000.0; }
    double editorTempo() const { return measuredTempo.get() > 0.0 ? measuredTempo.get() : 120.0; }
    double shownMs() const { return lengthMs(editorTempo(), editorRate()); }
    double sweep(int k) const {
        const double hz = editorRate();
        const double at = echoMs(k) * 0.001 * hz;
        return excursion(at, travelLimit(depth, rate, hz)) * abs(taps[k].motion);
    }
    double echoMs(int k) const { return shownMs() * ((k + 1.0 + where(k)) / steps.index()); }

    const Param& control(int id) const {
        if (id == 10) return rate;
        if (id == 11) return depth;
        if (id == 12) return drift;
        if (id == 13) return spread;
        if (id == 14) return lowCut;
        if (id == 15) return highCut;
        if (id == 16) return feedback;
        if (id == 17) return cross;
        if (id == 18) return blur;
        if (id == 19) return duck;
        if (id == 20) return mix;
        if (id == 21) return output;
        if (id == kCycle) {
            if (sync.on()) return division;
            return time;
        }
        if (id == kCount) return steps;
        return swing;
    }

    const Param& lane(int row, int k) const {
        if (row == 1) return taps[k].nudge;
        if (row == 2) return taps[k].pan;
        if (row == 3) return taps[k].colour;
        if (row == 4) return taps[k].motion;
        return taps[k].level;
    }

    int column(double x) const {
        return clamp(floorToInt((x - kStart) / spacing()), 0, steps.index() - 1);
    }

    int hit(const Pointer& p) const {
        if (p.over(kStart - 3, 83, kEnd - kStart + 6, 349)) {
            if (p.y() < 115) return 5;
            if (p.y() < 260) return 0;
            if (p.y() < 300) return 1;
            return 2 + floorToInt((p.y() - 300) / 44);
        }
        for (int k = 0; k < 12; ++k) {
            if (p.over(dialX(k) - 36, 499, 72, 108)) return 10 + k;
        }
        if (p.over(363, 9, 140, 57)) return kCycle;
        if (p.over(518, 9, 96, 57)) return kCount;
        if (p.over(629, 9, 122, 57)) return kSwing;
        if (p.over(239, 28, 55, 34)) return kSync;
        if (p.over(294, 28, 54, 34)) return kFree;
        if (p.over(735, 435, 72, 29)) return kReverse;
        if (p.over(810, 435, 36, 29)) return kEarlier;
        if (p.over(847, 435, 36, 29)) return kLater;
        if (p.over(886, 435, 72, 29)) return kClear;
        return -1;
    }

    bool anyEcho() const {
        for (int k = 0; k < steps.index(); ++k)
            if (taps[k].level > 0.0) return true;
        return false;
    }

    bool anyMotion() const {
        for (int k = 0; k < steps.index(); ++k)
            if (taps[k].level > 0.0 && taps[k].motion != 0.0) return true;
        return false;
    }

    void toggleTap(int k, bool on) {
        if (!on && taps[k].level > 0.0) muted[k] = taps[k].level;
        taps[k].level.edit(on ? (muted[k] > 0.0 ? muted[k] : 0.8) : 0.0);
    }

    void transform(int action) {
        const int n = steps.index();
        if (action == kClear) {
            const bool restore = !anyEcho();
            bool haveMemory = false;
            for (int k = 0; k < n; ++k) {
                if (restore) {
                    taps[k].level.edit(muted[k]);
                    if (muted[k] > 0.0) haveMemory = true;
                } else {
                    muted[k] = taps[k].level;
                    taps[k].level.edit(0.0);
                }
            }
            if (restore && !haveMemory) taps[0].level.edit(1.0);
            return;
        }
        Array<double, 16> original;
        for (int row = 0; row <= 5; ++row) {
            for (int k = 0; k < n; ++k) original[k] = row == 5 ? muted[k] : lane(row, k).value();
            for (int k = 0; k < n; ++k) {
                const int from =
                    action == kReverse ? n - 1 - k : wrap(k + (action == kEarlier ? 1 : -1), n);
                if (row == 5)
                    muted[k] = original[from];
                else
                    lane(row, k).edit(original[from]);
            }
        }
    }

    double strokeValue(int row, double y) const {
        if (erasing) return 0.0;
        if (row == 0) return clamp((kBottom - y) / kHeight, 0.0, 1.0);
        const double value = clamp((laneY(row) - y) / 16.0, -1.0, 1.0);
        return abs(value) < 0.085 ? 0.0 : value;
    }

    void stroke(const Pointer& p, bool start) {
        if (fine) {
            const double d = held == 1 ? p.x() - dragX : dragY - p.y();
            lane(held, cell).editNormalized(anchor + d * 0.001);
        } else if (held == 1) {
            const double swingPart = offsetAt(cell, steps.index(), swing, 0.0);
            const double from = clamp((anchor - 0.5) * 0.9 + swingPart, -0.45, 0.45);
            const double d = (grabbed ? from + (p.x() - dragX) / spacing()
                                      : (p.x() - centre(cell)) / spacing()) -
                             swingPart;
            if (!start || !grabbed || erasing)
                taps[cell].nudge.edit(erasing || abs(d) < 0.024 ? 0.0 : clamp(d, -0.45, 0.45));
        } else {
            cell = column(p.x());
            const double target = strokeValue(held, p.y());
            if (!start && cell != previous) {
                const int count = abs(cell - previous);
                for (int j = 1; j < count; ++j) {
                    const int k = previous + (cell > previous ? j : -j);
                    lane(held, k).edit(lerp(brush, target, (1.0 * j) / count));
                }
            }
            lane(held, cell).edit(target);
            brush = target;
            previous = cell;
        }
    }

    void wheel(const Pointer& p, int id) {
        const double d = p.wheel() * (p.shift() ? 0.004 : 0.03);
        if (id >= 0 && id <= 5) {
            const auto& value = lane(id, cell);
            value.editNormalized(value.normalized() + d);
        } else if (id == kCount || (id == kCycle && sync.on())) {
            control(id).edit(control(id).value() + round(p.wheel()));
        } else if (id >= 10 && id <= kSwing) {
            const auto& value = control(id);
            value.editNormalized(value.normalized() + d);
        }
    }

    void pointer(const Pointer& p) {
        const auto action = p.action();
        if (action == PointerAction::Release || action == PointerAction::Leave) {
            held = -1;
            hover = action == PointerAction::Release ? hit(p) : -1;
            return;
        }
        if (action == PointerAction::Drag) {
            if (held >= 0 && held <= 4) {
                stroke(p, false);
            } else if (held >= 10 && held <= kSwing) {
                const double vertical = dragY - p.y();
                const double horizontal = p.x() - dragX;
                const double delta =
                    held == kSwing ? horizontal + vertical : vertical + 0.3 * horizontal;
                const double change = slider ? horizontal / 102.0 : delta * (fine ? 0.001 : 0.005);
                control(held).editNormalized(anchor + change);
            }
            return;
        }
        hover = hit(p);
        cell = column(p.x());
        if (action == PointerAction::Wheel) {
            wheel(p, hover);
            return;
        }
        if (action != PointerAction::Press) return;
        held = hover;
        dragX = p.x();
        dragY = p.y();
        erasing = p.alt();
        fine = p.shift() && !erasing;
        slider = held == kSwing && dragY >= 47 && !fine;
        if (held >= 0 && held <= 4) {
            const auto& value = lane(held, cell);
            anchor = value.normalized();
            grabbed = held == 1 && p.within(point(cell), 272, 7);
            if (p.doubleClick()) {
                value.reset();
                held = -1;
            } else {
                stroke(p, true);
            }
        } else if (held == 5) {
            toggleTap(cell, taps[cell].level <= 0.0);
        } else if (held >= 10 && held <= kSwing) {
            const auto& value = control(held);
            const bool cycle = held == kCycle;
            const double x = p.x();
            const bool minus = cycle ? x < 387 : x < 542;
            const bool plus = cycle ? x >= 479 : x >= 590;
            if ((cycle || held == kCount) && (minus || plus)) {
                if (cycle && !sync.on())
                    time.edit((minus ? time.value() : shownMs()) +
                              (minus ? -1.0 : 1.0) * (fine ? 0.1 : 1.0));
                else
                    value.edit(value.value() + (minus ? -1.0 : 1.0));
                held = -1;
            } else if (p.doubleClick()) {
                value.reset();
                held = -1;
            } else {
                anchor = value.normalized();
                if (slider && !p.within(639.0 + anchor * 102.0, 55, 6)) {
                    anchor = clamp((x - 639.0) / 102.0, 0.0, 1.0);
                    value.editNormalized(anchor);
                }
            }
        } else if (held == kSync || held == kFree) {
            sync.edit(held == kSync ? 1.0 : 0.0);
        } else if (held >= kReverse) {
            transform(held);
        }
    }

    void header(Canvas& g, int focus) const {
        brand(g);
        const double bpm = editorTempo();
        digits(g, sync.on() ? format("%.1f BPM", bpm) : "FREE TIME", 293.5, 17, kFaint, 10.8,
               TextAlign::Center);
        g.fillStyle(kInk);
        g.fillRoundRect(239, 28, 109, 34, 6);
        for (int k = 0; k < 2; ++k) {
            const bool chosen = (k == 0) == sync.on();
            const double x = 241 + 53.0 * k;
            g.fillStyle(chosen ? kSea : focus == kSync + k ? kRule : kInk);
            g.fillRoundRect(x, 30, 52, 30, 4);
            caption(g, k == 0 ? "Sync" : "Free", x + 26, 45, chosen ? kInk : kFaint, 12.5,
                    TextAlign::Center);
        }
        const double requested = requestedMs(bpm), actual = shownMs();
        const char* label = requested > actual   ? "CYCLE   MAX 8 s"
                            : requested < actual ? format("CYCLE   MIN %.2f ms", actual)
                                                 : "CYCLE";
        const char* period = sync.on()      ? division.text()
                             : time < 100.0 ? format("%.2f ms", time.value())
                                            : format("%.1f ms", time.value());
        stepper(g, label, period, 363, 140, focus == kCycle, requested != actual);
        stepper(g, "STEPS", format("%d", steps.index()), 518, 96, focus == kCount, false);
        caption(g, "SWING", 690, 17, focus == kSwing ? kSea : kFaint, 10.6, TextAlign::Center);
        const bool paired = steps.index() > 1;
        digits(g,
               !paired              ? "--"
               : abs(swing) < 0.005 ? "0%"
                                    : format("%+.0f%%", swing * 100.0),
               690, 38, paired ? kText : kFaint, 14.0, TextAlign::Center);
        g.setStroke(0x334d5c, 2.8);
        g.strokeLine(639, 55, 741, 55);
        g.setStroke(kFaint, 1.0);
        g.strokeLine(690, 51, 690, 59);
        const double dot = 639 + swing.normalized() * 102.0;
        g.setStroke(kSea, 2.8);
        if (paired && abs(dot - 690.0) > 0.5) g.strokeLine(690, 55, dot, 55);
        g.fillStyle(paired ? kSea : kRule);
        g.fillCircle(dot, 55, focus == kSwing ? 5.4 : 4.2);
        meterStrip(g, leftPeak, rightPeak);
    }

    void ribbon(Canvas& g, int row, bool hot, int selected) const {
        const double y = laneY(row);
        const int n = steps.index();
        const int colour = laneColour(row);
        laneName(g, row, y);
        g.setStroke(kRule, 1.0);
        g.strokeLine(kStart, y, kEnd, y);
        g.beginPath();
        for (int k = 0; k < n; ++k) {
            const double x = centre(k);
            const double to = y - 16.0 * lane(row, k).value();
            if (k == 0) {
                g.moveTo(kStart, to);
                g.lineTo(x, to);
            } else {
                const double middle = x - spacing() * 0.5;
                const double from = y - 16.0 * lane(row, k - 1).value();
                g.bezierCurveTo(middle, from, middle, to, x, to);
            }
        }
        g.lineTo(kEnd, y - 16.0 * lane(row, n - 1).value());
        g.setStroke(colour, hot ? 1.9 : 1.45);
        g.globalAlpha(hot ? 0.95 : 0.7);
        g.stroke();
        g.lineTo(kEnd, y);
        g.lineTo(kStart, y);
        g.closePath();
        g.fillStyle(colour);
        g.globalAlpha(hot ? 0.19 : 0.11);
        g.fill();
        g.globalAlpha(1.0);
        for (int k = 0; k < n; ++k) {
            const double x = centre(k), top = y - 16.0 * lane(row, k).value();
            const bool on = taps[k].level > 0.0;
            const bool lit = hot && k == selected;
            g.fillStyle(on || lit ? colour : kInk);
            g.fillCircle(x, top, lit ? 5.7 : 4.1);
            g.setStroke(lit ? kText : on ? kInk : blend(kInk, colour, 0.65), 1.5);
            g.stroke();
        }
    }

    void incoming(Canvas& g) const {
        const int count = validBins.get();
        if (count < 2) return;
        const double width = (kEnd - kStart) / (shownMs() * 0.001 * editorRate());
        const double pixel = binWidth.get() * width;
        g.setStroke(0x5193a6, 1.15);
        g.beginPath();
        for (int age = 0; age < count; ++age) {
            const double x = kStart + (age + 0.5) * pixel - 0.5 * spacing();
            const double peak = inputPeaks[(headBin.get() - age - 1) & 255];
            const double y = kBottom - 34.0 * sqrt(min(1.0, peak));
            if (age == 0)
                g.moveTo(x, y);
            else
                g.lineTo(x, y);
        }
        g.globalAlpha(0.45);
        g.stroke();
        g.lineTo(kStart + (count - 0.5) * pixel - 0.5 * spacing(), kBottom);
        g.lineTo(kStart - spacing() * 0.5, kBottom);
        g.closePath();
        g.globalAlpha(0.22);
        g.fillStyle(0x56a8b5);
        g.fill();
        g.globalAlpha(1.0);
    }

    void travelBar(Canvas& g, int k, double scale, bool solo) const {
        const double half = sweep(k) * scale;
        if (half < 3.0 || taps[k].level == 0.0) return;
        // A deep sweep can cross several other taps. Show its whole reach when
        // selected and only its own cell in the overview.
        const double x = point(k);
        const double a = max(solo ? kStart : centre(k) - 0.47 * spacing(), x - half);
        const double b = min(solo ? kEnd : centre(k) + 0.47 * spacing(), x + half);
        g.fillStyle(0x513f71);
        g.fillRoundRect(a, 268.5, b - a, 7.0, 2.0);
        g.setStroke(kLilac, 1.3);
        if (a == x - half) g.strokeLine(a, 268.5, a, 275.5);
        if (b == x + half) g.strokeLine(b, 268.5, b, 275.5);
        if (renderRate.get() <= 0.0) return;
        const double left = x + shiftLeft[k] * scale;
        const double right = x + shiftRight[k] * scale;
        g.fillStyle(kText);
        if (left >= a && left <= b) g.fillCircle(left, 270.0, 1.7);
        if (right >= a && right <= b) g.fillCircle(right, 274.0, 1.7);
    }

    void board(Canvas& g, int focus, int selected) const {
        const int n = steps.index();
        const bool over = focus >= 0 && focus <= 5;
        g.linearGradient(0, 84, 0, 464, 0x0e2632, 0x091720);
        g.fillRoundRect(17, 80, 950, 388, 11);
        g.setStroke(0x2b4551, 1.0);
        g.stroke();
        g.fillStyle(kInk);
        g.fillRect(kStart, 115, kEnd - kStart, 317);
        for (int k = 0; k < n; ++k) {
            const bool on = taps[k].level > 0.0;
            const bool lit = over && selected == k;
            const double x = centre(k);
            g.fillStyle(lit ? 0x1a3641 : 0x0e202c);
            if (lit || k % 2 == 0) g.fillRect(x - spacing() * 0.5, 115, spacing(), 317);
            if (k > 0) {
                g.setStroke(0x1c3542, 0.8);
                g.strokeLine(x - spacing() * 0.5, 115, x - spacing() * 0.5, 431);
            }
            if (lit && focus == 5) {
                g.fillStyle(kRule);
                g.fillRoundRect(x - 19, 86, 38, 24, 5);
            }
            g.fillStyle(on ? kSea : 0x456574);
            g.fillCircle(x - 10, 98, 2.4);
            digits(g, format("%02d", k + 1), x + 4, 98, on ? kText : kFaint, 12.6,
                   TextAlign::Center);
        }
        caption(g, "ECHO", 32, 98, kFaint, 10.8, TextAlign::Left);
        g.setStroke(kRule, 1.0);
        g.strokeLine(29, 115, kEnd, 115);
        g.strokeLine(29, 260, kEnd, 260);
        for (int j = 0; j <= 3; ++j) g.strokeLine(29, 300 + 44 * j, kEnd, 300 + 44 * j);
        laneName(g, 0, kBottom - kHeight * 0.5);
        laneName(g, 1, 280);
        for (int j = 0; j <= 4; ++j) {
            const double y = kBottom - kHeight * 0.25 * j;
            g.setStroke(j % 2 == 0 ? 0x233f4a : 0x192f3c, 0.9);
            g.strokeLine(kStart, y, kEnd, y);
        }
        g.save();
        g.clip(kStart - 3, 116, kEnd - kStart + 6, 143);
        incoming(g);
        for (int k = 0; k < n; ++k) {
            const auto& t = taps[k];
            crest(g, point(k), spacing(), t.level, t.pan, t.colour, t.motion, activity[k],
                  over && k == selected);
        }
        g.restore();
        const double scale = (kEnd - kStart) / (shownMs() * 0.001 * editorRate());
        const bool solo = focus == 1 || focus == 4;
        for (int k = 0; k < n; ++k) {
            const double x = centre(k), w = spacing() * 0.43;
            g.setStroke(kRule, 1.5);
            g.strokeLine(x - w, 272, x + w, 272);
            if (!solo) travelBar(g, k, scale, false);
        }
        if (solo) travelBar(g, selected, scale, true);
        for (int k = 0; k < n; ++k) {
            const double x = centre(k), real = point(k);
            const bool on = taps[k].level > 0.0;
            const bool lit = focus == 1 && k == selected;
            g.setStroke(kFaint, 1.0);
            g.strokeLine(x, 269, x, 275);
            g.setStroke(kSea, 1.8);
            if (abs(real - x) > 0.1) g.strokeLine(x, 272, real, 272);
            diamond(g, real, 272, lit ? 5.9 : 4.2, lit ? kText : on ? kSea : 0x577784);
            const double ms = echoMs(k);
            const char* value = ms < 10.0 || (n <= 12 && ms < 100.0) ? format("%.2f", ms)
                                : ms < 1000.0 || n <= 12             ? format("%.1f", ms)
                                                                     : format("%.0f", ms);
            digits(g, value, x, 288, on ? kText : kFaint, 10.9, TextAlign::Center);
        }
        for (int row = 2; row <= 4; ++row) ribbon(g, row, row == focus, selected);
    }

    void hint(Canvas& g, int focus, int selected) const {
        const double y = 450;
        if (focus >= 0 && focus <= 5) {
            const auto& p = lane(focus, selected);
            caption(g, p.name(), 32, y, laneColour(focus), 11.6, TextAlign::Left);
            digits(g, p.text(), 150, y, kText, 11.7, TextAlign::Left);
            digits(g, format("%.2f ms", echoMs(selected)), 228, y, kText, 11.7, TextAlign::Left);
            const Array<const char*, 6> hints = {
                "Paint across steps. Alt erases. Shift makes fine moves.",
                "Slide a diamond to move one echo. Alt centres the nudge.",
                "Paint left below the line, right above. Alt centres.",
                "Below softens highs. Above thins lows. Alt clears.",
                "Negative reverses the sweep. Alt holds pitch still.",
                "Click an echo number to mute it or bring it back."};
            g.fillStyle(kFaint);
            g.font(11.5);
            if (focus == 4) {
                const double travel = sweep(selected) * 1000.0 / editorRate();
                digits(g, format("+/- %.2f ms", travel), 335, y, kLilac, 11.7, TextAlign::Left);
                g.font(11.5);
                g.fillStyle(kFaint);
                g.fillText(depth <= 0.0 ? "Raise Depth to hear the sweep." : hints[focus], 453, y);
            } else
                g.fillText(hints[focus], 335, y);
        } else {
            const double cycle = shownMs();
            digits(g, format("%.1f ms", cycle), 32, y, kSea, 11.9, TextAlign::Left);
            const Array<const char*, 21> hints = {
                "Sweep frequency. Every echo begins at its own phase.",
                "Maximum travel for a full stroke in the Motion lane.",
                "Blend in a slower wave for an uneven, drifting pitch.",
                "Stereo phase in degrees. Turn fully left to keep pitch together.",
                "Cut bass from each pass. Turn fully left for a flat response.",
                "Soften each pass. Turn fully right for a flat response.",
                "Return the entire phrase one cycle later.",
                "At 50% repeats meet in the centre. At 100% they swap sides.",
                "Diffuse the repeats while keeping the original pattern distinct.",
                "Let the input push echoes down, then hear them fill the gaps.",
                "Blend the original and echoes. Turn fully right on a send.",
                "Trim the combined signal after the blend.",
                "Drag up or down to change the whole cycle. Arrows step through values.",
                "Divide one cycle into equal steps. Hidden steps keep their settings.",
                "Push or pull the first echo of each pair. The second stays on time.",
                "Lock the whole pattern to the host tempo. D is dotted and T is triplet.",
                "Set the whole pattern in milliseconds, independent of tempo.",
                "Reverse the order of the steps in every lane.",
                "Move the whole pattern one step earlier, wrapping at the start.",
                "Move the whole pattern one step later, wrapping at the end.",
                "Clear the levels. Click again to recall them while this editor is open."};
            const char* note =
                focus >= 10 && focus <= kClear
                    ? hints[focus - 10]
                    : "Paint across a lane. Slide diamonds to move echoes. Alt erases.";
            if (focus >= 10 && focus <= 13) {
                if (!anyMotion())
                    note =
                        "Paint Motion above or below the line on an audible step to hear a sweep.";
                else if (depth <= 0.0 && focus != 11)
                    note = "Raise Depth to hear the sweeps.";
            }
            if ((focus == 17 || focus == 18) && feedback <= 0.0)
                note = "Raise Feedback to hear the return.";
            if (focus == kCycle && requestedMs(editorTempo()) < cycle)
                note = "The cycle is at its minimum. Use fewer steps for shorter times.";
            g.font(11.9);
            g.fillStyle(kFaint);
            g.align(TextAlign::Left, TextBaseline::Middle);
            g.fillText(note, 130, y);
            if ((focus == 16 || focus < 0) && feedback > 0.0)
                digits(g, format("60 dB in %.2f s", cycle * 0.001 * log(0.001) / log(feedback)),
                       708, y, kBlue, 11.4, TextAlign::Right);
            if (focus == 19)
                digits(g, format("%.1f dB", ducking.value()), 708, y, kSea, 11.4, TextAlign::Right);
        }
        for (int j = 0; j < 4; ++j) {
            const double x = j == 0 ? 737.0 : j == 1 ? 812.0 : j == 2 ? 849.0 : 888.0;
            const double w = j == 0 || j == 3 ? 68.0 : 32.0;
            const bool lit = focus == kReverse + j;
            g.fillStyle(lit ? 0x285261 : 0x172e3a);
            g.fillRoundRect(x, y - 11, w, 22, 5);
            if (j == 1 || j == 2)
                arrow(g, x + w * 0.5, y, j == 1 ? -1.0 : 1.0, kText);
            else
                caption(g,
                        j == 0      ? "Reverse"
                        : anyEcho() ? "Clear"
                                    : "Recall",
                        x + w * 0.5, y, lit ? kSea : kText, 11.2, TextAlign::Center);
        }
    }

    void draw(Canvas& g) {
        const int focus = held >= 0 ? held : hover;
        const int selected = clamp(cell, 0, steps.index() - 1);
        g.linearGradient(0, 0, 0, 615, 0x132937, 0x0e1c29);
        g.fillRect(0, 0, 984, 614);
        g.lineCap(LineCap::Round);
        g.lineJoin(LineJoin::Round);
        header(g, focus);
        board(g, focus, selected);
        hint(g, focus, selected);
        headingBar(g, "MOTION", 24, 306, kLilac);
        headingBar(g, "RETURN", 339, 704, kBlue);
        headingBar(g, "OUTPUT", 732, 955, kSea);
        const bool moving = anyMotion();
        for (int k = 0; k < 12; ++k) {
            const bool active =
                k < 4 ? moving && (k == 1 || depth > 0.0) : (k != 7 && k != 8) || feedback > 0.0;
            dial(g, control(10 + k), k, focus == 10 + k, active);
        }
    }

#include "patterns.h"
};

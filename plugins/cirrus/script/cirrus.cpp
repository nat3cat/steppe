// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/decay.h"
#include "../../common/script/entry.h"
#include "../../common/script/lettering.h"
#include "../../common/script/note_name.h"
#include "../../common/script/spectrum.h"
#include "filter.h"

#include "strip.h"

#include "layout.h"
#include "plot.h"

struct Cirrus : Effect {
    static constexpr Info info = {
        .name = "Cirrus",
        .id = "com.suppleaudio.cirrus",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Sixteen-band dynamic EQ with independent stereo and mid-side filters, external "
            "sidechain and a multi-resolution spectrum analyzer.",
        .features = {"equalizer", "stereo"},
        .sidechain = true};

    Param output = decibels("Output", -30, 18, 0)
                       .modulated()
                       .smoothed(20)
                       .help("Trim the processed signal after gain matching.");
    Param amount =
        percent("Amount", 100, 0, 150)
            .modulated()
            .help("Scale all static and dynamic gains together. Cuts and notches stay in place.");
    Param match =
        toggle("Match", false).help("Balance input and EQ power over a few seconds, within 12 dB.");
    Param monitor =
        choice("Monitor", {"EQ", "Bypass", "Difference"}, 0)
            .keys({"eq", "bypass", "difference"})
            .help("Listen to the result, only the EQ change before trim, or the dry signal.");
    Param solo =
        integer("Listen", 0, 16, 0)
            .help("Audition the detector of a band in isolation. Zero returns to the mix.");
    Param source = choice("Analyzer", {"Output", "Input", "External", "Off"}, 0)
                       .help("Trace output, input or the external key, or stop collecting audio.");
    Param correction =
        decibels("Compensation", -12, 12, 0).meter().help("Trim applied by gain matching.");
    Group<Band, kBands> bands = group("Band");
    Params<kBands> movement = decibels("Movement", -36, 36, 0)
                                  .meter()
                                  .help("Additional gain applied by this band's detector.");

    void factoryPatches(Patches& p) {
        p.add("Flat");
        p.add("Voice • Close mic")
            .set(bands[0].enabled, true)
            .set(bands[0].shape, "low_cut")
            .set(bands[0].slope, "db18")
            .set(bands[0].freq, 71)
            .set(bands[1].enabled, true)
            .set(bands[1].freq, 238)
            .set(bands[1].gain, -1.2)
            .set(bands[1].dynamic, true)
            .set(bands[1].threshold, -29)
            .set(bands[1].range, -3)
            .set(bands[2].enabled, true)
            .set(bands[2].freq, 3920)
            .set(bands[2].gain, 1.8)
            .set(bands[3].enabled, true)
            .set(bands[3].shape, "high_shelf")
            .set(bands[3].freq, 9850)
            .set(bands[3].gain, 1.5);
        p.add("Sibilance • Two regions")
            .set(bands[0].enabled, true)
            .set(bands[0].freq, 4850)
            .set(bands[0].q, 2.1)
            .set(bands[0].dynamic, true)
            .set(bands[0].range, -4)
            .set(bands[0].threshold, -33)
            .set(bands[0].attack, 1.6)
            .set(bands[0].release, 67)
            .set(bands[1].enabled, true)
            .set(bands[1].shape, "high_shelf")
            .set(bands[1].freq, 7200)
            .set(bands[1].dynamic, true)
            .set(bands[1].range, -7)
            .set(bands[1].threshold, -34)
            .set(bands[1].attack, 0.6)
            .set(bands[1].release, 84);
        p.add("Kick pocket • External key")
            .set(bands[0].enabled, true)
            .set(bands[0].freq, 64)
            .set(bands[0].q, 1.2)
            .set(bands[0].dynamic, true)
            .set(bands[0].threshold, -36)
            .set(bands[0].range, -5)
            .set(bands[0].attack, 1.5)
            .set(bands[0].release, 110)
            .set(bands[0].key, "external");
        p.add("Mix • Open sides")
            .set(bands[0].enabled, true)
            .set(bands[0].shape, "low_cut")
            .set(bands[0].freq, 90)
            .set(bands[0].channel, "side")
            .set(bands[0].slope, "db12")
            .set(bands[1].enabled, true)
            .set(bands[1].freq, 325)
            .set(bands[1].gain, -0.8)
            .set(bands[1].channel, "mid")
            .set(bands[1].q, 0.65)
            .set(bands[2].enabled, true)
            .set(bands[2].shape, "high_shelf")
            .set(bands[2].channel, "side")
            .set(bands[2].gain, 1.6)
            .set(bands[2].freq, 6100);
        p.add("Drum bus • Lift and settle")
            .set(bands[0].enabled, true)
            .set(bands[0].shape, "low_shelf")
            .set(bands[0].freq, 93)
            .set(bands[0].gain, 2)
            .set(bands[1].enabled, true)
            .set(bands[1].freq, 374)
            .set(bands[1].gain, -1.8)
            .set(bands[2].enabled, true)
            .set(bands[2].freq, 2850)
            .set(bands[2].q, 0.75)
            .set(bands[2].dynamic, true)
            .set(bands[2].range, 2.5)
            .set(bands[2].threshold, -28)
            .set(bands[2].attack, 0.75)
            .set(bands[2].release, 52);
        p.add("String section • Dark silk")
            .set(bands[0].enabled, true)
            .set(bands[0].shape, "tilt")
            .set(bands[0].freq, 1900)
            .set(bands[0].gain, -2.4)
            .set(bands[1].enabled, true)
            .set(bands[1].freq, 2970)
            .set(bands[1].q, 1.52)
            .set(bands[1].dynamic, true)
            .set(bands[1].threshold, -34)
            .set(bands[1].range, -3.8);
    }

    Array<Strip, kBands> strip;
    Array<int, kBands> running;
    Shape scratch;  // a band's sections, to see how long they ring
    int count = 0, grid = 0, audition = -1;
    double glide = 0.0, step = 0.0, powerTime = 0.0, peakTime = 0.0;
    double inPower = 0.0, eqPower = 0.0, compensation = 0.0, trim = 1.0, lastDb = 0.0;
    double bypassMix = 0.0, difference = 0.0, peakL = 0.0, peakR = 0.0;
    bool starting = true;
    SpectrumTap analyzer;
    SharedArray<float, 24576> samples;
    Shared<int> written;
    Shared<double> rate, meterL, meterR;
    SharedArray<float, kBands> detectorLevel;
    Shared<bool> externalPresent;

    void prepare() {
        const double sr = sampleRate();
        rate.set(sr);
        analyzer.tune(sr);
        glide = 1.0 - exp(-8.0 / (0.009 * sr));
        step = 1.0 / (0.004 * sr);
        powerTime = 1.0 - exp(-1.0 / (1.25 * sr));
        peakTime = exp(-1.0 / (0.45 * sr));
    }

    // How long the bands ring, tuned as they are asked to be, and how long the
    // moving ones take back to rest: their detectors fall below the lowest
    // threshold, then the extra gain falls away.
    void last() {
        Decay rings;
        double loudest = 0.0, back = 0.0;
        for (int j = 0; j < count; ++j) {
            const auto& s = strip[running[j]];
            if (!s.want.active && running[j] != audition) continue;
            const double most = s.want.gain + max(0.0, s.want.depth);
            loudest += max(0.0, most);
            scratch.design(s.want.type, exp2(s.want.pitch), exp2(s.want.width), most, s.want.slope);
            if (s.want.active)
                for (int k = 0; k < scratch.count; ++k) scratch.sections[k].ring(rings);
            if (!s.want.dynamics && running[j] != audition) continue;
            Decay detector;
            detector.integrators(tan(pi * exp2(s.want.pitch)), 1.0 / max(0.35, exp2(s.want.width)));
            if (running[j] == audition) rings.add(detector.slowest);
            // Its mean goes by the band's period, and at most eight frames.
            detector.add(max(8.0, 0.5 * exp2(-s.want.pitch)));
            // From 36 dB to a millionth of one.
            const double fall = s.want.dynamics ? -8.0 * 17.5 / log(1.0 - s.want.fall) : 0.0;
            back = max(back, detector.time(24.0) + fall);
        }
        // A band on its way to where it is asked to be still rings as it was.
        const double tail = rings.time(loudest) + 0.02 * sampleRate();
        setTail(lasting(tail));
        // Gain matching remembers the level of what came before.
        setSettling(lasting(max(max(tail, back), (match.on() ? 40.0 : 0.5) * sampleRate())));
    }

    void update() {
        count = 0;
        audition = solo.index() - 1;
        if (audition >= 0 && !bands[audition].enabled.on()) audition = -1;
        for (int i = 0; i < kBands; ++i) {
            auto& s = strip[i];
            s.want.read(bands[i], amount.value(), sampleRate());
            if (s.want.active || s.wet > 0.0 || s.solo > 0.0 || i == audition) {
                running[count] = i;
                ++count;
            } else {
                s.ready = false;
                s.movement = 0.0;
                s.level = -120.0;
            }
        }
        last();
    }

    void process(Block& io) {
        const bool stereo = io.channels == 2;
        const bool key = io.sidechainConnected;
        externalPresent.set(key);
        const double bypassTarget = monitor.index() == 1 ? 1.0 : 0.0;
        const double diffTarget = monitor.index() == 2 ? 1.0 : 0.0;
        const double relax = powerTime * 12.0;
        const int tap = source.index();
        for (int i = 0; i < io.frames; ++i) {
            const double dryL = isFinite(io[0][i]) ? io[0][i] : 0.0;
            const double dryR = stereo ? (isFinite(io[1][i]) ? io[1][i] : 0.0) : dryL;
            const double keyL = key && isFinite(io.sidechain(0)[i]) ? io.sidechain(0)[i] : 0.0;
            const double keyR = !stereo                               ? keyL
                                : key && isFinite(io.sidechain(1)[i]) ? io.sidechain(1)[i]
                                                                      : 0.0;
            double l = dryL, r = dryR;
            double cueL = 0.0, cueR = 0.0, cueMix = 0.0;
            for (int j = 0; j < count; ++j) {
                const int b = running[j];
                strip[b].run(l, r, dryL, dryR, keyL, keyR, grid == 0, starting, glide, step,
                             audition == b, cueL, cueR, cueMix);
            }
            inPower += (dryL * dryL + dryR * dryR - inPower) * powerTime;
            eqPower += (l * l + r * r - eqPower) * powerTime;
            if (grid == 0) {
                double target = 0.0;
                if (match.on() && inPower > 1e-12)
                    target = clamp(10.0 * log10(inPower / max(1e-14, eqPower)), -12.0, 12.0);
                compensation = towards(compensation, target, relax);
            }
            const double db = output.at(i) + compensation;
            if (db != lastDb) {
                lastDb = db;
                trim = dbToGain(db);
            }
            bypassMix = starting ? bypassTarget : walk(bypassMix, bypassTarget, step);
            difference = starting ? diffTarget : walk(difference, diffTarget, step);
            const double g = trim + difference * (1.0 - trim);
            l = l * g - difference * dryL;
            r = r * g - difference * dryR;
            if (cueMix > 0.0) {
                l = l * max(0.0, 1.0 - cueMix) + cueL / max(1.0, cueMix);
                r = r * max(0.0, 1.0 - cueMix) + cueR / max(1.0, cueMix);
            }
            l = l * (1.0 - bypassMix) + bypassMix * dryL;
            r = r * (1.0 - bypassMix) + bypassMix * dryR;
            io[0][i] = l;
            if (stereo) io[1][i] = r;
            if (tap != 3)
                analyzer.push(samples,
                              tap == 1   ? dryL
                              : tap == 2 ? keyL
                                         : l,
                              tap == 1   ? dryR
                              : tap == 2 ? keyR
                                         : r);
            peakL = max(abs(l), peakL * peakTime);
            peakR = max(abs(r), peakR * peakTime);
            starting = false;
            grid = (grid + 1) & 7;
        }
        written.set(analyzer.clock);
        correction.set(compensation);
        meterL.set(gainToDb(peakL));
        meterR.set(gainToDb(peakR));
        for (int j = 0; j < kBands; ++j) {
            movement[j].set(strip[j].movement * strip[j].wet);
            detectorLevel[j] = static_cast<float>(strip[j].level);
        }
    }
#include "edit.h"
#include "gesture.h"
#include "graph.h"
#include "panel.h"
};

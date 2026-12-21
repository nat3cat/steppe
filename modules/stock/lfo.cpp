// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Address random values by cycle, so locating into a song and playing up to
// the same point agree. Neighbouring cycles share the ends of a smooth span.
double randomLevel(int cycle, int salt) {
    int bits = (cycle ^ salt) + 1735194073;
    bits = (bits ^ shr(bits, 16)) * 1015072437;
    bits = (bits ^ shr(bits, 13)) * 1726654099;
    bits = bits ^ shr(bits, 15);
    return shr(bits, 8) / 8388607.5 - 1.0;
}

double wave(int kind, double t, double skew, int cycle, int salt) {
    if (kind < 2) {
        const double ramp = t <= skew ? t / skew : (1.0 - t) / (1.0 - skew);
        return kind == 0 ? -cos(pi * ramp) : 2.0 * ramp - 1.0;
    }
    if (kind == 2) return 1.0 - 2.0 * t;
    if (kind == 3) return 2.0 * t - 1.0;
    if (kind == 4) return t < skew ? 1.0 : -1.0;
    const double a = randomLevel(cycle, salt);
    if (kind == 5) return a;
    return lerp(a, randomLevel(cycle + 1, salt), t * t * (3.0 - 2.0 * t));
}

double cycleBeats(int note) {
    if (note < 10) return exp2(6.0 - note);
    if (note < 14) return 3.0 * exp2(10.0 - note);
    return (4.0 / 3.0) * exp2(14.0 - note);
}

struct Lfo : Module {
    static constexpr ModuleInfo info = {
        .name = "LFO",
        .id = "com.suppleaudio.rack.lfo",
        .vendor = "Supple Audio",
        .description =
            "Spread seven moving shapes across voices, free, in song time or driven by phase.",
        .tags = {"modulation", "lfo", "sync", "random"}};

    Param shape =
        choice("Shape",
               {"Sine", "Triangle", "Saw", "Ramp", "Square", "Stepped Random", "Smooth Random"}, 0)
            .keys({"sine", "triangle", "saw", "ramp", "square", "stepped_random", "smooth_random"})
            .in("Wave")
            .help(
                "Saw falls and Ramp rises. A cable blends adjacent shapes. Random changes each "
                "cycle.");
    Param rate = frequency("Rate", 0.01, 100, 1)
                     .in("Timing")
                     .help("Free speed in Hz, overridden by Sync or Phase In.");
    Param sync = toggle("Sync", false)
                     .in("Timing")
                     .help(
                         "Follow song position while playing. While stopped, keep moving from the "
                         "cursor at song tempo.");
    Param division =
        choice("Division",
               {"16/1", "8/1", "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
                "1/2 dotted", "1/4 dotted", "1/8 dotted", "1/16 dotted", "1/2 triplet",
                "1/4 triplet", "1/8 triplet", "1/16 triplet"},
               6)
            .keys({"d16_1", "d8_1", "d4_1", "d2_1", "d1_1", "d1_2", "d1_4", "d1_8", "d1_16",
                   "d1_32", "d1_2_dotted", "d1_4_dotted", "d1_8_dotted", "d1_16_dotted",
                   "d1_2_triplet", "d1_4_triplet", "d1_8_triplet", "d1_16_triplet"})
            .activeWhen(sync)
            .in("Timing")
            .help("One cycle per note. A quarter note takes one beat.");
    Param offset = degrees("Offset", 0, 360, 0)
                       .in("Wave")
                       .help("Advance the start in degrees. Drag the display to place it.");
    Param width = percent("Width", 50, 1, 99)
                      .in("Wave")
                      .help(
                          "Set the peak time of Sine and Triangle or the high part of Square. "
                          "Shift-drag the display.");
    Param voices =
        integer("Voices", 1, 16, 1)
            .in("Spread")
            .help("Minimum channel count, read from voice one at each 32-frame grid line.");
    Param spread =
        percent("Spread", 100)
            .in("Spread")
            .help("At 100% all channels share a cycle evenly. At zero their phases match.");
    Param polarity = choice("Polarity", {"Bipolar", "Unipolar"}, 0)
                         .in("Output")
                         .help("Choose -1 to 1 or 0 to 1 before Level.");
    Param level = percent("Level", 100)
                      .smoothed(10)
                      .in("Output")
                      .help("Output depth as a percentage of the full swing.");

    Input reset =
        gateIn("Reset").help("A rising edge restarts the cycle and random sequence from Offset.");
    Input drive = phaseIn("Phase In")
                      .withKey("phase_in")
                      .help(
                          "Use this 0 to 1 ramp in place of the clock. Wraps in either direction "
                          "count cycles.");
    Output out = cvOut("Out").help("The shaped wave at the selected polarity and level.");
    Output phase = phaseOut("Phase").help("Position from 0 to 1 including each channel's offset.");
    Output trigger = gateOut("Trigger").help("A 1 ms pulse at a reset or cycle boundary.");

    struct Osc {
        Trigger restart;
        Pulse edge;
        double accumulator = 0.0;
        int turns = 0;
        double origin = 0.0;
        double previous = 0.0;
        int wraps = 0;
        bool driving = false;
        int cycle = 0;
        bool ready = false;
    };
    Array<Osc, 16> lane;
    int count = 0;
    double cursor = 0.0;
    double audition = 0.0;
    bool stopped = false;
    int salt = 0;
    Shared<int> displaySeed;
    Shared<int> displayCycle;
    Shared<int> active;
    SharedArray<double, 16> marker;
    SharedArray<double, 16> value;

    void prepare() { salt = seed(); }

    // Keep the free accumulator in Hz-samples. Integer rates then wrap on
    // the exact frame even after hours of playback.
    double position(Osc& v, int i, int c, bool retrig, double beat) {
        if (retrig) {
            v.accumulator = 0.0;
            v.turns = 0;
            v.wraps = 0;
            v.origin = beat;
        }
        if (drive.connected()) {
            const double incoming = clamp(drive[c][i], 0.0, 1.0);
            if (!retrig && v.driving) {
                if (incoming - v.previous < -0.5) ++v.wraps;
                if (incoming - v.previous > 0.5) --v.wraps;
            }
            v.driving = true;
            v.previous = incoming;
            return v.wraps + incoming;
        }
        v.driving = false;
        if (sync.on()) return (beat - v.origin) / cycleBeats(roundToInt(division.at(i, c)));
        const double now = v.turns + v.accumulator / sampleRate();
        v.accumulator += rate.at(i, c);
        if (v.accumulator >= sampleRate()) {
            v.accumulator -= sampleRate();
            ++v.turns;
        }
        return now;
    }

    void process(int frames) {
        const Transport t = gridTransport();
        if (count == 0 || t.offset == 0) count = roundToInt(voices.at(0, 0));
        const int n = max(channels(), count);
        out.setChannels(n);
        phase.setChannels(n);
        trigger.setChannels(n);
        const double step = t.tempo / (60.0 * sampleRate());
        // Ignore small stopped-host position jitter, but follow explicit moves.
        if (!t.playing && (!stopped || abs(t.beats - cursor) > 0.01 * t.tempo / 60.0)) {
            cursor = t.beats;
            audition = cursor;
        }
        stopped = !t.playing;
        for (int i = 0; i < frames; ++i) {
            const double beat = stopped ? audition : t.beats + (t.offset + i) * step;
            if (stopped) audition += step;
            for (int c = 0; c < n; ++c) {
                Osc& v = lane[c];
                const bool retrig = v.restart.rose(reset[c][i]);
                const double base = position(v, i, c, retrig, beat);
                const double total = base + offset.at(i, c) / 360.0 + spread.at(i, c) * c / n;
                const double whole = floor(total);
                const double f = total - whole;
                const int cycle = floorToInt(whole);
                if (retrig || (v.ready && cycle != v.cycle)) v.edge.fire();
                v.ready = true;
                v.cycle = cycle;
                const double mix = shape.at(i, c);
                const int k = floorToInt(mix);
                const double w = width.at(i, c);
                const int key = salt + c * 1476689;
                double y = wave(k, f, w, cycle, key);
                if (mix > k) y = lerp(y, wave(k + 1, f, w, cycle, key), mix - k);
                if (polarity.at(i, c) >= 0.5) y = 0.5 + 0.5 * y;
                out[c][i] = level.at(i, c) * y;
                phase[c][i] = f;
                trigger[c][i] = v.edge.next();
            }
        }
        active.set(n);
        displayCycle.set(lane[0].cycle);
        displaySeed.set(salt);
        for (int c = 0; c < n; ++c) {
            marker[c] = phase[c][frames - 1];
            value[c] = out[c][frames - 1];
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Slow Sweep").set(rate, 0.1);
        p.add("Bar Swell").set(shape, "triangle").set(sync, true).set(division, "d1_1");
        p.add("Quadrature").set(voices, 4).set(spread, 100).set(rate, 0.5);
        p.add("Random Steps").set(shape, "stepped_random").set(sync, true).set(division, "d1_8");
        p.add("Drift").set(shape, "smooth_random").set(rate, 0.2).set(voices, 8).set(spread, 37);
        p.add("Trance Gate")
            .set(shape, "square")
            .set(sync, true)
            .set(division, "d1_16")
            .set(width, 40)
            .set(polarity, "unipolar");
    }

    void panel(Panel& p) {
        p.size(240, 364);
        p.display(8, 32, 224, 72);
        p.choice(shape, 10, 112, 144, 22);
        p.toggle(sync, 160, 112, 70, 22);
        p.knob(rate, 42, 164);
        p.knob(offset, 120, 164);
        p.knob(width, 198, 164);
        p.knob(voices, 42, 230);
        p.knob(spread, 120, 230);
        p.knob(level, 198, 230);
        p.choice(division, 10, 272, 100, 22);
        p.choice(polarity, 116, 272, 114, 22);
        p.input(reset, 24, 326);
        p.input(drive, 72, 326);
        p.output(out, 120, 326);
        p.output(phase, 168, 326);
        p.output(trigger, 216, 326);
    }

    double guide(double f, int relative) {
        const double v =
            wave(shape.index(), f, width.value(), displayCycle.get() + relative, displaySeed.get());
        return level.value() * (polarity.index() == 1 ? 0.5 + 0.5 * v : v);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 224, 72, Theme::ground, Theme::recess);
        // A single sample-and-hold cycle is just a flat line. Show the
        // neighbouring cycles and mark the one playing in the middle.
        const bool random = shape.index() >= 5;
        const double span = random ? 208.0 / 5.0 : 208.0;
        const double left = random ? 16.0 + 2.0 * span : 16.0;
        if (random) {
            g.fillStyle(Theme::raised);
            g.fillRect(left, 37, span, 62);
        }
        g.setStroke(Theme::line, 1);
        const int divisions = random ? 5 : 4;
        for (int k = 0; k <= divisions; ++k) {
            const double x = 16.0 + 208.0 * k / divisions;
            g.strokeLine(x, 37, x, 99);
        }
        g.strokeLine(16, 68, 224, 68);
        const double origin = left + span * offset.value() / 360.0;
        g.setStroke(Theme::accent2, 1.5);
        g.strokeLine(origin, 37, origin, 99);
        g.fillStyle(Theme::accent2);
        g.fillCircle(origin, 38, 2.5);
        g.setStroke(Theme::modulation, 1.8);
        g.beginPath();
        const int side = random ? 2 : 0;
        const int points = random ? 42 : 208;
        g.moveTo(16, 68 - 27 * guide(0, -side));
        for (int k = -side; k <= side; ++k) {
            for (int j = 0; j <= points; ++j) {
                const double f = j * 1.0 / points;
                g.lineTo(left + span * (k + f), 68 - 27 * guide(f, k));
            }
        }
        g.stroke();
        const int n = active.get() > 0 ? active.get() : voices.index();
        for (int k = n - 1; k >= 0; --k) {
            const double start = offset.value() / 360.0 + spread.value() * k / n;
            const double pos = active.get() > 0 ? marker[k] : start - floor(start);
            const double v = active.get() > 0 ? value[k] : guide(pos, 0);
            g.fillStyle(k == 0 ? Theme::text : Theme::accent);
            g.fillCircle(left + span * pos, 68 - 27 * v, k == 0 ? 3.6 : 2.3);
        }
    }

    bool holding = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) holding = false;
        if (p.action() == PointerAction::Press) holding = p.over(8, 32, 224, 72);
        if (!holding || (p.action() != PointerAction::Press && p.action() != PointerAction::Drag))
            return;
        const double span = shape.index() >= 5 ? 208.0 / 5.0 : 208.0;
        const double f = clamp(0.5 + (p.x() - 120.0) / span, 0.0, 1.0);
        if (p.shift())
            width.editNormalized(clamp((f - 0.01) / 0.98, 0.0, 1.0));
        else
            offset.edit(f * 360.0);
    }
};

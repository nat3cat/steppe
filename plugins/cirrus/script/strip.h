// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kBands = 16;

struct Band {
    Param enabled = toggle("Enabled", false).help("Put a node on the graph.");
    Param bypass = toggle("Bypass", false)
                       .activeWhen(enabled)
                       .help("Keep the node in place without processing its band.");
    Param shape = choice("Shape",
                         {"Bell", "Low Shelf", "High Shelf", "Tilt", "Low Cut", "High Cut", "Notch",
                          "Band Pass", "All Pass"},
                         0)
                      .activeWhen(enabled)
                      .help("All Pass rotates phase without changing level.");
    Param freq = frequency("Frequency", 10, 24000, 1000)
                     .modulated()
                     .activeWhen(enabled)
                     .help("Centre or corner in Hz, limited to 45% of the sample rate.");
    Param gain = decibels("Gain", -24, 24, 0)
                     .modulated()
                     .activeWhen(shape, {"Bell", "Low Shelf", "High Shelf", "Tilt"})
                     .help("Static gain. Tilt splits this difference equally around the pivot.");
    Param q =
        continuous("Q", 0.12, 40, 1)
            .curved(Curve::Log)
            .modulated()
            .activeWhen(enabled)
            .help(
                "Width or resonance. 1 is flat on shelves and cuts. Shelves stop at 3, cuts at 4.");
    Param slope = choice("Slope",
                         {"6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct",
                          "48 dB/oct", "72 dB/oct", "96 dB/oct"},
                         3)
                      .keys({"db6", "db12", "db18", "db24", "db36", "db48", "db72", "db96"})
                      .activeWhen(shape, {"Low Cut", "High Cut"})
                      .help("Roll-off per octave. The single pole at 6 dB/oct has no resonance.");
    Param channel = choice("Channel", {"Stereo", "Mid", "Side", "Left", "Right"}, 0)
                        .activeWhen(enabled)
                        .help("Process the pair, centre, width or one speaker.");
    Param dynamic = toggle("Dynamic", false)
                        .activeWhen(shape, {"Bell", "Low Shelf", "High Shelf", "Tilt"})
                        .help("Move the gain when energy in the band crosses the threshold.");
    Param range = decibels("Range", -24, 24, -6)
                      .activeWhen(dynamic)
                      .help("Additional cut or boost at 12 dB over threshold.");
    Param threshold = decibels("Threshold", -90, 0, -30)
                          .activeWhen(dynamic)
                          .help("The band starts moving at this peak-equivalent level.");
    Param attack = milliseconds("Attack", 0.1, 500, 12)
                       .activeWhen(dynamic)
                       .help("How quickly the extra gain follows a rising level.");
    Param release = milliseconds("Release", 5, 3000, 140)
                        .activeWhen(dynamic)
                        .help("Time for the extra gain to fall by about two thirds.");
    Param key = choice("Source", {"Input", "External"}, 0)
                    .activeWhen(dynamic)
                    .help("Listen to this frequency in the input or in an external sidechain.");
};

double towards(double from, double to, double weight) {
    return abs(from - to) < 0.000001 ? to : from + (to - from) * weight;
}

double walk(double from, double to, double step) { return from + clamp(to - from, -step, step); }

struct Settings {
    bool active = false, dynamics = false, external = false;
    int type = 0, slope = 0, channel = 0;
    double pitch = 0.0, width = 0.0, gain = 0.0, depth = 0.0;
    double threshold = -30.0, rise = 0.0, fall = 0.0;
    void read(const Band& p, double scale, double rate) {
        active = p.enabled.on() && !p.bypass.on();
        type = p.shape.index();
        channel = p.channel.index();
        slope = isEdge(type) ? p.slope.index() : 0;
        pitch = log2(min(p.freq.value(), 0.45 * rate) / rate);
        width = log2(min(qLimit(type), p.q.value()));
        gain = hasGain(type) ? scale * p.gain : 0.0;
        dynamics = p.dynamic.on() && hasGain(type);
        external = dynamics && p.key.index() == 1;
        threshold = p.threshold;
        depth = dynamics ? clamp(scale * p.range, -36.0 - gain, 36.0 - gain) : 0.0;
        rise = 1.0 - exp(-8000.0 / (rate * p.attack));
        fall = 1.0 - exp(-8000.0 / (rate * p.release));
    }
};

struct Strip {
    Settings want;
    Shape shape;
    Memory left, right;
    Section detector;
    Charge senseL, senseR;
    int type = 0, slope = 0, channel = 0;
    double pitch = 0.0, width = 0.0, gain = 0.0, wet = 0.0;
    double movement = 0.0, power = 0.0, average = 0.0, integration = 0.0, level = -120.0;
    double solo = 0.0;
    bool ready = false, retune = false, tracking = false, key = false;

    void restart() {
        left.clear();
        right.clear();
        tracking = false;
        type = want.type;
        channel = want.channel;
        slope = want.slope;
        pitch = want.pitch;
        width = want.width;
        gain = want.gain;
        movement = 0.0;
        power = 0.0;
        average = 0.0;
        level = -120.0;
        ready = true;
        retune = true;
    }

    // This grid belongs to the stream. A host split in the middle of eight
    // frames changes neither the detector's integration nor the glides.
    void control(double glide) {
        const double f = towards(pitch, want.pitch, glide);
        const double q = towards(width, want.width, glide);
        const double db = towards(gain, want.gain, glide);
        const bool retarget = retune || pitch != f || width != q;
        const bool changed = retarget || gain != db;
        retune = false;
        pitch = f;
        width = q;
        gain = db;
        if (retarget) {
            const double t = exp2(f);
            const double k = 1.0 / max(0.35, exp2(q));
            if (type == kLowShelf || type == kHighCut)
                detector.tune(tan(pi * t), sqrt(2.0), 0.0, 0.0, 1.0);
            else if (type == kHighShelf || type == kLowCut)
                detector.tune(tan(pi * t), sqrt(2.0), 1.0, -sqrt(2.0), -1.0);
            else
                detector.tune(tan(pi * t), k, 0.0, k, 0.0);
            integration = 1.0 - exp(-min(1.0, 16.0 * t));
        }
        const double previous = movement;
        if (want.dynamics) {
            average += (power * 0.25 - average) * integration;
            level = 10.0 * log10(average + 1e-12);
            const double amount = clamp((level - want.threshold) / 12.0, 0.0, 1.0);
            const double target = want.depth * amount * amount * (3.0 - 2.0 * amount);
            movement =
                towards(previous, target, abs(target) > abs(previous) ? want.rise : want.fall);
        } else if (previous != 0.0) {
            movement = towards(previous, 0.0, glide);
        }
        power = 0.0;
        if (changed || previous != movement)
            shape.design(type, exp2(f), exp2(q), clamp(db + movement, -36.0, 36.0), slope);
    }

    void run(double& l, double& r, double inputL, double inputR, double keyL, double keyR,
             bool tick, bool first, double glide, double step, bool listen, double& cueL,
             double& cueR, double& cueMix) {
        if (!ready) {
            restart();
            if (first) {
                wet = want.active ? 1.0 : 0.0;
                solo = listen ? 1.0 : 0.0;
            }
        }
        const bool switchFilter =
            type != want.type || channel != want.channel || slope != want.slope;
        wet = walk(wet, want.active && !switchFilter ? 1.0 : 0.0, step);
        solo = walk(solo, listen ? 1.0 : 0.0, step);
        if (wet == 0.0 && switchFilter) restart();
        // Events can be many blocks apart. Forget dormant filter charge
        // here as well as in update(), even if the host sends no edits.
        if (wet == 0.0 && !want.active && solo == 0.0) {
            ready = false;
            movement = 0.0;
            level = -120.0;
            return;
        }
        const bool detect = want.dynamics || solo > 0.0;
        if (detect && (!tracking || key != want.external)) {
            senseL.clear();
            senseR.clear();
            key = want.external;
            power = 0.0;
            average = 0.0;
            level = -120.0;
        }
        tracking = detect;
        if (tick || retune) control(glide);
        if (detect) {
            const double a = want.external ? keyL : inputL;
            const double b = want.external ? keyR : inputR;
            const double dl = senseL.run(detector, projected(a, b, channel));
            const double dr = channel == kStereo ? senseR.run(detector, b) : dl;
            power += 0.5 * (dl * dl + dr * dr);
            if (solo > 0.0) {
                cueL += dl * solo;
                cueR += dr * solo;
                cueMix += solo;
            }
        }
        if (wet == 0.0) return;
        if (channel == kStereo) {
            l += (left.filter(shape, l) - l) * wet;
            r += (right.filter(shape, r) - r) * wet;
        } else {
            const double x = projected(l, r, channel);
            addProjection(l, r, channel, (left.filter(shape, x) - x) * wet);
        }
    }
};

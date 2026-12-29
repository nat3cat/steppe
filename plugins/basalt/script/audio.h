// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Channel {
    Amplifier amp;
    Motor speaker;
    double next = 0.;
    Radiation cone;
    Microphone a, b;
    double first = 0., second = 0., x = 0., head = 0.;

    void prepare(double sr) {
        a.prepare(sr);
        b.prepare(sr);
    }
    // While the inputs agree, both cabinets hear the same loudspeaker.
    // Keep both histories current so the first stereo sample only needs
    // the small circuit and filter states.
    void split(const Channel& mono) {
        amp = mono.amp;
        speaker = mono.speaker;
        a = mono.a;
        b = mono.b;
        next = mono.next;
    }
    void load(double sample, const Circuit& p) {
        x = next;
        next = sample;
        if (p.on > 0.) amp.lead.load(clamp(x, -128., 128.), clamp(next, -128., 128.), p);
    }
    void capture(const Circuit& p, const Driver& model, const Scene& s) {
        head = p.on == 1. ? amp.out : lerp(x, amp.out, p.on);
        speaker.run(clamp(head, -128., 128.), model);
        cone.write(speaker);
        first = a.take(cone, s.shot[s.current].a, s.shot[1 - s.current].a, s.mix);
        second = b.take(cone, s.shot[s.current].b, s.shot[1 - s.current].b, s.mix);
    }
};

Channel l, r;
Circuit circuit;
Rails rails;
Driver model;
Scene stageView;
GainCache level;
int factor = 0, stride = 0;
double click = 0., flip = 1., top = 0., drop = 0., slow = 0.;
bool first = true, common = true;
double inverse = 1.;
Array<double, 5> tap;
int listening = -1, fadeFrames = 1, toGo = 0;
int hold = 0, hang = 0, marker = 0;
Shared<int> pointerAt;
Shared<double> srView;
SharedArray<float, 512> travel, fromA, fromB;

void prepare() {
    const double sr = sampleRate();
    srView.set(sr);
    l.prepare(sr);
    r.prepare(sr);
    setLatency(kDelay);
    stageView.prepare(sr);
    fadeFrames = max(1, roundToInt(.005 * sr));
    click = 1. / fadeFrames;
    drop = dbToGain(-24. / sr);
    hang = roundToInt(.31 * sr);
}

void update() {
    const Array<int, 4> times = {1, 2, 4, 8};
    const int steps = times[quality.index()];
    if (steps != factor) {
        factor = steps;
        inverse = 1. / factor;
        circuit.prepare(sampleRate(), factor);
    }
    setTail(ceilToInt(.9 * sampleRate()));
}

void point() {
    Aim x, y;
    x.move(aKind.index(), aRadius.value(), aDepth.value(), aAim.value());
    y.move(bKind.index(), bRadius.value(), bDepth.value(), bAim.value());
    stageView.frame(x, y, align.on(), model.radius);
}

double route(const Channel& v, double b, double trim) const {
    const double mic =
        v.first * (tap[0] * (1. - b) + tap[1]) + v.second * flip * (tap[0] * b + tap[2]);
    return (mic + v.head * tap[3]) * trim + v.x * tap[4];
}

// Fading all taps over the same remaining time keeps their weights
// summing to one even if a third tap interrupts a crossfade.
void monitor(int tapIndex) {
    if (tapIndex != listening) {
        toGo = first ? 1 : fadeFrames;
        listening = tapIndex;
    }
    if (toGo <= 0) return;
    const double u = 1. / toGo;
    for (int j = 0; j < 5; ++j) tap[j] += u * ((j == listening ? 1. : 0.) - tap[j]);
    --toGo;
}
// Drop a disconnected stage's capacitors at the end of the fade.
// A later switch must not bring back a charge from minutes ago.
void switchHead(int kind, double step) {
    const double was = circuit.on, twin = circuit.two, stack = circuit.three;
    circuit.select(kind, step);
    if (was > 0. && circuit.on == 0.) {
        Amplifier cold;
        l.amp = cold;
        r.amp = cold;
    } else {
        const bool offTwo = twin > 0. && circuit.two == 0.;
        const bool offThree = stack > 0. && circuit.three == 0.;
        if (offTwo || offThree) {
            l.amp.disconnect(offTwo, offThree);
            r.amp.disconnect(offTwo, offThree);
        }
    }
}

double clean(double x) const { return isFinite(x) ? x : 0.; }

void process(Block& io) {
    const bool stereo = io.channels > 1;
    const double sr = sampleRate();
    const int kind = stage.index(), box = cone.index(), tapIndex = listen.index();
    for (int i = 0; i < io.frames; ++i) {
        const double step = first ? 1. : click;
        switchHead(kind, step);
        circuit.tune(drive.at(i), cut.at(i), bias.at(i), bass.at(i), mid.at(i), centre.at(i),
                     treble.at(i), power.at(i), sag.at(i));
        model.tune(box, brake.at(i), edge.at(i), breakup.at(i), sr);
        if (stride == 0) point();
        stride = (stride + 1) & 15;
        const double x = clean(io[0][i]);
        const double y = stereo ? clean(io[1][i]) : x;
        if (common && x != y) {
            r.split(l);
            common = false;
        }
        l.load(x, circuit);
        if (!common) r.load(y, circuit);
        if (circuit.on > 0.) {
            for (int j = 0; j < factor; ++j) {
                const double rail = rails.voltage(circuit);
                l.amp.step(j, factor, inverse, circuit, rail);
                if (!common) r.amp.step(j, factor, inverse, circuit, rail);
                rails.draw(l.amp.current, common ? l.amp.current : r.amp.current, circuit);
            }
        } else
            rails.draw(0., 0., circuit);
        stageView.advance();
        l.capture(circuit, model, stageView);
        if (!common)
            r.capture(circuit, model, stageView);
        else if (stereo)
            r.cone.write(l.speaker);
        monitor(tapIndex);
        flip = 2. * circuit.move(.5 * (flip + 1.), !invert.on(), step) - 1.;
        first = false;
        const double blendB = balance.at(i);
        const double pan = stereo ? spread.at(i) * min(blendB, 1. - blendB) : 0.;
        const double trim = level.get(output.at(i));
        const double a = route(l, blendB - pan, trim);
        const double b =
            common ? (pan == 0. ? a : route(l, blendB + pan, trim)) : route(r, blendB + pan, trim);
        io[0][i] = a;
        if (stereo) io[1][i] = b;
        const double maxSample = max(abs(a), abs(b));
        if (maxSample >= top) {
            top = maxSample;
            hold = hang;
        } else if (hold > 0)
            --hold;
        else
            top *= drop;
        slow += 12000.;
        if (slow >= sr) {
            slow -= sr;
            travel[marker] = static_cast<float>(l.speaker.excursion);
            fromA[marker] = static_cast<float>(l.first);
            fromB[marker] = static_cast<float>(l.second * flip);
            marker = (marker + 1) & 511;
        }
    }
    peak.set(gainToDb(top));
    supply.set(lerp(1., rails.voltage(circuit), circuit.on));
    pointerAt.set(marker);
}

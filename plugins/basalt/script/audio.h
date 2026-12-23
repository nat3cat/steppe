// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Channel {
    Amplifier amp;
    Motor speaker;
    SampleDelay dry;
    Radiation cone;
    Microphone a, b;
    double first = 0., second = 0., x = 0., head = 0.;

    void prepare(int f, double sr) {
        amp.prepare(f);
        dry.prepare(amp.converter.latency() + max(1, idiv(4, f)));
        cone.prepare(sr);
        a.prepare(sr);
        b.prepare(sr);
    }
    void load(double sample) {
        const double v = isFinite(sample) ? sample : 0.;
        amp.converter.up(clamp(v, -128., 128.));
        x = dry.step(v);
    }
    void capture(const Circuit& p, const Driver& model, const Scene& s) {
        head = lerp(x, amp.converter.down(), p.on);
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
int factor = 1, stride = 0;
double click = 0., flip = 1., top = 0., drop = 0., slow = 0.;
bool first = true;
Array<double, 5> tap;
int listening = -1, fadeFrames = 1, toGo = 0;
int hold = 0, hang = 0, marker = 0;
Shared<int> delay, pointerAt;
Shared<double> srView;
SharedArray<float, 512> travel, fromA, fromB;

void prepare() {
    const Array<int, 4> times = {1, 2, 4, 8};
    factor = times[quality.index()];
    const double sr = sampleRate();
    srView.set(sr);
    l.prepare(factor, sr);
    r.prepare(factor, sr);
    circuit.prepare(sr * factor);
    const int frames = l.amp.converter.latency() + max(1, idiv(4, factor));
    setLatency(frames);
    delay.set(frames);
    stageView.prepare(sr, l.cone.size);
    fadeFrames = max(1, roundToInt(.005 * sr));
    click = 1. / fadeFrames;
    drop = dbToGain(-24. / sr);
    hang = roundToInt(.31 * sr);
}

void update() { setTail(ceilToInt(.9 * sampleRate())); }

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
void monitor() {
    if (listen.index() != listening) {
        toGo = first ? 1 : fadeFrames;
        listening = listen.index();
    }
    if (toGo <= 0) return;
    const double u = 1. / toGo;
    for (int j = 0; j < 5; ++j) tap[j] += u * ((j == listening ? 1. : 0.) - tap[j]);
    --toGo;
}
void process(Block& io) {
    const bool stereo = io.channels > 1;
    const double sr = sampleRate();
    for (int i = 0; i < io.frames; ++i) {
        const double step = first ? 1. : click;
        circuit.select(stage.index(), step);
        circuit.tune(drive.at(i), cut.at(i), bias.at(i), bass.at(i), mid.at(i), centre.at(i),
                     treble.at(i), power.at(i), sag.at(i));
        model.tune(cone.index(), brake.at(i), edge.at(i), breakup.at(i), sr);
        if (stride == 0) point();
        stride = (stride + 1) & 15;
        l.load(io[0][i]);
        r.load(stereo ? io[1][i] : io[0][i]);
        for (int j = 0; j < factor; ++j) {
            const double rail = rails.voltage(circuit);
            l.amp.run(j, circuit, rail);
            r.amp.run(j, circuit, rail);
            rails.draw(l.amp.current, r.amp.current, circuit);
        }
        stageView.advance();
        l.capture(circuit, model, stageView);
        r.capture(circuit, model, stageView);
        monitor();
        flip = 2. * circuit.move(.5 * (flip + 1.), !invert.on(), step) - 1.;
        first = false;
        const double blendB = balance.at(i);
        const double pan = stereo ? spread.at(i) * min(blendB, 1. - blendB) : 0.;
        const double trim = level.get(output.at(i));
        const double a = route(l, blendB - pan, trim), b = route(r, blendB + pan, trim);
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

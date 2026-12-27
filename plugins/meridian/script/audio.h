// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Record main, aux;
SpectrumTap mixTap, refTap;
Array<Array<double, 4>, 48> fir;
SharedArray<float, 24576> samples, sidechain;
SharedArray<float, 24576> timeline;
SharedArray<double, 16> sourceA, sourceB;
Shared<int> clockA, clockB, index, ticks, sessionId;
Shared<double> rate, position;
Shared<bool> connected;
bool isp = false, lastClear = false, initialized = false, playing = false, jack = false;
double written = 0.0;
int head = 0, seen = 0, generation = 0;
double pulse = 0.0, otherPulse = 0.0;

void prepare() {
    setSettling(-1);  // silence counts too: it is part of what was measured
    rate.set(sampleRate());
    main.prepare(sampleRate());
    aux.prepare(sampleRate());
    mixTap.tune(sampleRate());
    refTap.tune(sampleRate());
    designTruePeak(fir);
}

void restart(SpectrumTap& tap, SharedArray<float, 24576>& data) {
    tap.clock = 0;
    for (int i = 0; i < 7; ++i) {
        tap.left[i].memory.fill(0.0);
        tap.right[i].memory.fill(0.0);
    }
    data.fill(0.0);
}
void start(bool active) {
    if (initialized) {
        main.clear();
        aux.clear();
        restart(mixTap, samples);
        restart(refTap, sidechain);
    }
    seen = 0;
    head = 0;
    written = 0;
    pulse = 0.0;
    otherPulse = 0.0;
    initialized = true;
    isp = peakMode.index() == 1;
    lastClear = clear.on();
    jack = active;
    generation = generation >= 2000000000 ? 1 : generation + 1;
}
void scan(bool pair, double l, double r, double u, double v) {
    main.frame(l, r, pair, isp, fir);
    mixTap.push(samples, l, r);
    if (jack) {
        aux.frame(u, v, pair, isp, fir);
        refTap.push(sidechain, u, v);
        otherPulse += 100.0;
        if (otherPulse >= sampleRate()) {
            otherPulse -= sampleRate();
            aux.closeSlice();
        }
    }
    pulse += 100.0;
    if (pulse < sampleRate()) return;
    pulse -= sampleRate();
    main.closeSlice();
    if (main.phase % 10 != 0) return;
    const int k = 6 * head;
    timeline[k] = static_cast<float>(main.momentary);
    timeline[k + 1] = static_cast<float>(main.three);
    timeline[k + 2] = static_cast<float>(main.total);
    timeline[k + 3] = static_cast<float>(gainToDb(main.within));
    timeline[k + 4] = static_cast<float>(main.field.rho);
    timeline[k + 5] = static_cast<float>(jack ? aux.three : -120.0);
    main.within = 0.0;
    aux.within = 0.0;
    head = (head + 1) & 4095;
    seen = min(4096, seen + 1);
    written += 1.0;
}
void report(const Record& signal, SharedArray<double, 16>& rows) {
    rows[0] = signal.momentary;
    rows[1] = signal.three;
    rows[2] = signal.total;
    rows[3] = signal.range;
    rows[4] = gainToDb(signal.high);
    rows[5] = gainToDb(signal.peak);
    rows[6] = signal.field.crest;
    rows[7] = signal.field.rho;
    rows[8] = signal.field.side;
    rows[9] = signal.field.pan;
    rows[10] = signal.field.loss;
    rows[11] = signal.field.offset;
    rows[12] = gainToDb(signal.quick);
    rows[13] = (signal.time + signal.instant.frames) / sampleRate();
    rows[14] = signal.gate;
    rows[15] = signal.blocks.weight(1);
}
void publish() {
    momentary.set(main.momentary);
    shortTerm.set(main.three);
    integrated.set(main.total);
    lra.set(main.range);
    gate.set(main.gate);
    samplePeak.set(gainToDb(main.high));
    maximum.set(gainToDb(main.peak));
    gap.set(main.total > -120.0 ? clamp(main.total - aim - gainToDb(main.peak), -96.0, 96.0) : 0.0);
    crest.set(main.field.crest);
    balance.set(main.field.pan);
    phase.set(main.field.rho);
    width.set(main.field.side);
    loss.set(main.field.loss);
    offset.set(main.field.offset);
    measured.set(min(86400000.0, 1000.0 * (main.time + main.instant.frames) / sampleRate()));
    other.set(jack ? aux.total : -120.0);
    distance.set(jack && main.total > -120.0 && aux.total > -120.0 ? main.total - aux.total : 0.0);
    clockA.set(mixTap.clock);
    clockB.set(refTap.clock);
    index.set(head);
    ticks.set(seen);
    position.set(written);
    sessionId.set(generation);
    connected.set(jack);
    report(main, sourceA);
    report(aux, sourceB);
}

double clean(double value) const { return isFinite(value) ? value : 0.0; }
void process(Block& io) {
    const bool pair = io.channels > 1;
    const bool have = io.sidechainConnected;
    const bool active = run.index() == 0 || (run.index() == 1 && io.transport.playing);
    if (!initialized || lastClear != clear.on() || isp != (peakMode.index() == 1) ||
        (run.index() == 1 && io.transport.playing && !playing))
        start(have);
    playing = io.transport.playing;
    if (active && have != jack) {
        aux.clear();
        restart(refTap, sidechain);
        otherPulse = 0.0;
        jack = have;
    }
    for (int i = 0; i < io.frames; ++i) {
        const double l = clean(io[0][i]);
        const double r = pair ? clean(io[1][i]) : l;
        io[0][i] = l;
        if (pair) io[1][i] = r;
        if (!active) continue;
        const double u = have ? clean(io.sidechain(0)[i]) : 0.0;
        const double v = !pair ? u : have ? clean(io.sidechain(1)[i]) : 0.0;
        scan(pair, l, r, u, v);
    }
    publish();
}

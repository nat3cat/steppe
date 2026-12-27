// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Listener ear;
Temperament law;
SharedArray<double, 32> strobe;
SharedArray<double, 1536> trail;
Shared<int> location;
Shared<double> seconds;
double captureHz = 0.0, gateGain = 0.0, body = 0.0, showHz = 0.0, observed = -1.0, printed = -1.0;
double angle = 0.0, speed = 0.0, toneHz = 440.0, tone = 0.0, dry = 1.0;
double gain = 0.0, glide = 0.0;
int capture = 0, head = 0, previousKey = 0, span = 0;
bool primed = false;
void configure(Temperament& scale) const {
    scale.root = tonic.index();
    scale.reference = concert;
    scale.spread = stretch;
    scale.method = tuning.index();
    scale.trim[0] = dC;
    scale.trim[1] = dCs;
    scale.trim[2] = dD;
    scale.trim[3] = dEb;
    scale.trim[4] = dE;
    scale.trim[5] = dF;
    scale.trim[6] = dFs;
    scale.trim[7] = dG;
    scale.trim[8] = dAb;
    scale.trim[9] = dA;
    scale.trim[10] = dBb;
    scale.trim[11] = dB;
}
void prepare() {
    ear.prepare(sampleRate());
    span = max(1, roundToInt(sampleRate() * 0.006));
    glide = 1.0 - exp(-1.0 / (0.003 * sampleRate()));
    speed = twoPi / sampleRate();
}
void update() {
    configure(law);
    gateGain = dbToGain(gate);
    const int setting = monitor.index();
    const double oldDry = dry, oldTone = tone;
    dry = setting == 1 || setting == 2 ? 0.0 : 1.0;
    tone = setting >= 2 ? dbToGain(level) : 0.0;
    toneHz = law.hz(fixed.index());
    if (!primed) {
        gain = dry;
        body = tone;
        showHz = toneHz;
    } else if (oldDry != dry || oldTone != tone)
        capture = span;
    // The reference sounds by itself; switched off, it fades.
    setTail(tone > 0.0 ? -1 : primed ? span : 0);
    // The longest of the listening windows, over eight octaves.
    setSettling(lasting(2.0 * sampleRate()));
}
void writeHistory(int k, double centsNow) {
    if (ear.now - printed < 0.012) return;
    trail[head] = ear.now;
    trail[512 + head] = centsNow;
    trail[1024 + head] = k;
    head = (head + 1) & 511;
    location.set(head);
    printed = ear.now;
}
void releaseLock() {
    previousKey = 0;
    frequencyIn.set(0);
    noteIn.set(0);
    aim.set(0);
    difference.set(0);
    beat.set(0);
    stiffness.set(0);
    heard.set(0);
    confidence.set(0);
    for (int i = 0; i < 8; ++i) strobe[i] = 0.0;
    writeHistory(0, 0.0);
}
void readPitch() {
    seconds.set(ear.now);
    const double power = max(1.0e-12, 2.0 * ear.power);
    strength.set(max(-120.0, 10.0 * log10(power)));
    if (ear.winner < 0 || power < gateGain * gateGain * 0.32) {
        if (ear.now - observed > 0.073) releaseLock();
        return;
    }
    const Bank& w = ear.bands[ear.winner];
    const Pitch& p = w.pitch;
    const int k = law.nearest(p.first, course.index(), fixed.index());
    const double target = law.hz(k);
    const double ct = 1200.0 * log2(p.first / target);
    // A new attack starts a reading without sliding from the last note.
    const double dt = ear.now - observed;
    const bool acquiring = w.centre - ear.onset < 512.0 / w.rate + 0.04;
    const double amount = acquiring || response <= 0.0 || previousKey != k || dt > 0.09 ||
                                  abs(1200.0 * log2(p.first / max(captureHz, 1.0))) > 75.0
                              ? 1.0
                              : 1.0 - exp(-1000.0 * dt / response);
    captureHz += amount * (p.first - captureHz);
    previousKey = k;
    observed = ear.now;
    frequencyIn.set(captureHz);
    noteIn.set(k);
    aim.set(target);
    difference.set(1200.0 * log2(captureHz / target));
    beat.set(captureHz - target);
    stiffness.set(p.stretch);
    heard.set(p.count);
    confidence.set(p.clarity);
    for (int i = 0; i < 8; ++i) {
        const Peak& line = p.rows[i];
        strobe[i] = line.amplitude;
        if (line.amplitude <= 0.0) continue;
        const double harmonic = target * (i + 1);
        const double rotation = line.phase - harmonic * w.centre;
        strobe[8 + i] = rotation - floor(rotation);
        strobe[16 + i] = 1200.0 * log2(line.hz / harmonic);
        strobe[24 + i] = line.hz;
    }
    writeHistory(k, ct);
}

void process(Block& io) {
    primed = true;
    const bool stereo = io.channels == 2;
    for (int i = 0; i < io.frames; ++i) {
        const double l = isFinite(io[0][i]) ? io[0][i] : 0.0;
        const double r = !stereo ? l : isFinite(io[1][i]) ? io[1][i] : 0.0;
        if (ear.tick(l, r, channel.index(), gateGain)) readPitch();
        if (capture > 0) {
            gain = capture == 1 ? dry : gain + (dry - gain) / capture;
            body = capture == 1 ? tone : body + (tone - body) / capture;
            --capture;
        }
        showHz += (toneHz - showHz) * glide;
        if (body == 0.0 && gain == 1.0) {
            io[0][i] = l;
            if (stereo) io[1][i] = r;
        } else {
            const double reference = body * sin(angle);
            io[0][i] = l * gain + reference;
            if (stereo) io[1][i] = r * gain + reference;
        }
        angle += speed * showHz;
        if (angle >= twoPi) angle -= twoPi;
    }
}

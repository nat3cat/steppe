// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A cymbal's sheet: its partials and its continuum, drawn, struck and turned
// into sound (see drumlin.cpp). Included after state.h.

// The sheet a piece may have (the hi-hat to the accent bell), or -1.
int sheetOf(int o) { return o >= kHat && o <= kBell ? o - kHat : -1; }

// The frames' size at a rate: 2048 to 96 kHz, 4096 to 192 kHz, 8192 above,
// so a hop is always 32 ticks of 16, 32 or 64 frames.
int sheetScale(double fs) { return fs >= 144000.0 ? 4 : (fs >= 72000.0 ? 2 : 1); }

// The sheets' tables and every piece's buffers for a rate (`all`: every
// sheet at its widest, as the fitter needs).
void sizeSheets(Engine& e, const Kit& k, double fs, bool all) {
    const int scale = sheetScale(fs);
    const int tick = 16 * scale;
    const int size = 2048 * scale;
    for (int o = 0; o < kObjects; ++o) {
        Obj& ob = e.obj[o];
        const int nm = all ? kModes : k.model[o].modes;
        ob.exStride = tick;
        if (nm > 0) {
            ob.exRe.resize(nm * tick);
            ob.exIm.resize(nm * tick);
        }
    }
    e.size = size;
    e.hop = size / 4;
    e.lg = 11 + (scale == 2 ? 1 : (scale == 4 ? 2 : 0));
    e.mask = 2 * size - 1;
    e.sine.resize(kSine + 1);
    for (int i = 0; i <= kSine; ++i) e.sine[i] = static_cast<float>(sin(twoPi * i / kSine));
    // The post-window, Hann scaled so that it and the kernel's window
    // overlap to one at four frames a frame; and a stroke's frames as they
    // rise, overlapped, from the first one's start.
    const double norm = 1.0 / (4.0 * (kMinA0 * 0.5 + kMinA1 * 0.25));
    e.window.resize(size);
    e.rise.resize(size);
    for (int n = 0; n < size; ++n) {
        const double th = twoPi * n / size;
        e.window[n] = static_cast<float>((0.5 - 0.5 * cos(th)) * norm);
    }
    for (int n = 0; n < size; ++n) {
        double r = 0.0;
        for (int h = 0; h * e.hop <= n; ++h) {
            const int at = n - h * e.hop;
            const double th = twoPi * at / size;
            r +=
                (0.5 - 0.5 * cos(th)) * norm * (kMinA0 - kMinA1 * cos(th) + kMinA2 * cos(2.0 * th));
        }
        e.rise[n] = static_cast<float>(clamp(r, 0.0, 1.0));
    }
    e.bitRev.resize(size);
    for (int i = 0; i < size; ++i) {
        int r = 0;
        for (int b = 0; b < e.lg; ++b) r = r * 2 + bit(i, b);
        e.bitRev[i] = r;
    }
    e.twCos.resize(size);
    e.twSin.resize(size);
    for (int i = 0; i < size; ++i) {
        e.twCos[i] = static_cast<float>(cos(twoPi * i / size));
        e.twSin[i] = static_cast<float>(sin(twoPi * i / size));
    }
    for (SheetBus& bus : e.bus) {
        bus.re.resize(size);
        bus.im.resize(size);
        bus.olaL.resize(2 * size);
        bus.olaR.resize(2 * size);
    }
    for (int p = 0; p < kSheets; ++p) {
        Sheet& sh = e.sheet[p];
        const int nm = all ? kSheetModes : min(k.model[kHat + p].sheetModes, kSheetModes);
        if (nm <= 0) continue;
        sh.hz.resize(nm);
        sh.band.resize(nm);
        sh.cls.resize(nm);
        sh.w.resize(nm * kDraws);
        sh.gl.resize(nm);
        sh.rr.resize(nm);
        sh.ri.resize(nm);
        sh.k0.resize(nm);
        sh.kap.resize(nm * kKernel);
        sh.step.resize(nm);
        sh.phi.resize(nm);
        sh.sRe.resize(nm);
        sh.sIm.resize(nm);
        sh.yRe.resize(nm);
        sh.yIm.resize(nm);
        sh.binBand.resize(size / 2);
        sh.zLRe.resize(size / 2);
        sh.zLIm.resize(size / 2);
        sh.zRRe.resize(size / 2);
        sh.zRIm.resize(size / 2);
    }
}

// A sheet silent: its partials, its continuum, its strokes.
void clearSheet(Sheet& sh) {
    sh.live = false;
    sh.runs = false;
    sh.kicks = 0;
    sh.ready = 0;
    sh.power = 0.0;
    sh.top = 0.0;
    sh.held.fill(0.0);
    sh.quietTurb = true;
    for (int i = 0; i < sh.sRe.size(); ++i) {
        sh.sRe[i] = 0.0;
        sh.sIm[i] = 0.0;
        sh.yRe[i] = 0.0;
        sh.yIm[i] = 0.0;
    }
    sh.sTurb.fill(0.0);
    sh.yTurb.fill(0.0);
    sh.bandPower.fill(0.0);
}

// ... and its noise.
void clearNoise(Sheet& sh) {
    sh.fast.fill(0.0);
    sh.bridge.fill(0.0);
    sh.grainS.fill(0.0);
    sh.grainY.fill(0.0);
    sh.grainT.fill(0.0);
    sh.grainU.fill(0.0);
    sh.grainy.fill(0);
    sh.sharedFast.fill(0.0);
    sh.sharedGrain.fill(0.0);
    sh.same.fill(1.0);
    sh.cross.fill(0.0);
    sh.env.fill(0.0);
    sh.envTo.fill(0.0);
    sh.slope.fill(0.0);
    sh.state.fill(0.0);
    sh.noisy.fill(0);
}

// A band's edges: 28 of them, evenly in pitch, from 140 Hz to 20 kHz.
double sheetEdge(int b) {
    return kSheetLow * exp(b / static_cast<double>(kBands) * log(kSheetHigh / kSheetLow));
}

// A sheet's partials, continuum and noise placed for a tuning: each
// partial's first bin, its kernel there (the minimum-sidelobe window's
// transform, alternating in sign to centre the frame) and its turn a hop;
// each bin's band; each band's noise. A partial at 0.46 of the rate or above
// is left out.
//
// A band's noise is white noise, complex, through two complex poles one
// after the other: a second-order Butterworth band-pass about the band's
// centre whose -3 dB points are the band's edges, the real part heard. Its
// power at rest is known exactly (v1 after the first pole, v2 after both),
// which is what makes it one in RMS; and a band that starts to sound starts
// from that power, at a phase of its own, so that a stroke's first
// milliseconds are never the trough a filter rising from nothing would give
// them.
void placeSheet(Engine& e, Sheet& sh, double ratio) {
    sh.tune = ratio;
    const int n = e.size;
    const int top = n / 2 - 2;  // the highest bin a partial may reach
    for (int i = 0; i < sh.count; ++i) {
        const double hz = sh.hz[i] * ratio;
        double at = hz * n / e.fs;
        if (hz <= 0.0 || hz >= 0.46 * e.fs) {
            sh.k0[i] = -1;
            continue;
        }
        if (at - floor(at) < 1e-7) at += 1e-7;
        const int k0 = floorToInt(at) - 2;
        if (k0 < 1 || k0 + kKernel - 1 > top) {
            sh.k0[i] = -1;
            continue;
        }
        sh.k0[i] = k0;
        const double d0 = k0 - at;
        const double s0 = sin(pi * d0) / pi;
        for (int j = 0; j < kKernel; ++j) {
            const double d = d0 + j;
            const double s = j % 2 == 0 ? s0 : -s0;  // sin(pi d) / pi
            const double v = s * (kMinA0 / d - 0.5 * kMinA1 * (1.0 / (d - 1.0) + 1.0 / (d + 1.0)) +
                                  0.5 * kMinA2 * (1.0 / (d - 2.0) + 1.0 / (d + 2.0)));
            sh.kap[i * kKernel + j] = static_cast<float>((k0 + j) % 2 == 0 ? v : -v);
        }
        const double cycles = hz * e.hop / e.fs;
        sh.step[i] = cycles - floor(cycles);
    }
    sh.binsIn.fill(0.0);
    sh.binsTo = 1;
    for (int kb = 0; kb < n / 2; ++kb) {
        const int b = kb == 0 ? -1 : sheetBandOf(kb * e.fs / n / ratio);
        sh.binBand[kb] = b;
        if (b >= 0) {
            sh.binsIn[b] += 1.0;
            sh.binsTo = kb + 1;
        }
    }
    for (int b = 0; b < kBands; ++b) {
        const double lo = sheetEdge(b) * ratio;
        const double hi = sheetEdge(b + 1) * ratio;
        sh.bandOn[b] = hi < 0.45 * e.fs ? 1 : 0;
        const double mid = 0.5 * (lo + hi);
        const double d = 0.5 * (hi - lo) * 0.70710678118654752;
        const double r = exp(-twoPi * d / e.fs);
        const double w1 = twoPi * (mid - d) / e.fs;
        const double w2 = twoPi * (mid + d) / e.fs;
        const double p1r = r * cos(w1);
        const double p1i = r * sin(w1);
        const double p2r = r * cos(w2);
        const double p2i = r * sin(w2);
        sh.pole[b * 4] = p1r;
        sh.pole[b * 4 + 1] = p1i;
        sh.pole[b * 4 + 2] = p2r;
        sh.pole[b * 4 + 3] = p2i;
        // The noise is two uniforms a sample, each of mean square a third
        // (as whole numbers of 2^23): v1 = (2 / 3) / (1 - r^2), and with
        // q = p1 p2*, v2 = v1 / (1 - r^2) Re((1 + q) / (1 - q)).
        const double qr = p1r * p2r + p1i * p2i;
        const double qi = p1i * p2r - p1r * p2i;
        const double den = (1.0 - qr) * (1.0 - qr) + qi * qi;
        const double gain = ((1.0 + qr) * (1.0 - qr) - qi * qi) / den;
        const double v1 = (2.0 / 3.0) / (1.0 - r * r);
        const double v2 = v1 / (1.0 - r * r) * gain;
        sh.unit[b] = sqrt(2.0 / v2) / 8388608.0;
        // At rest the second pole's state lies arg(1 - q*) behind the first's.
        const double turn = -atan2(qi, 1.0 - qr);
        sh.warm[b * 4] = sqrt(v1) * 8388608.0;
        sh.warm[b * 4 + 1] = sqrt(v2) * 8388608.0 * cos(turn);
        sh.warm[b * 4 + 2] = sqrt(v2) * 8388608.0 * sin(turn);
        sh.warm[b * 4 + 3] = 0.0;
    }
}

// A band's noise as it is at rest, at a phase of its own, each channel.
void warmBand(Sheet& sh, int b) {
    for (int ch = 0; ch < 2; ++ch) {
        int seed = sh.seed[b * 2 + ch];
        const double th = twoPi * nextUnit(seed);
        sh.seed[b * 2 + ch] = seed;
        const double c = cos(th);
        const double s = sin(th);
        const int at = b * 8 + ch * 4;
        sh.state[at] = sh.warm[b * 4] * c;
        sh.state[at + 1] = sh.warm[b * 4] * s;
        sh.state[at + 2] = sh.warm[b * 4 + 1] * c - sh.warm[b * 4 + 2] * s;
        sh.state[at + 3] = sh.warm[b * 4 + 1] * s + sh.warm[b * 4 + 2] * c;
    }
}

// A sheet drawn from its seed, as a plate's modes lie (Weyl's law): 16 in a
// hundred of its partials evenly in pitch from 160 Hz to 3.2 kHz, the rest
// evenly in frequency from 160 Hz to 19.2 kHz, each a little off its place
// (from 0.18 to 0.82 of the way to the next). Each has a decay class among
// six, a level from a log-normal spread kept within two deviations, its own
// difference between the channels (1.8 dB, within 4) and its own turn of the
// right channel against the left, anywhere in the circle, and a phase.
//
// A stroke rings one of the piece's draws, or lies between two: a draw is
// how many of the partials (thinned evenly, each run by itself) and how
// widely their levels spread, and in each draw every band's partials are
// brought to a mean square of two between them, so that a band's amount is
// its level whatever the draw.
void drawSheet(Engine& e, const Kit& k, int o) {
    const int p = sheetOf(o);
    Sheet& sh = e.sheet[p];
    const Model& m = k.model[o];
    sh.count = min(m.sheetModes, sh.hz.size());
    sh.on = sh.count > 0;
    if (!sh.on) return;
    int gen = hashOf(kSeed, m.sheetSeed, 991 + o);
    const int count = sh.count;
    const int logs = idiv(count * 16, 100);
    const int lins = count - logs;
    const double lo = 160.0;
    const double hi = 19200.0;
    const double mid = 3200.0;
    sh.modesIn.fill(0.0);
    Array<double, kBands * kDraws> sum;
    sum.fill(0.0);
    for (int i = 0; i < count; ++i) {
        const double u = 0.18 + 0.64 * nextUnit(gen);
        const bool even = i < lins;
        const int at = even ? i : i - lins;
        const int run = even ? lins : logs;
        const double hz =
            even ? lo + (at + u) / run * (hi - lo) : lo * pow(mid / lo, (at + u) / run);
        sh.hz[i] = static_cast<float>(hz);
        const int b = clamp(sheetBandOf(hz), 0, kBands - 1);
        sh.band[i] = b;
        sh.modesIn[b] += 1.0;
        sh.cls[i] = b * kQClasses + min(floorToInt(nextUnit(gen) * kQClasses), kQClasses - 1);
        const double z = clamp(nextGauss(gen), -2.0, 2.0);
        for (int d = 0; d < kDraws; ++d) {
            // The draw's own count of the run, taken evenly along it.
            const int want = min(m.drawModes[d], count);
            const int wantLogs = idiv(want * 16, 100);
            const int part = even ? want - wantLogs : wantLogs;
            const bool kept = idiv((at + 1) * part, run) > idiv(at * part, run);
            const double w = kept ? dbToGain(z * m.drawSigma[d]) : 0.0;
            sh.w[i * kDraws + d] = static_cast<float>(w);
            sum[b * kDraws + d] += w * w;
        }
        const double own = dbToGain(clamp(1.8 * nextGauss(gen), -4.0, 4.0));
        const double keepL = sqrt(2.0 / (1.0 + own * own));
        const double spin = (nextUnit(gen) * 2.0 - 1.0) * pi;
        sh.gl[i] = static_cast<float>(keepL);
        sh.rr[i] = static_cast<float>(keepL * own * cos(spin));
        sh.ri[i] = static_cast<float>(keepL * own * sin(spin));
        sh.phi[i] = nextUnit(gen);
    }
    for (int i = 0; i < count; ++i)
        for (int d = 0; d < kDraws; ++d) {
            const int at = i * kDraws + d;
            const double total = sum[sh.band[i] * kDraws + d];
            sh.w[at] =
                total > 0.0 ? static_cast<float>(1.41421356237 * sh.w[at] / sqrt(total)) : 0.0f;
        }
}

// A hi-hat table's value at a pedal's place, between its steps (in the
// logarithm).
double hatTable(const Array<double, kSteps * kBands>& t, int b, double open) {
    const double at = clamp(open, 0.0, 1.0) * (kSteps - 1);
    const int s = min(floorToInt(at), kSteps - 2);
    const double a = t[s * kBands + b];
    const double z = t[(s + 1) * kBands + b];
    return exp(lerp(log(max(a, 0.01)), log(max(z, 0.01)), at - s));
}

// ... and what its modes ring for there, ms.
double hatModeRing(const Kit& k, double open) {
    const double at = clamp(open, 0.0, 1.0) * (kSteps - 1);
    const int s = min(floorToInt(at), kSteps - 2);
    return exp(lerp(log(max(k.hatModeMs[s], 0.01)), log(max(k.hatModeMs[s + 1], 0.01)), at - s));
}

// The pedal's law. A stroke on the hi-hat rings as its own recording does;
// when the pedal moves under it, each band's ring is the recorded one times
// the table's value where the pedal is now over its value where the pedal
// was for what the band holds (Obj::openRef). 1 for every other piece.
double pedalLaw(const Array<double, kSteps * kBands>& t, int o, int b, double open, double ref) {
    if (o != kHat || open == ref) return 1.0;
    return hatTable(t, b, open) / hatTable(t, b, ref);
}

// What a closed hi-hat's tightness multiplies its decay rates by.
double tightOf(const Controls& c, int o, double open) {
    const double clamped = (1.0 - open) * (1.0 - open);
    return o == kHat ? exp2(2.0 * (c.hatTight - 0.5) * clamped) : 1.0;
}

// The hi-hat's pedal at a new place for a stroke there: what the sheet, its
// waiting strokes, its noise (the attack and the grain) and its modes hold
// was rung with the pedal elsewhere, and is now counted from here. Nothing
// changes how it rings.
void rebaseHat(Engine& e, const Kit& k, double to) {
    Obj& ob = e.obj[kHat];
    Sheet& sh = e.sheet[0];
    const double from = ob.openRef;
    if (to == from) return;
    for (int b = 0; b < kBands; ++b) {
        const double slow = hatTable(k.hatSlow, b, to) / hatTable(k.hatSlow, b, from);
        const double turb = hatTable(k.hatTurb, b, to) / hatTable(k.hatTurb, b, from);
        sh.slowMs[b] *= slow;
        sh.turbMs[b] *= turb;
        sh.grainMs[b] *= slow;
        sh.grainTurbMs[b] *= turb;
        sh.fastMs[b] *= hatTable(k.hatFast, b, to) / hatTable(k.hatFast, b, from);
        for (int q = 0; q < sh.kicks; ++q) {
            sh.kick[q].slowMs[b] *= slow;
            sh.kick[q].turbMs[b] *= turb;
        }
    }
    const double faster = hatModeRing(k, from) / hatModeRing(k, to);
    for (int j = 0; j < kModes; ++j)
        if (ob.modeLive[j] != 0) ob.rate[j] *= faster;
    ob.openRef = to;
    ob.dirty = true;
}

// A sheet's decays for this hop: each class's keep and its reservoir's
// transfer into it, each band's reservoir's keep, the continuum's, for what
// its strokes brought, the piece's Decay, its stroke's variation, its pedal
// and the hand on it. No keep is under -24 dB a hop, so a closing pedal
// chokes without a click.
void sheetDecays(Engine& e, const Kit& k, const Controls& c, int o, Sheet& sh) {
    const Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const double dt = e.hopDt;
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double tight = tightOf(c, o, ob.open);
    const double most = 24.0 / 8.686 / dt;
    for (int b = 0; b < kBands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double hand = ob.choke * m.choke[g] / 8.686;
        const double ring = 0.001 * sh.slowMs[b] * pedalLaw(k.hatSlow, o, b, ob.open, ob.openRef);
        const double ringT = 0.001 * sh.turbMs[b] * pedalLaw(k.hatTurb, o, b, ob.open, ob.openRef);
        // A hand damps the reservoir too: a long bloom is a second slope.
        const double invB = min(1000.0 / max(sh.bloomMs[b], 0.1) + hand, most);
        const double kY = exp(-dt * invB);
        sh.kY[b] = kY;
        for (int q = 0; q < kQClasses; ++q) {
            const double spread = m.sheetQSpread * (2.0 * q / (kQClasses - 1) - 1.0);
            const double tau = clamp(ring * exp(spread), 0.015, 5.0) * scale;
            const double inv = min(tight / tau + hand, most);
            const double kS = exp(-dt * inv);
            const double diff = invB - inv;
            const int ci = b * kQClasses + q;
            sh.kS[ci] = kS;
            sh.kTr[ci] = abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
        }
        const double tauT = max(0.012, ringT) * scale;
        const double invT = min(tight / tauT + hand, most);
        const double kSt = exp(-dt * invT);
        const double diffT = invB - invT;
        sh.kSt[b] = kSt;
        sh.kYt[b] = kY;
        sh.kTrt[b] = abs(diffT) > 1e-4 ? invB * (kSt - kY) / diffT : invB * dt * kSt;
    }
}

// The waiting strokes this hop's frame takes: each one's gain into each
// class and reservoir, evolved from the stroke to the frame's centre by its
// own rings, and into the continuum at once. Then the band rings on as its
// strokes do: what it held and what this one brings, each by its power.
void sheetKicks(Engine& e, const Kit& k, const Controls& c, int o, Sheet& sh) {
    const Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double tight = tightOf(c, o, ob.open);
    for (int q = 0; q < sh.ready; ++q) {
        const Kick& kk = sh.kick[q];
        const double dt = kk.dt;
        for (int b = 0; b < kBands; ++b) {
            const int g = clamp(m.part[b], 0, kParts - 1);
            const double hand = ob.choke * m.choke[g] / 8.686;
            const double beta = kk.beta[b];
            const double a = kk.modal[b];
            const double invB = 1000.0 / max(kk.bloomMs[b], 0.1) + hand;
            const double kY = exp(-dt * invB);
            sh.kickY[q * kBands + b] = a * beta * kY;
            const double ring =
                0.001 * kk.slowMs[b] * pedalLaw(k.hatSlow, o, b, ob.open, ob.openRef);
            for (int j = 0; j < kQClasses; ++j) {
                const double spread = m.sheetQSpread * (2.0 * j / (kQClasses - 1) - 1.0);
                const double tau = clamp(ring * exp(spread), 0.015, 5.0) * scale;
                const double inv = tight / tau + hand;
                const double kS = exp(-dt * inv);
                const double diff = invB - inv;
                const double kTr = abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
                sh.kickS[q * kClasses + b * kQClasses + j] = a * ((1.0 - beta) * kS + beta * kTr);
            }
            // The continuum adds in power: two strokes are 3 dB, not 6.
            const double at = kk.turb[b];
            if (at > 0.0) {
                const double ringT =
                    0.001 * kk.turbMs[b] * pedalLaw(k.hatTurb, o, b, ob.open, ob.openRef);
                const double tauT = max(0.012, ringT) * scale;
                const double invT = tight / tauT + hand;
                const double kSt = exp(-dt * invT);
                const double diffT = invB - invT;
                const double kTrt = abs(diffT) > 1e-4 ? invB * (kSt - kY) / diffT : invB * dt * kSt;
                const double sIn = at * ((1.0 - beta) * kSt + beta * kTrt);
                const double yIn = at * beta * kY;
                sh.sTurb[b] = sqrt(sh.sTurb[b] * sh.sTurb[b] + sIn * sIn);
                sh.yTurb[b] = sqrt(sh.yTurb[b] * sh.yTurb[b] + yIn * yIn);
            }
            // The reservoir's own keep follows the stroke's bloom from now on.
            if (beta > 0.0 || a > 0.0 || at > 0.0) sh.bloomMs[b] = kk.bloomMs[b];
            const double p = a * a + at * at;
            if (p > 0.0) {
                const double w = p / (sh.held[b] + p);
                sh.slowMs[b] = lerp(sh.slowMs[b], kk.slowMs[b], w);
                sh.turbMs[b] = lerp(sh.turbMs[b], kk.turbMs[b], w);
                sh.rho[b] = lerp(sh.rho[b], kk.rho[b], w);
                sh.held[b] += p;
            }
        }
    }
}

// Partials `from` to `to` of a sheet for this hop: each one's state a hop on
// (the reservoir emptying into it), the strokes waiting given to it with a
// phase of their own at its level in their draw, its phase a hop on, and it
// into its bus's spectrum as six bins of its kernel, the left channel real
// and the right imaginary.
void runSheetModes(Engine& e, Sheet& sh, SheetBus& bus, int from, int to) {
    const bool heard = sh.heard;
    const int n = e.size;
    const int kicks = sh.ready;
    double power = 0.0;
    for (int i = from; i < to; ++i) {
        const int c = sh.cls[i];
        const int b = sh.band[i];
        const double kS = sh.kS[c];
        const double kTr = sh.kTr[c];
        const double kY = sh.kY[b];
        double yr = sh.yRe[i];
        double yi = sh.yIm[i];
        double sr = kS * sh.sRe[i] + kTr * yr;
        double si = kS * sh.sIm[i] + kTr * yi;
        yr *= kY;
        yi *= kY;
        for (int q = 0; q < kicks; ++q) {
            const Kick& kk = sh.kick[q];
            double mine = 0.0;
            for (int d = 0; d < kDraws; ++d) mine += kk.draw[d] * sh.w[i * kDraws + d];
            if (mine == 0.0) continue;
            const int at = hashOf(kk.seed, i, 77) & (kSine - 1);
            const double ui = e.sine[at];
            const double ur = e.sine[(at + kSine / 4) & (kSine - 1)];
            const double gs = mine * sh.kickS[q * kClasses + c];
            const double gy = mine * sh.kickY[q * kBands + b];
            sr += gs * ur;
            si += gs * ui;
            yr += gy * ur;
            yi += gy * ui;
        }
        sh.sRe[i] = sr;
        sh.sIm[i] = si;
        sh.yRe[i] = yr;
        sh.yIm[i] = yi;
        const double held = sr * sr + si * si;
        power += held + yr * yr + yi * yi;
        sh.bandPower[b] += held;
        double ph = sh.phi[i] + sh.step[i];
        if (ph >= 1.0) ph -= 1.0;
        sh.phi[i] = ph;
        const int k0 = sh.k0[i];
        if (!heard || k0 < 0 || held < 1e-24) continue;
        // e^(j 2 pi phase), from the table.
        const double x = ph * kSine;
        const int w = min(floorToInt(x), kSine - 1);
        const double f = x - w;
        const double s0 = e.sine[w];
        const double sn = s0 + f * (e.sine[w + 1] - s0);
        const int wc = (w + kSine / 4) & (kSine - 1);
        const double c0 = e.sine[wc];
        const double cs = c0 + f * (e.sine[wc + 1] - c0);
        const double cr = sr * cs - si * sn;
        const double cim = sr * sn + si * cs;
        const double gl = sh.gl[i] * sh.bandL[b];
        const double lr = cr * gl;
        const double li = cim * gl;
        const double rr0 = sh.rr[i] * sh.bandR[b];
        const double ri0 = sh.ri[i] * sh.bandR[b];
        const double rr = cr * rr0 - cim * ri0;
        const double ri = cr * ri0 + cim * rr0;
        // Positive bins take (L + jR) / 2 and negative ones (L* + jR*) / 2.
        const double pr = lr - ri;
        const double pim = li + rr;
        const double nr = lr + ri;
        const double nim = rr - li;
        const int base = i * kKernel;
        for (int j = 0; j < kKernel; ++j) {
            const double kv = sh.kap[base + j];
            const int kb = k0 + j;
            bus.re[kb] += static_cast<float>(pr * kv);
            bus.im[kb] += static_cast<float>(pim * kv);
            bus.re[n - kb] += static_cast<float>(nr * kv);
            bus.im[n - kb] += static_cast<float>(nim * kv);
        }
    }
    sh.power += power;
}

// A sheet's continuum into its bus's spectrum for this hop: every bin from 1
// to half the size, less one, its band's level times its noise, which keeps
// a little (0.3) of the last frame's turned on by the hop (a quarter turn a
// bin) and is drawn afresh for the rest.
void runSheetTurb(Engine& e, Sheet& sh, SheetBus& bus) {
    if (sh.quietTurb) return;
    const int n = e.size;
    const double rho = 0.3;
    const double fresh = 0.95393920141694566 * 0.86602540378443865 / 8388608.0;  // sqrt(1 - rho^2)
    int seed = sh.rng;
    // Only the bins with a band: above 20 kHz at 96 and 192 kHz are most.
    for (int kb = 1; kb < sh.binsTo; ++kb) {
        const int b = sh.binBand[kb];
        if (b < 0) continue;
        const double al = sh.turbL[b];
        const double ar = sh.turbR[b];
        const int i = kb - 1;
        double zlr = sh.zLRe[i];
        double zli = sh.zLIm[i];
        double zrr = sh.zRRe[i];
        double zri = sh.zRIm[i];
        // Turned by j^k: a quarter turn a bin, as a hop is a quarter frame.
        const int quarter = kb & 3;
        if (quarter == 1) {
            const double t = zlr;
            zlr = -zli;
            zli = t;
            const double u = zrr;
            zrr = -zri;
            zri = u;
        } else if (quarter == 2) {
            zlr = -zlr;
            zli = -zli;
            zrr = -zrr;
            zri = -zri;
        } else if (quarter == 3) {
            const double t = zlr;
            zlr = zli;
            zli = -t;
            const double u = zrr;
            zrr = zri;
            zri = -u;
        }
        // Each part of the fresh noise is two uniforms summed (a triangle),
        // scaled so the complex noise has unit power.
        int s1 = seed * 1664525 + 1013904223;
        int s2 = s1 * 1664525 + 1013904223;
        int s3 = s2 * 1664525 + 1013904223;
        int s4 = s3 * 1664525 + 1013904223;
        int s5 = s4 * 1664525 + 1013904223;
        int s6 = s5 * 1664525 + 1013904223;
        int s7 = s6 * 1664525 + 1013904223;
        int s8 = s7 * 1664525 + 1013904223;
        seed = s8;
        zlr = rho * zlr + fresh * ((s1 >> 8) + (s2 >> 8));
        zli = rho * zli + fresh * ((s3 >> 8) + (s4 >> 8));
        zrr = rho * zrr + fresh * ((s5 >> 8) + (s6 >> 8));
        zri = rho * zri + fresh * ((s7 >> 8) + (s8 >> 8));
        sh.zLRe[i] = static_cast<float>(zlr);
        sh.zLIm[i] = static_cast<float>(zli);
        sh.zRRe[i] = static_cast<float>(zrr);
        sh.zRIm[i] = static_cast<float>(zri);
        const double tlr = al * zlr;
        const double tli = al * zli;
        const double trr = ar * zrr;
        const double tri = ar * zri;
        bus.re[kb] += static_cast<float>(tlr - tri);
        bus.im[kb] += static_cast<float>(tli + trr);
        bus.re[n - kb] += static_cast<float>(tlr + tri);
        bus.im[n - kb] += static_cast<float>(trr - tli);
    }
    sh.rng = seed;
}

// The start of a hop: each sheet's bus (the first of the cymbals' groups
// that shares its output), the strokes that landed in the last hop made
// ready for this hop's frame, and which sheets and buses make one.
void routeSheets(Engine& e) {
    for (int s = 0; s < kSheetBuses; ++s) {
        e.bus[s].active = false;
        e.bus[s].out = clamp(e.outs[3 + s], 0, kBuses - 1);
    }
    for (int p = 0; p < kSheets; ++p) {
        Sheet& sh = e.sheet[p];
        const int g = groupOf(kHat + p);
        int s = g - 3;
        for (int h = 3; h < g; ++h)
            if (e.outs[h] == e.outs[g]) {
                s = h - 3;
                break;
            }
        sh.bus = clamp(s, 0, kSheetBuses - 1);
        for (int q = 0; q < sh.kicks; ++q) sh.kick[q].ready = true;
        sh.ready = sh.kicks;
        sh.runs = sh.on && (sh.live || sh.ready > 0);
        if (sh.runs) e.bus[sh.bus].active = true;
    }
}

// A sheet's first slot of the hop: its decays, its continuum a hop on, the
// strokes that land in this frame, each band's place and level (the piece's
// place, the band's own difference between the channels as its strokes
// brought it, the two brought to the level's power between them), and the
// first half of its partials.
void sheetFirst(Engine& e, const Kit& k, const Controls& c, int o, Sheet& sh) {
    const Obj& ob = e.obj[o];
    sh.power = 0.0;
    sh.bandPower.fill(0.0);
    sheetDecays(e, k, c, o, sh);
    for (int b = 0; b < kBands; ++b) {
        const double y = sh.yTurb[b];
        sh.sTurb[b] = sh.kSt[b] * sh.sTurb[b] + sh.kTrt[b] * y;
        sh.yTurb[b] = sh.kYt[b] * y;
    }
    if (sh.ready > 0) sheetKicks(e, k, c, o, sh);
    const double level = e.levels[levelOf(o)];
    sh.heard = level > 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double l = ob.panL;
        const double r = ob.panR * sh.rho[b];
        const double norm = 0.5 * level * 1.41421356237 / sqrt(max(l * l + r * r, 1e-12));
        sh.bandL[b] = norm * l;
        sh.bandR[b] = norm * r;
    }
    runSheetModes(e, sh, e.bus[sh.bus], 0, sh.count / 2);
}

// ... and its second: the rest of its partials, its continuum, and its rest
// once it holds nothing more.
void sheetSecond(Engine& e, Sheet& sh) {
    SheetBus& bus = e.bus[sh.bus];
    runSheetModes(e, sh, bus, sh.count / 2, sh.count);
    // A bin's level: the band's over the root of its bins, and over what the
    // window's overlap gives noise (3 norm^2 a bin).
    const double norm = 1.0 / (4.0 * (kMinA0 * 0.5 + kMinA1 * 0.25));
    const double perBin = 1.0 / (1.7320508075688772 * norm);
    double turb = 0.0;
    double heard = 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double s = sh.sTurb[b];
        const double y = sh.yTurb[b];
        turb += s * s + y * y;
        const double a = s * perBin / sqrt(max(sh.binsIn[b], 1.0));
        sh.turbL[b] = 2.0 * a * sh.bandL[b];
        sh.turbR[b] = 2.0 * a * sh.bandR[b];
        heard = max(heard, s);
    }
    sh.quietTurb = heard < kQuiet * 1e-2 || !sh.heard;
    runSheetTurb(e, sh, bus);
    // The strokes it took are gone; any that landed since wait for the next.
    const int took = sh.ready;
    for (int q = took; q < sh.kicks; ++q) sh.kick[q - took] = sh.kick[q];
    sh.kicks -= took;
    sh.ready = 0;
    // What each band holds: its partials' mean square is two for a band's
    // amount of one.
    double held = 0.0;
    for (int b = 0; b < kBands; ++b) {
        const double s = sh.sTurb[b];
        sh.held[b] = 0.5 * sh.bandPower[b] + s * s;
        held += sh.held[b];
    }
    sh.top = sqrt(held);
    const double mean = 0.5 * sh.power / kBands + turb;
    if (mean > kQuiet * kQuiet * 1e-2 || sh.kicks > 0) {
        sh.live = true;
    } else {
        clearSheet(sh);
    }
}

// The inverse FFT's bit-reversed order, for frames `from` to `to`.
void sheetOrder(Engine& e, SheetBus& bus, int from, int to) {
    for (int i = from; i < to; ++i) {
        const int r = e.bitRev[i];
        if (r <= i) continue;
        const float tr = bus.re[i];
        const float ti = bus.im[i];
        bus.re[i] = bus.re[r];
        bus.im[i] = bus.im[r];
        bus.re[r] = tr;
        bus.im[r] = ti;
    }
}

// One pass of the inverse FFT (decimation in time, the turns positive):
// when the size is an odd power of two the first pass joins pairs, and each
// other joins two stages at once, four points a quarter of a block apart.
// The number of passes: 6 for 2048 and 4096 frames, 7 for 8192.
int sheetPasses(const Engine& e) { return (e.lg + 1) / 2; }

void sheetPass(Engine& e, SheetBus& bus, int pass) {
    const int n = e.size;
    const bool odd = e.lg % 2 == 1;
    if (odd && pass == 0) {
        for (int q = 0; q < n / 2; ++q) {
            const int i0 = 2 * q;
            const int i1 = i0 + 1;
            const float ar = bus.re[i0];
            const float ai = bus.im[i0];
            const float br = bus.re[i1];
            const float bi = bus.im[i1];
            bus.re[i0] = ar + br;
            bus.im[i0] = ai + bi;
            bus.re[i1] = ar - br;
            bus.im[i1] = ai - bi;
        }
        return;
    }
    const int lgL = (odd ? 1 : 0) + 2 * (odd ? pass - 1 : pass);
    if (lgL + 2 > e.lg) return;
    const int span = shl(1, lgL);
    const int stride = shr(n, lgL + 2);
    for (int q = 0; q < n / 4; ++q) {
        const int j = q & (span - 1);
        const int i0 = shl(shr(q, lgL), lgL + 2) + j;
        const int i1 = i0 + span;
        const int i2 = i1 + span;
        const int i3 = i2 + span;
        const int t1 = 2 * j * stride;
        const int t2 = j * stride;
        const float w1r = e.twCos[t1];
        const float w1i = e.twSin[t1];
        const float w2r = e.twCos[t2];
        const float w2i = e.twSin[t2];
        const float x0r = bus.re[i0];
        const float x0i = bus.im[i0];
        const float x1r = bus.re[i1];
        const float x1i = bus.im[i1];
        const float x2r = bus.re[i2];
        const float x2i = bus.im[i2];
        const float x3r = bus.re[i3];
        const float x3i = bus.im[i3];
        // The first stage: pairs `span` apart, turned by W(2 span)^j.
        const float ar = w1r * x1r - w1i * x1i;
        const float ai = w1r * x1i + w1i * x1r;
        const float br = w1r * x3r - w1i * x3i;
        const float bi = w1r * x3i + w1i * x3r;
        const float y0r = x0r + ar;
        const float y0i = x0i + ai;
        const float y1r = x0r - ar;
        const float y1i = x0i - ai;
        const float y2r = x2r + br;
        const float y2i = x2i + bi;
        const float y3r = x2r - br;
        const float y3i = x2i - bi;
        // The second: pairs twice as far apart, turned by W(4 span)^j and,
        // for the odd ones, a quarter turn more.
        const float cr = w2r * y2r - w2i * y2i;
        const float ci = w2r * y2i + w2i * y2r;
        const float dr = -(w2r * y3i + w2i * y3r);
        const float di = w2r * y3r - w2i * y3i;
        bus.re[i0] = y0r + cr;
        bus.im[i0] = y0i + ci;
        bus.re[i2] = y0r - cr;
        bus.im[i2] = y0i - ci;
        bus.re[i1] = y1r + dr;
        bus.im[i1] = y1i + di;
        bus.re[i3] = y1r - dr;
        bus.im[i3] = y1i - di;
    }
}

// Frames `from` to `to` of a bus's frame under the window into its ring,
// and its spectrum cleared for the next hop.
void sheetOverlap(Engine& e, SheetBus& bus, int from, int to) {
    for (int i = from; i < to; ++i) {
        const double w = e.window[i];
        const int at = (e.writeAt + i) & e.mask;
        bus.olaL[at] += static_cast<float>(bus.re[i] * w);
        bus.olaR[at] += static_cast<float>(bus.im[i] * w);
        bus.re[i] = 0.0f;
        bus.im[i] = 0.0f;
    }
}

// The sheets' slot of this tick: two for each sheet's partials and
// continuum, two for the bit-reversed order, seven for the FFT's passes,
// two for the window and the overlap, and the last to move on a hop.
void tickSheets(Engine& e, const Kit& k, const Controls& c) {
    const int slot = e.slot;
    if (slot == 0) routeSheets(e);
    if (slot < 2 * kSheets) {
        const int p = slot / 2;
        Sheet& sh = e.sheet[p];
        if (!sh.runs) return;
        if (slot % 2 == 0)
            sheetFirst(e, k, c, kHat + p, sh);
        else
            sheetSecond(e, sh);
        return;
    }
    const int n = e.size;
    for (SheetBus& bus : e.bus) {
        if (!bus.active) continue;
        if (slot == 20) sheetOrder(e, bus, 0, n / 2);
        if (slot == 21) sheetOrder(e, bus, n / 2, n);
        if (slot >= 22 && slot < 22 + sheetPasses(e)) sheetPass(e, bus, slot - 22);
        if (slot == 29) sheetOverlap(e, bus, 0, n / 2);
        if (slot == 30) sheetOverlap(e, bus, n / 2, n);
    }
    if (slot == kSlots - 1) {
        e.writeAt = (e.writeAt + e.hop) & e.mask;
        for (SheetBus& bus : e.bus) {
            bus.quiet = bus.active ? 0 : min(bus.quiet + 1, 99);
            bus.live = bus.quiet <= 5;
        }
    }
}

// n frames of a bus's ring from frame `at` of the tick, added to `to`: read
// only, so a tick cut in two plays the same.
void renderSheetBus(Engine& e, int s, Array<Frame, kMaxTick>& to, int at, int n) {
    SheetBus& bus = e.bus[s];
    if (!bus.live) return;
    int i = 0;
    for (Frame& f : to) {
        if (i >= n) break;
        const int r = (e.readAt + at + i) & e.mask;
        f.l += bus.olaL[r];
        f.r += bus.olaR[r];
        ++i;
    }
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Each control tick: how every piece rings on. Included after strokes.h.

// What a tick keeps of each band's two parts, for the piece's settings and
// the hand on it.
void decays(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const bool snare = o == kSnare1 || o == kSnare2;
    // Looser wires ring longer: a snare's slow part is its wires'.
    const double wire = exp2(1.6 * (0.5 - c.wireTension));
    for (int b = 0; b < m.bands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double longer = snare ? wire * ob.decay : ob.decay;
        const double hand = ob.choke * m.choke[g] / 8.686;
        ob.keepFast[b] = exp(-e.dt * (1000.0 / max(m.fastMs[b] * ob.decay, 0.05) + hand));
        ob.keepSlow[b] = exp(-e.dt * (1000.0 / max(m.slowMs[b] * longer, 0.05) + hand));
    }
    // The modes under a hand.
    ob.extra = ob.choke * m.choke[0] / 8.686;
}

// ... and a cymbal's: what a tick keeps of each band's fast attack (as its
// strokes brought it, for the pedal's place and the hand) and of its grain,
// which rings by the sheet's own law (sheetDecays) a tick at a time, and
// what the pedal, its tightness and the hand do to its modes.
void cymbalDecays(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    Sheet& sh = e.sheet[sheetOf(o)];
    const double tight = tightOf(c, o, ob.open);
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double dt = e.dt;
    for (int b = 0; b < kBands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double hand = ob.choke * m.choke[g] / 8.686;
        const double fast = sh.fastMs[b] * pedalLaw(k.hatFast, o, b, ob.open, ob.openRef);
        sh.keepFast[b] = exp(-e.dt * (1000.0 * tight / max(fast * ob.decay, 0.05) + hand));
        if (sh.grainy[b] == 0) continue;
        const double ring = 0.001 * sh.grainMs[b] * pedalLaw(k.hatSlow, o, b, ob.open, ob.openRef);
        const double ringT =
            0.001 * sh.grainTurbMs[b] * pedalLaw(k.hatTurb, o, b, ob.open, ob.openRef);
        const double inv = tight / (clamp(ring, 0.015, 5.0) * scale) + hand;
        const double invT = tight / (max(0.012, ringT) * scale) + hand;
        const double invB = 1000.0 / max(sh.grainBloomMs[b], 0.1) + hand;
        const double kS = exp(-dt * inv);
        const double kT = exp(-dt * invT);
        const double kY = exp(-dt * invB);
        const double diff = invB - inv;
        const double diffT = invB - invT;
        sh.grainKS[b] = kS;
        sh.grainKT[b] = kT;
        sh.grainKY[b] = kY;
        sh.grainKTr[b] = abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
        sh.grainKTrT[b] = abs(diffT) > 1e-4 ? invB * (kT - kY) / diffT : invB * dt * kT;
        // Its two channels: the piece's place and the band's own difference,
        // brought to a mean square of one.
        const double pl = ob.panL;
        const double pr = ob.panR * sh.grainRho[b];
        const double even = 1.41421356237 / sqrt(max(pl * pl + pr * pr, 1e-12));
        sh.grainL[b] = even * pl;
        sh.grainR[b] = even * pr;
    }
    ob.extra = ob.choke * m.choke[0] / 8.686;
    ob.modeScale = tight;
    if (o == kHat && ob.open != ob.openRef)
        ob.modeScale *= hatModeRing(k, ob.openRef) / hatModeRing(k, ob.open);
}

// A cymbal's control tick: its pedal and hand a tick on, each band's noise
// for the tick (its fast attack and, in power, its bridge and its grain) and
// how much of that noise its two channels share, its modes' steps, and its
// rest once nothing in it sounds.
void tickCymbal(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    Sheet& sh = e.sheet[sheetOf(o)];
    if (ob.open != ob.openTo) {
        const double step = e.dt / (0.001 * ob.openMs);
        ob.open =
            ob.open < ob.openTo ? min(ob.open + step, ob.openTo) : max(ob.open - step, ob.openTo);
        ob.dirty = true;
    }
    if (ob.choke != ob.chokeTo) {
        const double step = 1.5 * e.dt * 1000.0 / max(m.chokeMs, 1.0);
        ob.choke = ob.choke < ob.chokeTo ? min(ob.choke + step, ob.chokeTo) : ob.chokeTo;
        ob.dirty = true;
    }
    if (ob.dirty) {
        cymbalDecays(e, k, c, o);
        ob.dirty = false;
    }
    bool any = false;
    // The hand's own sound: a little of what the sheet's low bands hold.
    if (ob.grabbed > 0.0) {
        const double g = dbToGain(m.grab) * ob.grabbed * 0.1 * sh.top;
        for (int b = 0; b < kBands; ++b) {
            if (m.part[b] > 1 || sh.bandOn[b] == 0) continue;
            sh.fast[b * 2] += g;
            sh.fast[b * 2 + 1] += g;
        }
        ob.grabbed = 0.0;
    }
    for (int b = 0; b < kBands; ++b) {
        if (sh.bandOn[b] == 0) continue;
        bool sounding = false;
        // The grain a tick on: each share by its ring, and what its
        // reservoir gives it.
        const bool grainy = sh.grainy[b] != 0;
        double grain = 0.0;
        if (grainy) {
            const double y = sh.grainY[b];
            const double u = sh.grainU[b];
            const double gs = sh.grainKS[b] * sh.grainS[b] + sh.grainKTr[b] * y;
            const double gt = sh.grainKT[b] * sh.grainT[b] + sh.grainKTrT[b] * u;
            sh.grainS[b] = gs;
            sh.grainT[b] = gt;
            sh.grainY[b] = sh.grainKY[b] * y;
            sh.grainU[b] = sh.grainKY[b] * u;
            grain = gs * gs + gt * gt;
            if (y > kQuiet || u > kQuiet) sounding = true;
            if (sh.grainy[b] > 1) {
                sh.grainy[b] -= 1;
                sounding = true;
            }
        }
        double heard = 0.0;
        double alike = 0.0;
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            const double f = sh.fast[i] * sh.keepFast[b];
            sh.fast[i] = f;
            // The bridge adds in power: it and the attack are different
            // sounds. So does the grain.
            double to = sqrt(f * f + sh.bridge[i]);
            if (grainy) {
                const double gain = ch == 0 ? sh.grainL[b] : sh.grainR[b];
                const double own = grain * gain * gain;
                to = sqrt(f * f + sh.bridge[i] + own);
                heard += to * to;
                alike += sh.sharedFast[b] * f * f + sh.sharedGrain[b] * own;
            } else if (sh.sharedFast[b] > 0.0) {
                heard += to * to;
                alike += sh.sharedFast[b] * f * f;
            }
            sh.bridge[i] = 0.0;
            sh.env[i] = sh.envTo[i];
            sh.envTo[i] = to;
            sh.slope[i] = (to - sh.env[i]) / e.tick;
            if (to > kQuiet || sh.env[i] > kQuiet) sounding = true;
        }
        // The band's noise is alike in the two channels by the share of it
        // that is (the bridge is the sheet's, and no more alike than the
        // sheet): each channel's own noise mixed into the other's by half
        // the angle whose sine that share is.
        if (alike > 0.0 && heard > 0.0) {
            const double share = min(alike / heard, 0.98);
            const double same = sqrt(0.5 * (1.0 + sqrt(1.0 - share * share)));
            sh.same[b] = same;
            sh.cross[b] = 0.5 * share / same;
        } else {
            sh.same[b] = 1.0;
            sh.cross[b] = 0.0;
        }
        if (sounding) {
            if (sh.noisy[b] == 0) warmBand(sh, b);
            sh.noisy[b] = 1;
            any = true;
        } else if (sh.noisy[b] != 0 || grainy) {
            // Gone quiet: it starts again from its rest.
            sh.noisy[b] = 0;
            sh.grainy[b] = 0;
            sh.grainS[b] = 0.0;
            sh.grainY[b] = 0.0;
            sh.grainT[b] = 0.0;
            sh.grainU[b] = 0.0;
            sh.sharedFast[b] = 0.0;
            sh.sharedGrain[b] = 0.0;
            for (int ch = 0; ch < 2; ++ch) {
                const int i = b * 2 + ch;
                sh.fast[i] = 0.0;
                sh.env[i] = 0.0;
                sh.envTo[i] = 0.0;
                sh.slope[i] = 0.0;
            }
        }
    }
    // The modes: each one's step for the tick, and its rest once it has
    // rung out.
    const double steady = ob.pitchOff == 0.0 ? 0.0 : exp2(ob.pitchOff / 12.0) - 1.0;
    const double faster = ob.modeScale / max(ob.decay * ob.decayOff, 0.05);
    double energy = 0.0;
    for (int j = 0; j < kModes; ++j) {
        if (ob.modeLive[j] == 0) continue;
        const double own = ob.zr[j] * ob.zr[j] + ob.zi[j] * ob.zi[j];
        const double rown = ob.rzr[j] * ob.rzr[j] + ob.rzi[j] * ob.rzi[j];
        if (own <= kQuiet * kQuiet || ob.modeOn[j] == 0) {
            ob.modeLive[j] = 0;
            ob.riseLive[j] = 0;
            ob.voiceBin[j] = -1;
            ob.zr[j] = 0.0;
            ob.zi[j] = 0.0;
            ob.rzr[j] = 0.0;
            ob.rzi[j] = 0.0;
            continue;
        }
        energy += own;
        const double x = min((ob.rate[j] * faster + ob.extra) / e.fs, 1.0);
        const double r = 1.0 - x + 0.5 * x * x;
        const double d = clamp(ob.angle[j] * steady, -0.3, 0.3);
        const double d2 = d * d;
        const double cd = 1.0 - 0.5 * d2 + d2 * d2 / 24.0;
        const double sd = d * (1.0 - d2 / 6.0 + d2 * d2 / 120.0);
        const double crBase = ob.br[j] * cd - ob.bi[j] * sd;
        const double ciBase = ob.bi[j] * cd + ob.br[j] * sd;
        ob.cr[j] = r * crBase;
        ob.ci[j] = r * ciBase;
        if (rown > 1e-4 * kQuiet * kQuiet) {
            const double rx = min(x + ob.rise[j] / e.fs, 1.0);
            const double rr = 1.0 - rx + 0.5 * rx * rx;
            ob.rcr[j] = rr * crBase;
            ob.rci[j] = rr * ciBase;
            ob.riseLive[j] = 1;
        } else {
            ob.riseLive[j] = 0;
            ob.rzr[j] = 0.0;
            ob.rzi[j] = 0.0;
        }
    }
    ob.energy = energy;
    if (energy > 0.0) any = true;
    // A cymbal rings while its sheet does or a stroke waits for it; the
    // editor sees the sheet's level too.
    if (sh.live || sh.kicks > 0) any = true;
    ob.ringing = any || ob.held;
    ob.level = max(ob.level * e.levelKeep, 1.41421356237 * sh.top);
}

// A piece's control tick: its hand and wires a tick on, each band's level
// for the tick, the modes' steps, and its rest once nothing in it sounds.
// A cymbal has its own.
void tickObject(Engine& e, const Kit& k, const Controls& c, int o) {
    Obj& ob = e.obj[o];
    if (!ob.ringing && !ob.held) {
        ob.level = 0.0;
        return;
    }
    const Model& m = k.model[o];
    const int sp = sheetOf(o);
    if (sp >= 0 && e.sheet[sp].on) {
        tickCymbal(e, k, c, o);
        return;
    }
    // A hand bites over its own time; the wires come on or off over 4 ms.
    if (ob.choke != ob.chokeTo) {
        const double step = 1.5 * e.dt * 1000.0 / max(m.chokeMs, 1.0);
        ob.choke = ob.choke < ob.chokeTo ? min(ob.choke + step, ob.chokeTo) : ob.chokeTo;
        ob.dirty = true;
    }
    if (ob.wires != ob.wiresTo) {
        const double step = e.dt / 0.004;
        ob.wires = ob.wires < ob.wiresTo ? min(ob.wires + step, ob.wiresTo)
                                         : max(ob.wires - step, ob.wiresTo);
    }
    if (ob.dirty) {
        decays(e, k, c, o);
        ob.dirty = false;
    }
    if (ob.lidOn) {
        // The lid's place this tick, between its rest and wide open, and
        // its two sections there (a fourth-order Butterworth).
        // Once it has closed, the filter stays as it is until a stroke.
        ob.lid *= ob.lidKeep;
        if (ob.lid < 1e-4) ob.lid = 0.0;
        if (ob.lid > 0.0 || !ob.lidSettled) {
            const double w = twoPi * m.lidHz * exp(ob.lid * ob.lidSpan) / e.fs;
            const double cw = cos(w);
            const double sw = sin(w);
            for (int q = 0; q < 2; ++q) {
                const double alpha = sw * (q == 0 ? 0.923879533 : 0.382683432);
                const double norm = 1.0 / (1.0 + alpha);
                ob.lc[q * 3] = 0.5 * (1.0 - cw) * norm;
                ob.lc[q * 3 + 1] = -2.0 * cw * norm;
                ob.lc[q * 3 + 2] = (1.0 - alpha) * norm;
            }
            ob.lidSettled = ob.lid == 0.0;
        }
    }
    bool any = false;
    // The hand's own sound: a little of what its low bands hold.
    if (ob.grabbed > 0.0) {
        const double g = dbToGain(m.grab) * ob.grabbed;
        for (int b = 0; b < m.bands; ++b) {
            if (m.part[b] > 1) continue;
            for (int ch = 0; ch < 2; ++ch) ob.fast[b * 2 + ch] += g * ob.slow[b * 2 + ch];
        }
        ob.grabbed = 0.0;
    }
    // The shimmer's next turn: each band's level wanders toward a new
    // random place a few times a second.
    const double depth = ob.shimDepth;
    const double chase = ob.shimChase;
    if (depth > 0.0) {
        ob.shimCount += 1;
        if (ob.shimCount >= ob.shimPeriod) {
            ob.shimCount = 0;
            ob.shimTurn += 1;
            for (int i = 0; i < m.bands * 2; ++i)
                ob.shimTo[i] = scatter(kSeed + 101 * (o + 1), ob.shimTurn, i);
        }
    }
    for (int b = 0; b < m.bands; ++b) {
        if (ob.bandOn[b] == 0) continue;
        bool sounding = false;
        bool slowAlive = false;
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            const double f = ob.fast[i] * ob.keepFast[b];
            const double s = ob.slow[i] * ob.keepSlow[b];
            ob.fast[i] = f;
            ob.slow[i] = s;
            ob.shim[i] += (ob.shimTo[i] - ob.shim[i]) * chase;
            const double to = (f + s) * (1.0 + depth * ob.shim[i]);
            ob.env[i] = ob.envTo[i];
            ob.envTo[i] = to;
            ob.slope[i] = (to - ob.env[i]) / e.tick;
            if (to > kQuiet || ob.env[i] > kQuiet) sounding = true;
            if (s > kQuiet) slowAlive = true;
        }
        if (sounding) {
            ob.live[b] = 1;
            any = true;
        } else if (ob.live[b] != 0) {
            // Gone quiet: it starts again from nothing.
            ob.live[b] = 0;
            for (int ch = 0; ch < 2; ++ch) {
                const int i = b * 2 + ch;
                ob.fast[i] = 0.0;
                if (!slowAlive) ob.slow[i] = 0.0;
                ob.env[i] = 0.0;
                ob.envTo[i] = 0.0;
                ob.slope[i] = 0.0;
                ob.s1[i] = 0.0;
                ob.s2[i] = 0.0;
            }
        }
    }
    // The modes: what other drums put in, the bend and the damping letting
    // go, and each one's step for the tick.
    if (m.modes > 0) {
        for (int j = 0; j < 2; ++j) {
            ob.zr[j] += ob.symr[j] * ob.er[j];
            ob.zi[j] += ob.symr[j] * ob.ei[j];
            ob.symr[j] = 0.0;
        }
        ob.bend *= ob.bendKeep;
        ob.damp *= ob.dampKeep;
        if (abs(ob.bend) < 1e-5) ob.bend = 0.0;
        if (ob.damp < 1e-5) ob.damp = 0.0;
        const double sharp = ob.bend == 0.0 ? 0.0 : exp2(ob.bend / 12.0) - 1.0;
        const double steady = ob.pitchOff == 0.0 ? 0.0 : exp2(ob.pitchOff / 12.0) - 1.0;
        const double modeDecay = ob.decay * ob.decayOff;
        double energy = 0.0;
        for (int j = 0; j < m.modes; ++j) {
            if (ob.modeOn[j] == 0) continue;
            const double x =
                (ob.rate[j] / modeDecay + ob.damp * m.early[j] + ob.wires * m.wire[j] + ob.extra) /
                e.fs;
            const double r = max(1.0 - x + 0.5 * x * x, 0.0);
            const double d = clamp(ob.angle[j] * (sharp * m.glide[j] + steady), -0.3, 0.3);
            const double d2 = d * d;
            const double cd = 1.0 - 0.5 * d2 + d2 * d2 / 24.0;
            const double sd = d * (1.0 - d2 / 6.0 + d2 * d2 / 120.0);
            const double crBase = ob.br[j] * cd - ob.bi[j] * sd;
            const double ciBase = ob.bi[j] * cd + ob.br[j] * sd;
            ob.cr[j] = r * crBase;
            ob.ci[j] = r * ciBase;
            // A mode that has rung out rests until the next stroke.
            const double own = ob.zr[j] * ob.zr[j] + ob.zi[j] * ob.zi[j];
            if (own > kQuiet * kQuiet || ob.excited) {
                ob.modeLive[j] = 1;
                energy += own;
            } else if (ob.modeLive[j] != 0) {
                ob.modeLive[j] = 0;
                ob.zr[j] = 0.0;
                ob.zi[j] = 0.0;
            }
        }
        ob.energy = energy;
        if (energy > 0.0 || ob.excited) any = true;
    }
    ob.ringing = any || ob.held;
    ob.level *= e.levelKeep;
}

// The kit's control tick, when the tick's phase is 0: the sheets' rings a
// tick on, last tick's strokes cleared from the pieces, the sheets' slot of
// the hop, each stroke's next share delivered, each piece set for the tick.
void tickEngine(Engine& e, const Kit& k, const Controls& c) {
    for (SheetBus& bus : e.bus) {
        if (bus.olaL.size() == 0) continue;
        for (int i = 0; i < e.tick; ++i) {
            const int at = (e.readAt + i) & e.mask;
            bus.olaL[at] = 0.0f;
            bus.olaR[at] = 0.0f;
        }
    }
    e.readAt = (e.readAt + e.tick) & e.mask;
    for (int o = 0; o < kObjects; ++o) {
        Obj& ob = e.obj[o];
        ob.held = false;
        if (ob.excited) {
            const int modes = k.model[o].modes;
            const int stride = ob.exStride;
            for (int j = 0; j < modes; ++j) {
                const int base = j * stride;
                for (int i = 0; i < e.tick; ++i) {
                    ob.exRe[base + i] = 0.0;
                    ob.exIm[base + i] = 0.0;
                }
            }
            ob.push.fill(0.0);
            ob.excited = false;
        }
    }
    tickSheets(e, k, c);
    for (int v = 0; v < kHits; ++v)
        if (e.hit[v].active) tickHit(e, k, c, e.hit[v]);
    for (int o = 0; o < kObjects; ++o) tickObject(e, k, c, o);
    e.slot = e.slot + 1 >= kSlots ? 0 : e.slot + 1;
}

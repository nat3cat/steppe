// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A tick's sound: each piece's bands, modes and sheet, then the room.
// Included after ticks.h.

// n frames of band b of a piece added to its group's frames: each channel
// its own noise times its level's ramp (which runs on in `env` from one call
// to the next, so a tick cut in two by a block's end plays the same
// samples), through the band's filter.
void runBand(Obj& ob, int b, Array<Frame, kMaxTick>& to, int n) {
    const double b0 = ob.b0[b] * ob.scale;
    const double a1 = ob.a1[b];
    const double a2 = ob.a2[b];
    const int il = b * 2;
    const int ir = b * 2 + 1;
    double levelL = ob.env[il];
    double levelR = ob.env[ir];
    const double stepL = ob.slope[il];
    const double stepR = ob.slope[ir];
    double l1 = ob.s1[il];
    double l2 = ob.s2[il];
    double r1 = ob.s1[ir];
    double r2 = ob.s2[ir];
    int seedL = ob.noise[il];
    int seedR = ob.noise[ir];
    int at = 0;
    for (Frame& f : to) {
        if (at >= n) break;
        seedL = seedL * 1664525 + 1013904223;
        seedR = seedR * 1664525 + 1013904223;
        levelL += stepL;
        levelR += stepR;
        const double xl = b0 * levelL * (seedL >> 8);
        const double xr = b0 * levelR * (seedR >> 8);
        const double yl = xl + l1;
        const double yr = xr + r1;
        l1 = l2 - a1 * yl;
        r1 = r2 - a1 * yr;
        l2 = -xl - a2 * yl;
        r2 = -xr - a2 * yr;
        f.l += yl;
        f.r += yr;
        ++at;
    }
    ob.env[il] = levelL;
    ob.env[ir] = levelR;
    ob.s1[il] = l1;
    ob.s2[il] = l2;
    ob.s1[ir] = r1;
    ob.s2[ir] = r2;
    ob.noise[il] = seedL;
    ob.noise[ir] = seedR;
}

// n frames of a piece's modes added to its frames, from frame `at` of the
// tick: each a turn and a decay, plus this tick's strokes; a rising mode
// with its counter-phasor, a turned one with its other half in the right
// channel.
void runModes(Engine& e, Obj& ob, int modes, int at, int n) {
    const int stride = ob.exStride;
    for (int j = 0; j < modes; ++j) {
        if (ob.modeOn[j] == 0 || ob.modeLive[j] == 0) continue;
        const double cr = ob.cr[j];
        const double ci = ob.ci[j];
        double zr = ob.zr[j];
        double zi = ob.zi[j];
        const int base = j * stride + at;
        int i = 0;
        const double gl = ob.gl[j];
        const double gr = ob.gr[j];
        const double gq = ob.gq[j];
        if (ob.riseLive[j] != 0) {
            const double rcr = ob.rcr[j];
            const double rci = ob.rci[j];
            double rzr = ob.rzr[j];
            double rzi = ob.rzi[j];
            if (ob.excited) {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double exr = ob.exRe[base + i];
                    const double exi = ob.exIm[base + i];
                    const double re = zr * cr - zi * ci + exr;
                    zi = zr * ci + zi * cr + exi;
                    zr = re;
                    const double rre = rzr * rcr - rzi * rci - exr;
                    rzi = rzr * rci + rzi * rcr - exi;
                    rzr = rre;
                    const double sr = zr + rzr;
                    const double si = zi + rzi;
                    f.l += gl * si;
                    f.r += gr * si + gq * sr;
                    ++i;
                }
            } else {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double re = zr * cr - zi * ci;
                    zi = zr * ci + zi * cr;
                    zr = re;
                    const double rre = rzr * rcr - rzi * rci;
                    rzi = rzr * rci + rzi * rcr;
                    rzr = rre;
                    const double sr = zr + rzr;
                    const double si = zi + rzi;
                    f.l += gl * si;
                    f.r += gr * si + gq * sr;
                    ++i;
                }
            }
            ob.rzr[j] = rzr;
            ob.rzi[j] = rzi;
        } else if (gq != 0.0) {
            // A turned mode: the right channel hears it further round.
            if (ob.excited) {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double re = zr * cr - zi * ci + ob.exRe[base + i];
                    zi = zr * ci + zi * cr + ob.exIm[base + i];
                    zr = re;
                    f.l += gl * zi;
                    f.r += gr * zi + gq * zr;
                    ++i;
                }
            } else {
                for (Frame& f : e.out) {
                    if (i >= n) break;
                    const double re = zr * cr - zi * ci;
                    zi = zr * ci + zi * cr;
                    zr = re;
                    f.l += gl * zi;
                    f.r += gr * zi + gq * zr;
                    ++i;
                }
            }
        } else if (ob.excited) {
            for (Frame& f : e.out) {
                if (i >= n) break;
                const double re = zr * cr - zi * ci + ob.exRe[base + i];
                zi = zr * ci + zi * cr + ob.exIm[base + i];
                zr = re;
                f.l += gl * zi;
                f.r += gr * zi;
                ++i;
            }
        } else {
            for (Frame& f : e.out) {
                if (i >= n) break;
                const double re = zr * cr - zi * ci;
                zi = zr * ci + zi * cr;
                zr = re;
                f.l += gl * zi;
                f.r += gr * zi;
                ++i;
            }
        }
        ob.zr[j] = zr;
        ob.zi[j] = zi;
    }
}

// n frames of band b of a cymbal's noise added to its frames: each channel
// its own white noise, complex, through the band's two poles, the real part
// times the band's level as it ramps (which runs on in `env` from one call
// to the next, so a tick cut in two by a block's end plays the same
// samples). The noise itself never changes with the level: the level is the
// sound's envelope exactly, and the band's filter is never in its way. A
// band whose channels share some of their noise (a short stroke's grain)
// has each channel's mixed into the other's first.
void runNoise(Sheet& sh, int b, Array<Frame, kMaxTick>& to, int n) {
    const double p1r = sh.pole[b * 4];
    const double p1i = sh.pole[b * 4 + 1];
    const double p2r = sh.pole[b * 4 + 2];
    const double p2i = sh.pole[b * 4 + 3];
    const double unit = sh.unit[b];
    const double same = sh.same[b];
    const double cross = sh.cross[b];
    const bool shared = cross != 0.0;
    const int il = b * 2;
    const int ir = b * 2 + 1;
    double levelL = sh.env[il];
    double levelR = sh.env[ir];
    const double stepL = sh.slope[il];
    const double stepR = sh.slope[ir];
    double l1r = sh.state[b * 8];
    double l1i = sh.state[b * 8 + 1];
    double l2r = sh.state[b * 8 + 2];
    double l2i = sh.state[b * 8 + 3];
    double r1r = sh.state[b * 8 + 4];
    double r1i = sh.state[b * 8 + 5];
    double r2r = sh.state[b * 8 + 6];
    double r2i = sh.state[b * 8 + 7];
    int seedL = sh.seed[il];
    int seedR = sh.seed[ir];
    int at = 0;
    for (Frame& f : to) {
        if (at >= n) break;
        seedL = seedL * 1664525 + 1013904223;
        const double xlr = seedL >> 8;
        seedL = seedL * 1664525 + 1013904223;
        const double xli = seedL >> 8;
        seedR = seedR * 1664525 + 1013904223;
        const double xrr = seedR >> 8;
        seedR = seedR * 1664525 + 1013904223;
        const double xri = seedR >> 8;
        const double a = p1r * l1r - p1i * l1i + xlr;
        l1i = p1r * l1i + p1i * l1r + xli;
        l1r = a;
        const double c = p2r * l2r - p2i * l2i + l1r;
        l2i = p2r * l2i + p2i * l2r + l1i;
        l2r = c;
        const double d = p1r * r1r - p1i * r1i + xrr;
        r1i = p1r * r1i + p1i * r1r + xri;
        r1r = d;
        const double g = p2r * r2r - p2i * r2i + r1r;
        r2i = p2r * r2i + p2i * r2r + r1i;
        r2r = g;
        levelL += stepL;
        levelR += stepR;
        if (shared) {
            f.l += (same * l2r + cross * r2r) * unit * levelL;
            f.r += (same * r2r + cross * l2r) * unit * levelR;
        } else {
            f.l += l2r * unit * levelL;
            f.r += r2r * unit * levelR;
        }
        ++at;
    }
    sh.env[il] = levelL;
    sh.env[ir] = levelR;
    sh.state[b * 8] = l1r;
    sh.state[b * 8 + 1] = l1i;
    sh.state[b * 8 + 2] = l2r;
    sh.state[b * 8 + 3] = l2i;
    sh.state[b * 8 + 4] = r1r;
    sh.state[b * 8 + 5] = r1i;
    sh.state[b * 8 + 6] = r2r;
    sh.state[b * 8 + 7] = r2i;
    sh.seed[il] = seedL;
    sh.seed[ir] = seedR;
}

// A piece's loudest lately, for the editor.
void topLevel(Engine& e, Obj& ob, int n) {
    double top = ob.level;
    int i = 0;
    for (Frame& f : e.out) {
        if (i >= n) break;
        const double a = f.l < 0.0 ? -f.l : f.l;
        const double b = f.r < 0.0 ? -f.r : f.r;
        if (a > top) top = a;
        if (b > top) top = b;
        ++i;
    }
    ob.level = top;
}

// n frames of a cymbal from frame `at` of the tick: its noise and its
// modes. (Its sheet's frames play from their bus.)
void renderCymbal(Engine& e, int o, int at, int n) {
    Obj& ob = e.obj[o];
    Sheet& sh = e.sheet[sheetOf(o)];
    int i = 0;
    for (Frame& f : e.out) {
        if (i >= n) break;
        f.l = 0.0;
        f.r = 0.0;
        ++i;
    }
    for (int b = 0; b < kBands; ++b)
        if (sh.noisy[b] != 0) runNoise(sh, b, e.out, n);
    if (ob.energy > 0.0) runModes(e, ob, kModes, at, n);
    topLevel(e, ob, n);
}

void renderObject(Engine& e, const Kit& k, int o, int at, int n) {
    Obj& ob = e.obj[o];
    const Model& m = k.model[o];
    const int sp = sheetOf(o);
    if (sp >= 0 && e.sheet[sp].on) {
        renderCymbal(e, o, at, n);
        return;
    }
    bool noisy = false;
    for (int b = 0; b < m.bands; ++b)
        if (ob.live[b] != 0) noisy = true;
    // Whether the noise's filters run is settled once a tick, and they are
    // put to rest only at its end, so that a tick cut in two plays the same.
    const bool last = at + n >= e.tick;
    if (at == 0) {
        ob.hpRun = ob.hpOn && (noisy || abs(ob.hs[0]) + abs(ob.hs[2]) > kFloor);
        ob.lidRun =
            ob.lidOn &&
            (noisy || abs(ob.ls[0]) + abs(ob.ls[2]) + abs(ob.ls[4]) + abs(ob.ls[6]) > kFloor);
    }
    // The bands, each channel of each into its group. Only the groups that
    // have a band sounding are cleared, and mixed below.
    bool low = false;
    bool mid = false;
    bool high = false;
    if (noisy) {
        for (int b = 0; b < m.bands; ++b) {
            if (ob.live[b] == 0) continue;
            const int g = clamp(m.part[b], 0, kParts - 1);
            auto& group = e.part[g];
            if (g == 0 ? !low : (g == 1 ? !mid : !high)) {
                int i = 0;
                for (Frame& f : group) {
                    if (i >= n) break;
                    f.l = 0.0;
                    f.r = 0.0;
                    ++i;
                }
                if (g == 0) low = true;
                if (g == 1) mid = true;
                if (g == 2) high = true;
            }
            runBand(ob, b, group, n);
        }
    }
    // Then, a frame at a time: each group's channels mixed into each other
    // for their correlation, the noise's high-pass (it runs while anything
    // is left in it), its lid, and the strokes' push as it is.
    {
        auto& group0 = e.part[0];
        auto& group1 = e.part[1];
        auto& group2 = e.part[2];
        const double same0 = ob.mixSame[0];
        const double same1 = ob.mixSame[1];
        const double same2 = ob.mixSame[2];
        const double cross0 = ob.mixCross[0];
        const double cross1 = ob.mixCross[1];
        const double cross2 = ob.mixCross[2];
        const bool hp = ob.hpRun;
        const double hb = ob.hb;
        const double ha1 = ob.ha1;
        const double ha2 = ob.ha2;
        double hl1 = ob.hs[0];
        double hl2 = ob.hs[1];
        double hr1 = ob.hs[2];
        double hr2 = ob.hs[3];
        const bool lid = ob.lidRun;
        const double pb = ob.lc[0];
        const double pa1 = ob.lc[1];
        const double pa2 = ob.lc[2];
        const double qb = ob.lc[3];
        const double qa1 = ob.lc[4];
        const double qa2 = ob.lc[5];
        double pl1 = ob.ls[0];
        double pl2 = ob.ls[1];
        double pr1 = ob.ls[2];
        double pr2 = ob.ls[3];
        double ql1 = ob.ls[4];
        double ql2 = ob.ls[5];
        double qr1 = ob.ls[6];
        double qr2 = ob.ls[7];
        const bool pushed = ob.excited;
        const double panL = ob.panL;
        const double panR = ob.panR;
        int i = 0;
        for (Frame& f : e.out) {
            if (i >= n) break;
            double l = 0.0;
            double r = 0.0;
            if (low) {
                const Frame& p = group0[i];
                l += same0 * p.l + cross0 * p.r;
                r += same0 * p.r + cross0 * p.l;
            }
            if (mid) {
                const Frame& p = group1[i];
                l += same1 * p.l + cross1 * p.r;
                r += same1 * p.r + cross1 * p.l;
            }
            if (high) {
                const Frame& p = group2[i];
                l += same2 * p.l + cross2 * p.r;
                r += same2 * p.r + cross2 * p.l;
            }
            if (hp) {
                const double xl = hb * l;
                const double yl = xl + hl1;
                hl1 = hl2 - 2.0 * xl - ha1 * yl;
                hl2 = xl - ha2 * yl;
                l = yl;
                const double xr = hb * r;
                const double yr = xr + hr1;
                hr1 = hr2 - 2.0 * xr - ha1 * yr;
                hr2 = xr - ha2 * yr;
                r = yr;
            }
            if (lid) {
                const double xl = pb * l;
                const double yl = xl + pl1;
                pl1 = pl2 + 2.0 * xl - pa1 * yl;
                pl2 = xl - pa2 * yl;
                const double xr = pb * r;
                const double yr = xr + pr1;
                pr1 = pr2 + 2.0 * xr - pa1 * yr;
                pr2 = xr - pa2 * yr;
                const double ul = qb * yl;
                const double vl = ul + ql1;
                ql1 = ql2 + 2.0 * ul - qa1 * vl;
                ql2 = ul - qa2 * vl;
                l = vl;
                const double ur = qb * yr;
                const double vr = ur + qr1;
                qr1 = qr2 + 2.0 * ur - qa1 * vr;
                qr2 = ur - qa2 * vr;
                r = vr;
            }
            if (pushed) {
                const double push = ob.push[at + i];
                l += panL * push;
                r += panR * push;
            }
            f.l = l;
            f.r = r;
            ++i;
        }
        if (hp) {
            if (last && !noisy && abs(hl1) + abs(hr1) < kFloor) {
                hl1 = 0.0;
                hl2 = 0.0;
                hr1 = 0.0;
                hr2 = 0.0;
            }
            ob.hs[0] = hl1;
            ob.hs[1] = hl2;
            ob.hs[2] = hr1;
            ob.hs[3] = hr2;
        }
        if (lid) {
            if (last && !noisy && abs(pl1) + abs(pr1) < kFloor) {
                pl1 = 0.0;
                pl2 = 0.0;
                pr1 = 0.0;
                pr2 = 0.0;
            }
            if (last && !noisy && abs(ql1) + abs(qr1) < kFloor) {
                ql1 = 0.0;
                ql2 = 0.0;
                qr1 = 0.0;
                qr2 = 0.0;
            }
            ob.ls[0] = pl1;
            ob.ls[1] = pl2;
            ob.ls[2] = pr1;
            ob.ls[3] = pr2;
            ob.ls[4] = ql1;
            ob.ls[5] = ql2;
            ob.ls[6] = qr1;
            ob.ls[7] = qr2;
        }
    }
    if (ob.energy > 0.0 || ob.excited) runModes(e, ob, m.modes, at, n);
    topLevel(e, ob, n);
}

// --- the room ------------------------------------------------------------------------------

// Its rings, for the longest space at this rate.
void sizeRoom(Room& r, double fs) {
    int early = 1024;
    while (early < 0.13 * fs) early *= 2;
    int line = 1024;
    while (line < 0.08 * fs) line *= 2;
    r.early.resize(2 * early);
    r.lines.resize(kLines * line);
    r.earlyMask = early - 1;
    r.lineMask = line - 1;
    r.lineStride = line;
}

// The room for a space (0 studio, 1 booth, 2 live room, 3 hall, 4 dry) and
// a decay scale: the studio is the measured room, the rest designed from it.
void setRoom(Room& r, const Kit& k, int space, double decay, double fs) {
    const bool booth = space == 1;
    const bool live = space == 2;
    const bool hall = space == 3;
    r.on = space != 4;
    const double reach = hall ? 3.2 : (live ? 1.9 : (booth ? 0.55 : 1.0));
    const double before = hall ? 18.0 : 0.0;
    const double trim = booth ? -3.0 : 0.0;
    for (int j = 0; j < kTaps; ++j) {
        Tap& t = r.tap[j];
        const double ms = before + k.tapMs[j] * reach;
        t.l = max(1, roundToInt(ms * 0.001 * fs));
        t.r = max(1, roundToInt((ms + (j % 2 == 0 ? 0.23 : -0.19)) * 0.001 * fs));
        const double g = dbToGain(k.tapDb[j] + trim);
        const double lean = j % 2 == 0 ? 0.75 : -0.75;
        t.gainL = g * dbToGain(lean);
        t.gainR = g * dbToGain(-lean);
    }
    double low = hall ? 2.2 : (live ? 0.9 : (booth ? 0.15 : k.roomLow));
    double high = hall ? 1.0 : (live ? 0.5 : (booth ? 0.08 : k.roomHigh));
    low *= decay;
    high *= decay;
    r.tail = low;
    const double size = hall ? 3.3 : (live ? 2.0 : (booth ? 0.7 : 1.0));
    const Array<double, kLines> ms = {7.3, 9.1, 11.3, 13.7, 15.1, 17.9, 19.7, 22.3};
    for (int j = 0; j < kLines; ++j) {
        Line& ln = r.line[j];
        ln.length = clamp(roundToInt(ms[j] * size * 0.001 * fs), 2, r.lineMask);
        const double d = ln.length / fs;
        ln.gain = dbToGain(-60.0 * d / low);
        // A one-pole low-pass that takes the 8 kHz decay down to `high`.
        const double drop = dbToGain(-60.0 * d * (1.0 / high - 1.0 / low));
        const double fc = min(8000.0 / sqrt(max(1.0 / (drop * drop) - 1.0, 1e-6)), 0.45 * fs);
        ln.cut = 1.0 - exp(-twoPi * fc / fs);
    }
    r.inK = 1.0 - exp(-twoPi * min(k.roomCut, 0.45 * fs) / fs);
    r.lowK = k.roomFloor > 0.0 ? 1.0 - exp(-twoPi * min(k.roomFloor, 0.45 * fs) / fs) : 0.0;
    r.wet = dbToGain(k.roomWet + (hall ? 4.0 : (live ? 3.0 : 0.0)));
}

// n frames through the room, in place: what goes in comes back as what the
// room adds to it. It rests once it has been silent for longer than its
// rings.
void runRoom(Room& r, Array<Frame, kMaxTick>& io, int n) {
    const int stride = r.earlyMask + 1;
    const double hh = 0.35355339059327373;  // 1 / sqrt(8)
    int i = 0;
    for (Frame& f : io) {
        if (i >= n) break;
        ++i;
        const double l = f.l;
        const double rt = f.r;
        f.l = 0.0;
        f.r = 0.0;
        if (!r.on) continue;
        if (l != 0.0 || rt != 0.0) r.quiet = 0;
        if (r.quiet > r.earlyMask + r.lineMask + 2) continue;
        r.inL += (l - r.inL) * r.inK;
        r.inR += (rt - r.inR) * r.inK;
        // The early reflections carry what is above the room's floor: the
        // low partials reach the pair as they left the piece.
        r.lowL += (r.inL - r.lowL) * r.lowK;
        r.lowR += (r.inR - r.lowR) * r.lowK;
        r.earlyAt = (r.earlyAt + 1) & r.earlyMask;
        r.early[r.earlyAt] = r.inL - r.lowL;
        r.early[stride + r.earlyAt] = r.inR - r.lowR;
        double el = 0.0;
        double er = 0.0;
        for (Tap& t : r.tap) {
            el += t.gainL * r.early[(r.earlyAt - t.l) & r.earlyMask];
            er += t.gainR * r.early[stride + ((r.earlyAt - t.r) & r.earlyMask)];
        }
        // The lines, each through its low-pass and decay, then a Hadamard matrix.
        int j = 0;
        for (Line& ln : r.line) {
            const double rd =
                r.lines[j * r.lineStride + ((r.lineAt - (ln.length - 1)) & r.lineMask)];
            ln.state += (rd - ln.state) * ln.cut;
            ln.out = ln.state * ln.gain;
            ++j;
        }
        const double o0 = r.line[0].out;
        const double o1 = r.line[1].out;
        const double o2 = r.line[2].out;
        const double o3 = r.line[3].out;
        const double o4 = r.line[4].out;
        const double o5 = r.line[5].out;
        const double o6 = r.line[6].out;
        const double o7 = r.line[7].out;
        const double a0 = o0 + o1;
        const double a1 = o0 - o1;
        const double a2 = o2 + o3;
        const double a3 = o2 - o3;
        const double a4 = o4 + o5;
        const double a5 = o4 - o5;
        const double a6 = o6 + o7;
        const double a7 = o6 - o7;
        const double c0 = a0 + a2;
        const double c1 = a1 + a3;
        const double c2 = a0 - a2;
        const double c3 = a1 - a3;
        const double c4 = a4 + a6;
        const double c5 = a5 + a7;
        const double c6 = a4 - a6;
        const double c7 = a5 - a7;
        const double xin = 0.35 * (r.inL + r.inR + 0.5 * (el + er));
        const double xd = 0.35 * (r.inL - r.inR + 0.5 * (el - er));
        r.lineAt = (r.lineAt + 1) & r.lineMask;
        r.lines[0 * r.lineStride + r.lineAt] = hh * (c0 + c4) + xin;
        r.lines[1 * r.lineStride + r.lineAt] = hh * (c1 + c5) + xd;
        r.lines[2 * r.lineStride + r.lineAt] = hh * (c2 + c6) - xin;
        r.lines[3 * r.lineStride + r.lineAt] = hh * (c3 + c7) + xd;
        r.lines[4 * r.lineStride + r.lineAt] = hh * (c0 - c4) + xin;
        r.lines[5 * r.lineStride + r.lineAt] = hh * (c1 - c5) - xd;
        r.lines[6 * r.lineStride + r.lineAt] = hh * (c2 - c6) + xin;
        r.lines[7 * r.lineStride + r.lineAt] = hh * (c3 - c7) - xd;
        // The late field at the pair: two orthogonal sums of the lines.
        const double tl = o0 - o2 + o4 + o6 + o1 - o3 - o5 + o7;
        const double tr = o1 + o3 - o5 + o7 - o0 - o2 - o4 + o6;
        const double outL = el + r.wet * tl;
        const double outR = er + r.wet * tr;
        f.l = outL;
        f.r = outR;
        if (abs(outL) + abs(outR) + abs(r.inL) + abs(r.inR) + abs(r.lowL) + abs(r.lowR) > 1e-10)
            r.quiet = 0;
        else
            r.quiet += 1;
    }
}

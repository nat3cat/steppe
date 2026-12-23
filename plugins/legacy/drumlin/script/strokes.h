// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Strokes: which piece a key strikes, and what the stroke puts into it.
// Included after settings.h.

// A hand on a cymbal: its bands damp at the choked rates, the harder the
// firmer the hand, and the hand makes its own small sound.
void grab(Engine& e, int o, double firm) {
    Obj& ob = e.obj[o];
    if (!ob.ringing) return;
    ob.chokeTo = clamp(0.5 + firm, 0.5, 1.5);
    ob.grabbed = firm;
}

// The hi-hat's pedal to a position, 0 closed to 1 open. Closing a ringing
// hi-hat ramps over 15 ms so it chokes without a click; opening (or moving
// while silent) applies at once so the stroke rings at its true openness
// from sample 0.
void pedal(Engine& e, double to, bool follow) {
    Obj& ob = e.obj[kHat];
    const double target = clamp(to, 0.0, 1.0);
    ob.openTo = target;
    ob.openMs = 15.0;
    if (target > ob.open || !ob.ringing) {
        ob.open = target;
        ob.dirty = true;
    }
    ob.follow = follow;
}

// A stroke: hit `slot` becomes articulation `recipe` (or, with hatAt from 0
// to 1, a stick on the hi-hat at that openness) played with the tone of
// velocity `tone` at the level of velocity `vel` (both 1 .. 127), trimmed by
// `trim` dB. `mixed` is false for the fitter: the layer exactly as fitted,
// at the level of its recordings.
bool stroke(Engine& e, const Kit& k, const Controls& c, int slot, int recipe, double hatAt,
            double tone, double vel, double trim, bool mixed) {
    Hit& h = e.hit[slot];
    h.active = false;
    // The stroke at this strength: the hi-hat's between the two measured
    // steps either side of where the pedal is. Its level in the mix is the
    // articulation's hardest layer's, and what Dynamics scales is how far
    // this layer and velocity lie under that.
    Layer& l = e.scratch[0];
    double track = 0.955;
    double place = 0.0;  // dB: the hardest layer's place in the mix
    int o = kHat;
    int wires = -1;
    if (hatAt >= 0.0) {
        const double at = clamp(hatAt, 0.0, 1.0) * (kSteps - 1);
        const int s = min(floorToInt(at), kSteps - 2);
        const Recipe& ra = k.recipe[rHat + s];
        const Recipe& rb = k.recipe[rHat + s + 1];
        if (ra.layers < 1 || rb.layers < 1) return false;
        layerAt(ra, tone, e.scratch[1]);
        layerAt(rb, tone, e.scratch[2]);
        blendLayers(e.scratch[1], e.scratch[2], at - s, l);
        track = lerp(ra.track, rb.track, at - s);
        place = lerp(ra.layer[ra.layers - 1].volume, rb.layer[rb.layers - 1].volume, at - s);
        // The recorded strokes it lies between: two strengths at each step.
        h.bodies = 0;
        h.draw.fill(0.0);
        int la = 0;
        const double ta = layerSpan(ra, tone, la);
        strokeSource(h, ra.layer[la], (1.0 - (at - s)) * (1.0 - ta));
        strokeSource(h, ra.layer[min(la + 1, ra.layers - 1)], (1.0 - (at - s)) * ta);
        int lb = 0;
        const double tb = layerSpan(rb, tone, lb);
        strokeSource(h, rb.layer[lb], (at - s) * (1.0 - tb));
        strokeSource(h, rb.layer[min(lb + 1, rb.layers - 1)], (at - s) * tb);
    } else {
        const Recipe& r = k.recipe[recipe];
        if (r.layers < 1) return false;
        layerAt(r, tone, l);
        track = r.track;
        place = r.layer[r.layers - 1].volume;
        o = r.object;
        if (o == kSnare1 || o == kSnare2) wires = r.wires;
        h.bodies = 0;
        h.draw.fill(0.0);
        int la = 0;
        const double ta = layerSpan(r, tone, la);
        strokeSource(h, r.layer[la], 1.0 - ta);
        strokeSource(h, r.layer[min(la + 1, r.layers - 1)], ta);
    }
    const Model& m = k.model[o];
    Obj& ob = e.obj[o];
    const int family = familyOf(o);
    const int n = ob.strokes;
    ob.strokes = n + 1;
    const double human = c.humanize;
    const bool drum = o < kDrums;

    // Its level: the layer's own, its place in the mix, the velocity's.
    const double lift = human * k.humanLevel[family] * deviate(kSeed + o, n, 1);
    const double db =
        l.level + place + c.dynamics * (l.volume - place + levelLaw(track, vel)) + trim + lift;
    const double amp = mixed ? dbToGain(db + kOutDb) : dbToGain(l.level);
    // How hard the stick or beater is: its contact time, and the hit's tilt.
    const double hard = (o == kKick ? c.kickBeater : c.stick) - 0.5;
    const double tiltHit = 12.0 * hard + human * k.humanHit[family] * deviate(kSeed + o, n, 2);
    const double tiltBody = human * k.humanBody[family] * deviate(kSeed + o, n, 3);
    const double decayScale =
        clamp(1.0 + human * k.humanDecay[family] * deviate(kSeed + o, n, 4), 0.5, 1.8);
    const double longer = 20.0 * log10(decayScale);
    const double lean = human * k.humanPlace[family] * deviate(kSeed + o, n, 5);

    h.object = o;
    h.age = 0;
    h.drum = drum;
    h.amp = amp;
    h.wires = wires;
    // The pitch: its bend and how fast a tick lets it go, plus steady per-hit scatter.
    const double bendScale = o >= kTomFloor && o <= kTomHigh ? c.tomsBend : 1.0;
    h.bend = l.bend * bendScale;
    h.bendKeep = exp(-e.dt * 1000.0 / max(l.bendMs, 1.0));
    h.pitchOff = human * k.humanPitch[family] * 0.01 * deviate(kSeed + o, n, 6);
    h.decayOff = decayScale;
    h.damp = l.damp;
    h.dampKeep = exp(-e.dt * 1000.0 / max(l.dampMs, 1.0));

    // The contact, into the modes.
    h.pulseLength = max(1, roundToInt(l.contact * exp2(-1.5 * hard) * 0.001 * e.fs));
    h.pulseAt = 0;
    const double turn = twoPi / h.pulseLength;
    h.pcStep = cos(turn);
    h.psStep = sin(turn);
    h.pc = cos(0.5 * turn);
    h.ps = sin(0.5 * turn);

    const int sp = sheetOf(o);
    const bool sheeted = sp >= 0 && e.sheet[sp].on;
    for (int j = 0; j < kModes; ++j) {
        if (sheeted || j >= m.modes || l.mode[j] <= -119.0) {
            h.mr[j] = 0.0;
            h.mi[j] = 0.0;
            continue;
        }
        const double g = amp * dbToGain(l.mode[j]);
        h.mr[j] = g * ob.er[j];
        h.mi[j] = g * ob.ei[j];
    }

    // The stroke's own push on the air: a harder beater's is shorter.
    h.push = l.thump > -119.0 ? amp * dbToGain(l.thump) : 0.0;
    h.pushLength = max(2, roundToInt(l.thumpMs * exp2(-1.5 * hard) * 0.001 * e.fs));
    h.pushAt = 0;
    const double cycle = twoPi / h.pushLength;
    h.tcStep = cos(cycle);
    h.tsStep = sin(cycle);
    h.tc = cos(0.5 * cycle);
    h.ts = sin(0.5 * cycle);

    // The bands: each channel's amounts, with the group's level difference.
    // A cymbal's bands are its sheet's: what its noise gives at once (a
    // band's level is its RMS, past its place and its band's difference
    // between the channels), and what its sheet's partials and continuum
    // take, how much of it blooms and how slowly (a bow stroke's follow
    // Wash, as a ride's wash is its sheet's).
    const bool snare = o == kSnare1 || o == kSnare2;
    const double wireGain = o == kSnare1 ? c.snareWires : c.snare2Wires;
    const double wash =
        recipe == rRide1 || recipe == rRide2 || recipe == rRide2Edge ? c.rideWash : 1.0;
    const double bloom = o >= kCrash1 && o <= kSplash ? c.crashBloom : 1.0;
    h.sheeted = sheeted;
    // What of its body the sheet rings, and what is noise in time (the
    // grain): the two share each band's power. A stroke that is all grain
    // never wakes its sheet.
    h.mix = sheeted ? clamp(l.sheetMix, 0.0, 1.0) : 1.0;
    const double toSheet = sqrt(h.mix);
    const double toGrain = sqrt(1.0 - h.mix);
    h.bridged = sheeted && h.mix > 0.0;
    h.click = sheeted ? max(l.click, 0.0) : 0.0;
    for (int g = 0; g < kParts; ++g) h.common[g] = clamp(l.common[g], 0.0, 0.98);
    h.seed = hashOf(kSeed + o, n, 4243);
    h.openAt = hatAt >= 0.0 ? clamp(hatAt, 0.0, 1.0) : ob.openTo;
    h.bell = o == kRide1 || o == kRide2 ? c.rideBell : 0.0;
    for (int b = 0; b < kBands; ++b) {
        h.fastMs[b] = max(l.fastMs[b], 0.5);
        h.slowMs[b] = max(l.slowMs[b], 1.0);
        h.turbMs[b] = max(l.turbMs[b], 1.0);
        h.rho[b] = 1.0;
        h.sm[b] = 0.0;
        h.st[b] = 0.0;
        h.gm[b] = 0.0;
        h.gt[b] = 0.0;
        h.sb[b] = 0.0;
        h.sbl[b] = 3.0;
        h.bl[b] = 0.0;
        h.br[b] = 0.0;
        if (b >= m.bands) {
            for (int ch = 0; ch < 2; ++ch) {
                h.af[b * 2 + ch] = 0.0;
                h.as[b * 2 + ch] = 0.0;
            }
            continue;
        }
        const int g = clamp(m.part[b], 0, kParts - 1);
        const double tilt = tiltAt(sheeted ? sheetBandHz(b) : m.bandHz[b]);
        const double own = human * k.humanBands[family] * deviate(kSeed + o, n, 16 + b);
        const double fdb = l.fast[b] + tiltHit * tilt + own;
        const double f = l.fast[b] > -119.0 ? amp * dbToGain(fdb) : 0.0;
        if (sheeted) {
            // The band's two channels: the piece's place, the band's own
            // difference as this stroke's recording has it (and the stroke's
            // lean), the two brought to a mean square of one.
            h.rho[b] = dbToGain(clamp(l.ild[b], -12.0, 12.0) - lean);
            const double pl = ob.panL;
            const double pr = ob.panR * h.rho[b];
            const double even = 1.41421356237 / sqrt(max(pl * pl + pr * pr, 1e-12));
            h.bl[b] = even * pl;
            h.br[b] = even * pr;
            h.af[b * 2] = f * h.bl[b];
            h.af[b * 2 + 1] = f * h.br[b];
            h.as[b * 2] = 0.0;
            h.as[b * 2 + 1] = 0.0;
            const double body = tiltBody * tilt + own + longer;
            const double modal = l.slow[b] > -119.0 ? amp * wash * dbToGain(l.slow[b] + body) : 0.0;
            const double turb = l.turb[b] > -119.0 ? amp * wash * dbToGain(l.turb[b] + body) : 0.0;
            h.sm[b] = modal * toSheet;
            h.st[b] = turb * toSheet;
            h.gm[b] = modal * toGrain;
            h.gt[b] = turb * toGrain;
            h.sb[b] = clamp(l.beta[b], 0.0, 0.95);
            h.sbl[b] = max(l.bloomMs[b] * bloom, 0.1);
            continue;
        }
        double buzz = wash;
        double tighter = 0.0;
        if (snare && wires == 1) {
            // The wires are the slow part of a wires-on stroke: their
            // level, and tighter ones brighter.
            buzz = wireGain;
            tighter = 8.0 * (c.wireTension - 0.5) * tilt;
        }
        const double sdb = l.slow[b] + tiltBody * tilt + own + longer + tighter;
        const double s = l.slow[b] > -119.0 ? amp * buzz * dbToGain(sdb) : 0.0;
        const double fl = dbToGain(0.5 * (m.ildFast[g] + lean));
        const double sl = dbToGain(0.5 * (m.ildSlow[g] + lean));
        h.af[b * 2] = f * ob.panL * fl;
        h.af[b * 2 + 1] = f * ob.panR / fl;
        h.as[b * 2] = s * ob.panL * sl;
        h.as[b * 2 + 1] = s * ob.panR / sl;
    }
    // The later channel waits: a piece's time offset, give or take from
    // stroke to stroke. (A cymbal's two channels are apart in its sheet's
    // own turns, and nothing of it waits.)
    const double offset =
        sheeted ? 0.0 : m.offsetMs + human * m.offsetSpread * scatter(kSeed + o, n, 7);
    const int wait = roundToInt(abs(offset) * 0.001 / e.dt);
    h.wait[0] = offset < 0.0 ? wait : 0;
    h.wait[1] = offset > 0.0 ? wait : 0;
    // Each group's swell.
    int longest = 0;
    for (int g = 0; g < kParts; ++g) {
        h.swell[g * 2] = roundToInt(l.bloomFast[g] * bloom * 0.001 / e.dt);
        h.swell[g * 2 + 1] = roundToInt(l.bloomSlow[g] * bloom * 0.001 / e.dt);
        longest = max(longest, max(h.swell[g * 2], h.swell[g * 2 + 1]));
    }
    h.delivered.fill(0.0);
    h.life = max(longest + wait, idiv(max(h.pulseLength, h.pushLength), e.tick) + 1) + 1;
    // A cymbal's stroke lasts until its sheet's first frames have risen.
    if (h.bridged) h.life = max(h.life, idiv(3 * e.hop + e.size, e.tick) + 2);
    h.active = true;
    return true;
}

// Resolves an incoming MIDI key (0..127) to its mapped articulation, or -1.
// Explicit noteMap entries take precedence; when unclaimed and the primary
// articulation is still at its GM default, keys 39 (GM clap), 43 (high floor
// tom) and 48 (hi-mid tom) act as GM compatibility aliases.
int artForKey(const Controls& c, int key) {
    if (key < 0 || key > 127) return -1;
    for (int a = 0; a < kArts; ++a)
        if (c.noteMap[a] == key) return a;
    if (key == 39 && c.noteMap[aSnare1Off] == 27) return aSnare1Off;
    if (key == 43 && c.noteMap[aTomFloor] == 41) return aTomFloor;
    if (key == 48 && c.noteMap[aTomMid] == 47) return aTomMid;
    return -1;
}

// A note: hit `slot` becomes its stroke. False when the key makes none (a
// choke, or a key the kit does not have).
bool strike(Engine& e, const Kit& k, const Controls& c, int slot, int key, double velocity) {
    e.hit[slot].active = false;
    const int art = artForKey(c, key);
    if (art < 0) return false;
    const double vel = clamp(velocity * 127.0, 1.0, 127.0);
    double tone = vel;  // the velocity its tone is played at
    double trim = 0.0;  // dB
    int recipe = -1;
    double hatAt = -1.0;  // a stick on the hi-hat at this openness
    switch (art) {
        case aChokeRide:
            grab(e, kRide1, velocity);
            grab(e, kRide2, velocity);
            return false;
        case aChokeCrash:
            grab(e, kCrash1, velocity);
            grab(e, kCrash2, velocity);
            grab(e, kCrash3, velocity);
            grab(e, kSplash, velocity);
            grab(e, kBell, velocity);
            return false;
        case aChokeChina:
            grab(e, kChina1, velocity);
            grab(e, kChina2, velocity);
            return false;
        case aHatSplash:
            recipe = rHatSplash;
            pedal(e, 1.0, false);
            break;
        case aSnare1Ghost:
            recipe = c.snareWires > 0.0 ? rSnare1 : rSnare1Off;
            tone = min(vel, k.recipe[recipe].layer[0].vel);
            break;
        case aHatHalf:
            pedal(e, c.hatHalf, true);
            hatAt = c.hatHalf;
            break;
        case aSnare1Off:
            recipe = rSnare1Off;
            break;
        case aSnare2Ghost:
            recipe = c.snare2Wires > 0.0 ? rSnare2 : rSnare2Off;
            tone = min(vel, k.recipe[recipe].layer[0].vel);
            break;
        case aSnare2Off:
            recipe = rSnare2Off;
            break;
        case aRide2Bell:
            recipe = rRide2Bell;
            break;
        case aRide2Edge:
            recipe = rRide2Edge;
            break;
        case aCrash3:
            recipe = rCrash3;
            break;
        case aChina2:
            recipe = rChina2;
            break;
        case aBell:
            recipe = rBell;
            break;
        case aKickRound:
            recipe = rKickRound;
            break;
        case aKickHard:
            recipe = rKickHard;
            break;
        case aSnare1Stick:
            recipe = rSnare1Stick;
            break;
        case aSnare1:
            recipe = c.snareWires > 0.0 ? rSnare1 : rSnare1Off;
            break;
        case aSnare2:
            recipe = c.snare2Wires > 0.0 ? rSnare2 : rSnare2Off;
            break;
        case aTomFloor:
            recipe = rTomFloor;
            break;
        case aHatClosed:
            pedal(e, 0.0, false);
            hatAt = 0.0;
            break;
        case aHatChick:
            recipe = rHatChick;
            pedal(e, 0.0, false);
            break;
        case aTomLow:
            recipe = rTomLow;
            break;
        case aHatOpen:
            pedal(e, 1.0, false);
            hatAt = 1.0;
            break;
        case aTomMid:
            recipe = rTomMid;
            break;
        case aCrash1:
            recipe = rCrash1;
            break;
        case aTomHigh:
            recipe = rTomHigh;
            break;
        case aRide1:
            recipe = rRide1;
            break;
        case aChina1:
            recipe = rChina1;
            break;
        case aRide1Bell:
            recipe = rRide1Bell;
            break;
        case aHatTip:
            // A light tip on the hi-hat wherever its pedal is.
            hatAt = e.obj[kHat].open;
            trim = -6.0;
            tone = max(vel * 0.7, 1.0);
            break;
        case aSplash:
            recipe = rSplash;
            break;
        case aCowbell:
            recipe = rCowbell;
            break;
        case aCrash2:
            recipe = rCrash2;
            break;
        case aRide2:
            recipe = rRide2;
            break;
        default:
            return false;
    }
    return stroke(e, k, c, slot, recipe, hatAt, tone, vel, trim, true);
}

// The share of a swell of `length` ticks given after t of them.
double swellAt(int t, int length) {
    if (t <= 0) return 0.0;
    if (t >= length) return 1.0;
    const double x = static_cast<double>(t) / length;
    return x - sin(twoPi * x) / twoPi;
}

// A cymbal's stroke at its start: it waits for its sheet's next frame, and
// until that frame and the three after it have risen, its noise carries what
// the sheet will: each band's partials and continuum as they ring, as the
// sheet's frames would play them were they there.
void kickSheet(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    const int o = h.object;
    Sheet& sh = e.sheet[sheetOf(o)];
    const Obj& ob = e.obj[o];
    // The frame that takes it sounds from the hop after next.
    h.frame = 2 * e.hop - e.slot * e.tick;
    if (sh.kicks < kKicks) {
        Kick& kk = sh.kick[sh.kicks];
        sh.kicks += 1;
        kk.ready = false;
        kk.seed = h.seed;
        kk.dt = (h.frame + 0.5 * e.size) / e.fs;
        for (int d = 0; d < kDraws; ++d) kk.draw[d] = h.draw[d];
        for (int b = 0; b < kBands; ++b) {
            kk.slowMs[b] = h.slowMs[b];
            kk.turbMs[b] = h.turbMs[b];
            kk.rho[b] = h.rho[b];
            kk.modal[b] = h.sm[b];
            kk.turb[b] = h.st[b];
            kk.beta[b] = h.sb[b];
            kk.bloomMs[b] = h.sbl[b];
        }
    }
    const double scale = max(ob.decay * ob.decayOff, 0.05);
    const double open = ob.openTo;
    const double tight = tightOf(c, o, open);
    const double dt = e.dt;
    for (int b = 0; b < kBands; ++b) {
        const double ring = 0.001 * h.slowMs[b] * pedalLaw(k.hatSlow, o, b, open, ob.openRef);
        const double ringT = 0.001 * h.turbMs[b] * pedalLaw(k.hatTurb, o, b, open, ob.openRef);
        const double tm = clamp(ring, 0.015, 5.0) * scale / tight;
        const double tt = max(0.012, ringT) * scale / tight;
        double tb = 0.001 * h.sbl[b];
        if (abs(tm - tb) < 1e-4 * tm) tb = tm * 0.999;
        if (abs(tt - tb) < 1e-4 * tt) tb = tt * 0.999;
        h.km[b] = exp(-dt / tm);
        h.kt[b] = exp(-dt / tt);
        h.kb[b] = exp(-dt / tb);
        h.cm[b] = tm / (tm - tb);
        h.ct[b] = tt / (tt - tb);
        h.em[b] = 1.0;
        h.et[b] = 1.0;
        h.eb[b] = 1.0;
        // The bridge as the stroke lands: what of the band does not bloom.
        const double keep = 1.0 - h.sb[b];
        const double p = keep * keep * (h.sm[b] * h.sm[b] + h.st[b] * h.st[b]);
        sh.envTo[b * 2] = sqrt(sh.envTo[b * 2] * sh.envTo[b * 2] + p * h.bl[b] * h.bl[b]);
        sh.envTo[b * 2 + 1] =
            sqrt(sh.envTo[b * 2 + 1] * sh.envTo[b * 2 + 1] + p * h.br[b] * h.br[b]);
    }
}

// ... and each tick, its bridge: each band's level at the end of the tick,
// in power, by what the sheet's frames do not yet give.
void bridgeSheet(Engine& e, Hit& h) {
    Sheet& sh = e.sheet[sheetOf(h.object)];
    const int t = (h.age + 1) * e.tick - h.frame;
    if (t >= e.size) {
        h.bridged = false;
        return;
    }
    const double rise = t <= 0 ? 0.0 : e.rise[t];
    const double lack = max(0.0, 1.0 - rise * rise);
    for (int b = 0; b < kBands; ++b) {
        const double em = h.em[b] * h.km[b];
        const double et = h.et[b] * h.kt[b];
        const double eb = h.eb[b] * h.kb[b];
        h.em[b] = em;
        h.et[b] = et;
        h.eb[b] = eb;
        const double beta = h.sb[b];
        const double gm = (1.0 - beta) * em + beta * h.cm[b] * (em - eb);
        const double gt = (1.0 - beta) * et + beta * h.ct[b] * (et - eb);
        const double am = h.sm[b] * gm;
        const double at = h.st[b] * gt;
        const double p = lack * (am * am + at * at);
        sh.bridge[b * 2] += p * h.bl[b] * h.bl[b];
        sh.bridge[b * 2 + 1] += p * h.br[b] * h.br[b];
    }
}

// A cymbal's stroke into its body: every mode of the recorded strokes it
// lies between, struck at once (its rise is a counter-phasor that starts
// opposite and dies in the rise's time, so the mode is e^(-t / ring) less
// e^(-t / ring - t / rise)), at a phase of the stroke's own. The piece's
// modes are a pool: a mode goes to the place its pitch has in it (one of a
// few; a bin is a quarter of a percent wide), adding to what a stroke before
// left ringing there, or taking a free place, or the quietest.
void exciteBody(Engine& e, const Kit& k, Hit& h) {
    Obj& ob = e.obj[h.object];
    for (int s = 0; s < h.bodies; ++s) {
        const Body& body = k.body[clamp(h.body[s], 0, kBodies - 1)];
        const double amp = h.amp * h.bodyGain[s];
        for (int j = 0; j < body.modes; ++j) {
            const double hz = body.hz[j];
            if (hz <= 1.0 || hz * ob.tune >= 0.45 * e.fs || body.ms[j] <= 0.0) continue;
            const double a = amp * dbToGain(body.level[j] + h.bell);
            if (a <= kQuiet) continue;
            const int bin = floorToInt(log(hz) * 400.0);
            const int start = (hashOf(kSeed, h.object, bin) & 0xFFFFFF) % kModes;
            int v = -1;
            int free = -1;
            int quiet = start;
            double least = 1e30;
            for (int q = 0; q < kProbes; ++q) {
                const int i = (start + q) % kModes;
                if (ob.modeLive[i] == 0) {
                    if (free < 0) free = i;
                    continue;
                }
                if (ob.voiceBin[i] == bin) {
                    v = i;
                    break;
                }
                const double own = ob.zr[i] * ob.zr[i] + ob.zi[i] * ob.zi[i];
                if (own < least) {
                    least = own;
                    quiet = i;
                }
            }
            const double rate = 1000.0 / max(body.ms[j], 0.01);
            const double rise = 1000.0 / max(body.riseMs[j], 0.05);
            const double sl = cos(body.side[j]);
            const double sc = sin(body.side[j]) * cos(body.turn[j]);
            const double ss = sin(body.side[j]) * sin(body.turn[j]);
            if (v < 0) {
                v = free >= 0 ? free : quiet;
                ob.zr[v] = 0.0;
                ob.zi[v] = 0.0;
                ob.rzr[v] = 0.0;
                ob.rzi[v] = 0.0;
                ob.voiceBin[v] = bin;
                ob.voiceHz[v] = hz;
                ob.rate[v] = rate;
                ob.rise[v] = rise;
                ob.sl[v] = sl;
                ob.sc[v] = sc;
                ob.ss[v] = ss;
                const double w = twoPi * hz * ob.tune / e.fs;
                ob.angle[v] = w;
                ob.br[v] = cos(w);
                ob.bi[v] = sin(w);
                ob.modeOn[v] = 1;
            } else {
                // It rings on as its strokes do, each by its power.
                const double own = ob.zr[v] * ob.zr[v] + ob.zi[v] * ob.zi[v];
                const double t = a * a / (own + a * a);
                ob.rate[v] = lerp(ob.rate[v], rate, t);
                ob.rise[v] = lerp(ob.rise[v], rise, t);
                ob.sl[v] = lerp(ob.sl[v], sl, t);
                ob.sc[v] = lerp(ob.sc[v], sc, t);
                ob.ss[v] = lerp(ob.ss[v], ss, t);
            }
            ob.gl[v] = ob.panL * ob.sl[v];
            ob.gr[v] = ob.panR * ob.sc[v];
            ob.gq[v] = ob.panR * ob.ss[v];
            const int at = hashOf(h.seed, bin, 131) & (kSine - 1);
            const double ui = a * e.sine[at];
            const double ur = a * e.sine[(at + kSine / 4) & (kSine - 1)];
            ob.zr[v] += ur;
            ob.zi[v] += ui;
            ob.rzr[v] -= ur;
            ob.rzi[v] -= ui;
            ob.modeLive[v] = 1;
            ob.riseLive[v] = 1;
        }
    }
}

// The next share of a cymbal's stroke into its bands' noise: its fast attack
// and its grain, each group's through its swell (none: all at once, there
// from the stroke's first sample). What a swell delivers is power, so that
// strokes add as different sounds do: two of them are 3 dB more noise, not
// 6, or a ride played in eighths grows a sheen that no ride has. At the
// stroke's start each band takes on its ring and its share between the
// channels, as its strokes bring them: the mean, each by its power.
void deliverNoise(Engine& e, const Kit& k, Hit& h) {
    const Model& m = k.model[h.object];
    Sheet& sh = e.sheet[sheetOf(h.object)];
    const bool first = h.age == 0;
    const bool grainy = h.mix < 1.0;
    Array<double, kParts * 2> share;
    bool any = first;
    for (int q = 0; q < kParts * 2; ++q) {
        const double total = swellAt(h.age + 1, h.swell[q]);
        share[q] = total * total - h.delivered[q];
        h.delivered[q] = total * total;
        if (share[q] > 0.0) any = true;
    }
    if (!any) return;
    for (int b = 0; b < kBands; ++b) {
        if (sh.bandOn[b] == 0) continue;
        const int g = clamp(m.part[b], 0, kParts - 1);
        const int il = b * 2;
        const int ir = b * 2 + 1;
        const double mine = h.af[il] * h.af[il] + h.af[ir] * h.af[ir];
        const double fresh = share[g * 2];
        if (mine > 0.0 && (first || fresh > 0.0)) {
            if (first) {
                const double had = sh.fast[il] * sh.fast[il] + sh.fast[ir] * sh.fast[ir];
                const double w = mine / (had + mine);
                sh.fastMs[b] = lerp(sh.fastMs[b], h.fastMs[b], w);
                sh.sharedFast[b] = lerp(sh.sharedFast[b], h.common[g] * (1.0 - h.mix), w);
            }
            sh.fast[il] = sqrt(sh.fast[il] * sh.fast[il] + h.af[il] * h.af[il] * fresh);
            sh.fast[ir] = sqrt(sh.fast[ir] * sh.fast[ir] + h.af[ir] * h.af[ir] * fresh);
            if (first) {
                // It is there from the stroke's first sample.
                sh.envTo[il] = sqrt(sh.envTo[il] * sh.envTo[il] + h.af[il] * h.af[il] * fresh);
                sh.envTo[ir] = sqrt(sh.envTo[ir] * sh.envTo[ir] + h.af[ir] * h.af[ir] * fresh);
            }
        }
        if (first && h.click > 0.0 && mine > 0.0 && b >= kClickFrom) {
            // The click: over the attack at the stroke's first sample, and
            // nothing the band keeps, so the tick's ramp takes it away.
            const double over = h.click * h.click;
            sh.envTo[il] = sqrt(sh.envTo[il] * sh.envTo[il] + h.af[il] * h.af[il] * over);
            sh.envTo[ir] = sqrt(sh.envTo[ir] * sh.envTo[ir] + h.af[ir] * h.af[ir] * over);
        }
        if (!grainy) continue;
        const double whole = h.gm[b] * h.gm[b] + h.gt[b] * h.gt[b];
        if (whole <= 0.0) continue;
        if (first) {
            const double had = sh.grainS[b] * sh.grainS[b] + sh.grainY[b] * sh.grainY[b] +
                               sh.grainT[b] * sh.grainT[b] + sh.grainU[b] * sh.grainU[b];
            const double w = whole / (had + whole);
            sh.grainMs[b] = lerp(sh.grainMs[b], h.slowMs[b], w);
            sh.grainTurbMs[b] = lerp(sh.grainTurbMs[b], h.turbMs[b], w);
            sh.grainRho[b] = lerp(sh.grainRho[b], h.rho[b], w);
            sh.sharedGrain[b] = lerp(sh.sharedGrain[b], h.common[g], w);
            sh.grainBloomMs[b] = h.sbl[b];
            // Its swells may bring so little at first that the band lies
            // under what counts as rest: it is not at rest until they are
            // through, or the rest of the stroke would find no grain there.
            sh.grainy[b] = max(sh.grainy[b], 1 + max(h.swell[g * 2], h.swell[g * 2 + 1]));
        }
        const double given = share[g * 2 + 1];
        if (given <= 0.0) continue;
        const double beta = h.sb[b];
        const double keep = 1.0 - beta;
        const double pm = h.gm[b] * h.gm[b] * given;
        const double pt = h.gt[b] * h.gt[b] * given;
        sh.grainS[b] = sqrt(sh.grainS[b] * sh.grainS[b] + keep * keep * pm);
        sh.grainY[b] = sqrt(sh.grainY[b] * sh.grainY[b] + beta * beta * pm);
        sh.grainT[b] = sqrt(sh.grainT[b] * sh.grainT[b] + keep * keep * pt);
        sh.grainU[b] = sqrt(sh.grainU[b] * sh.grainU[b] + beta * beta * pt);
        if (first) {
            const double p = keep * keep * (pm + pt);
            sh.envTo[il] = sqrt(sh.envTo[il] * sh.envTo[il] + p * h.bl[b] * h.bl[b]);
            sh.envTo[ir] = sqrt(sh.envTo[ir] * sh.envTo[ir] + p * h.br[b] * h.br[b]);
        }
    }
}

// A cymbal's stroke: its noise (its fast attack and its grain, through their
// swells), and at its start its sheet's kick, unless it is all grain, and
// its body; then its bridge, a tick at a time, until its sheet's frames have
// risen.
void tickCymbalHit(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    Obj& ob = e.obj[h.object];
    const bool first = h.age == 0;
    if (first) {
        ob.pitchOff = h.pitchOff;
        ob.decayOff = h.decayOff;
        ob.chokeTo = 0.0;  // a new stroke lifts the hand
        if (h.object == kHat) rebaseHat(e, k, h.openAt);
    }
    deliverNoise(e, k, h);
    if (first) {
        if (h.mix > 0.0) kickSheet(e, k, c, h);
        exciteBody(e, k, h);
        ob.dirty = true;
    }
    if (h.bridged) bridgeSheet(e, h);
    h.age += 1;
    if (h.age >= h.life) h.active = false;
}

// A stroke's next tick into its piece: the contact into the modes, the next
// share of each band's energy, and at its start what it does to the piece
// and to the other drums.
void tickHit(Engine& e, const Kit& k, const Controls& c, Hit& h) {
    Obj& ob = e.obj[h.object];
    const Model& m = k.model[h.object];
    ob.held = true;
    if (h.sheeted) {
        tickCymbalHit(e, k, c, h);
        return;
    }
    if (h.age == 0) {
        ob.bend = max(ob.bend, h.bend);
        ob.bendKeep = h.bendKeep;
        ob.pitchOff = h.pitchOff;
        ob.decayOff = h.decayOff;
        ob.damp = max(ob.damp, h.damp);
        ob.dampKeep = h.dampKeep;
        ob.lid = 1.0;
        if (h.wires >= 0) ob.wiresTo = h.wires;
        ob.chokeTo = 0.0;  // a new stroke lifts the hand
        if (h.drum && c.sympathetic > 0.0) {
            // The other drums answer: their lowest modes, and the snares' wires.
            for (int d = 0; d < kDrums; ++d) {
                if (d == h.object) continue;
                const double g = h.amp * c.sympathetic * dbToGain(k.symDb[h.object * kDrums + d]);
                if (g < kQuiet) continue;  // too little to wake it
                Obj& other = e.obj[d];
                other.symr[0] += g;
                other.symr[1] += 0.5 * g;
                other.held = true;
            }
            for (int s = 0; s < 2; ++s) {
                if (h.object == kSnare1 + s) continue;
                const double wire = s == 0 ? c.snareWires : c.snare2Wires;
                const double g =
                    h.amp * c.sympathetic * wire * dbToGain(k.wireSymDb[h.object * 2 + s]);
                if (g < kQuiet) continue;  // too little to wake it
                Obj& sn = e.obj[kSnare1 + s];
                for (int b = 0; b < kBands; ++b) {
                    const double a = g * e.wireShape[s * kBands + b];
                    sn.slow[b * 2] += a;
                    sn.slow[b * 2 + 1] += a;
                }
                sn.held = true;
            }
        }
    }
    // The contact.
    if (h.pulseAt < h.pulseLength) {
        const int n = min(e.tick, h.pulseLength - h.pulseAt);
        const double norm = 1.0 / h.pulseLength;
        int at = 0;
        for (double& p : e.pulse) {
            if (at >= n) break;
            p = (1.0 - h.pc) * norm;
            const double pc = h.pc * h.pcStep - h.ps * h.psStep;
            h.ps = h.ps * h.pcStep + h.pc * h.psStep;
            h.pc = pc;
            ++at;
        }
        for (int j = 0; j < m.modes; ++j) {
            const double gr = h.mr[j];
            const double gi = h.mi[j];
            if (gr == 0.0 && gi == 0.0) continue;
            const int base = j * ob.exStride;
            for (int i = 0; i < n; ++i) {
                const double p = e.pulse[i];
                ob.exRe[base + i] += gr * p;
                ob.exIm[base + i] += gi * p;
            }
        }
        h.pulseAt += n;
        ob.excited = true;
    }
    // The push.
    if (h.push != 0.0 && h.pushAt < h.pushLength) {
        const int n = min(e.tick, h.pushLength - h.pushAt);
        int at = 0;
        for (double& p : ob.push) {
            if (at >= n) break;
            p += h.push * (1.0 - h.tc) * h.ts;
            const double tc = h.tc * h.tcStep - h.ts * h.tsStep;
            h.ts = h.ts * h.tcStep + h.tc * h.tsStep;
            h.tc = tc;
            ++at;
        }
        h.pushAt += n;
        ob.excited = true;
    }
    // The bands' next share, each channel in its time.
    Array<double, kParts * 4> share;
    for (int ch = 0; ch < 2; ++ch) {
        const int t = h.age - h.wait[ch] + 1;
        for (int q = 0; q < kParts * 2; ++q) {
            const int i = ch * kParts * 2 + q;
            const double total = t <= 0 ? 0.0 : swellAt(t, h.swell[q]);
            share[i] = total - h.delivered[i];
            h.delivered[i] = total;
        }
    }
    for (int b = 0; b < m.bands; ++b) {
        const int g = clamp(m.part[b], 0, kParts - 1);
        for (int ch = 0; ch < 2; ++ch) {
            const int i = b * 2 + ch;
            ob.fast[i] += h.af[i] * share[ch * kParts * 2 + g * 2];
            ob.slow[i] += h.as[i] * share[ch * kParts * 2 + g * 2 + 1];
        }
    }
    h.age += 1;
    if (h.age >= h.life) h.active = false;
}

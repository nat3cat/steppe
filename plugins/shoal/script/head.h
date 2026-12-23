// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Head {
    SampleRegion region;
    SamplePair y;
    Filter left, right;
    Ramp pitch, gainL, gainR;
    double at = 0.0, detune = 0.0, level = 0.0, attack = 0.0, up = 0.0, decay = 1.0, sustain = 1.0;
    double down = 0.0, gate = 1.0, lastL = 0.0, lastR = 0.0;
    int voice = -1, slot = 0, bus = 0, cut = 0, delay = 0, clock = 0, order = 0, revision = -1;
    bool shot = false, first = true;

    void trigger(const Zone& z, const AudioFile& file, double sr) {
        const int frames = file.frames();
        region.trim(z.first(frames), z.past(frames), z.reverse.on());
        if (z.mode.index() >= 2)
            region.repeat(z.mode.index() - 1, z.a(frames), z.b(frames), z.splice * .001 * sr);
        shot = z.mode.index() == 0;
        revision = file.revision();
        bus = z.bus.index();
        cut = z.cut.index();
        at = 0.0;
        gate = 1.0;
        down = 0.0;
        delay = roundToInt(z.offset * .001 * sr);
        attack = z.attack <= 0.0 ? 1.0 : 0.0;
        up = 1.0 / max(1.0, z.attack * .001 * sr);
        decay = z.decay <= 0.0 ? 1.0 : exp(-6.907755278982137 / (.001 * sr * z.decay));
        sustain = 1.0;
        clock = 0;
        first = true;
        lastL = 0.0;
        lastR = 0.0;
    }
    void release(double ms, double sr) {
        // If a choke catches a releasing note it can only shorten the tail.
        down = max(down, 1.0 / max(1.0, .001 * sr * ms));
        // A later strike can arrive at the same sample, or while
        // alignment delay is pending. There is then no tail to fade.
        if (first || delay > 0) gate = 0.0;
    }
    bool next(const AudioFile& file) {
        if (delay > 0) {
            --delay;
            return true;
        }
        const double step = pitch.next();
        y.read(file, region, at, step);
        const double env = gate * gate * sustain * attack;
        lastL = left.process(y.l) * gainL.next() * env;
        lastR = right.process(y.r) * gainR.next() * env;
        at = region.fold(at + step);
        attack = min(1.0, attack + up);
        sustain *= decay;
        gate -= down;
        clock = (clock + 1) % kStep;
        return (region.mode != 0 || at < region.count) && gate > 0.0;
    }
};

struct StereoBus {
    double l = 0.0, r = 0.0, restL = 0.0, restR = 0.0;
    void finish(const Head& h) {
        restL += h.lastL;
        restR += h.lastR;
    }
    void start(double damping) {
        l = restL;
        r = restR;
        restL *= damping;
        restR *= damping;
    }
};

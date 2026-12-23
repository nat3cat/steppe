// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Ten-millisecond slices retain actual frame counts. At 11025 Hz
// three contain 110 frames for every one that contains 111.
struct Slice {
    double k = 0.0, ll = 0.0, lr = 0.0, rr = 0.0, dl = 0.0, dr = 0.0, frames = 0.0;
    void clear() {
        k = 0.0;
        ll = 0.0;
        lr = 0.0;
        rr = 0.0;
        dl = 0.0;
        dr = 0.0;
        frames = 0.0;
    }
    void take(double l, double r, double energy) {
        ll += l * l;
        rr += r * r;
        lr += l * r;
        dl += l;
        dr += r;
        k += energy;
        frames += 1.0;
    }
    void add(const Slice& b, double direction) {
        k += direction * b.k;
        ll += direction * b.ll;
        rr += direction * b.rr;
        lr += direction * b.lr;
        dl += direction * b.dl;
        dr += direction * b.dr;
        frames += direction * b.frames;
    }
    double mean() const { return max(0.0, k / max(1.0, frames)); }
};

struct Recent {
    Array<Slice, 300> ring;
    Slice value, fresh;
    int pos = 0, used = 0, limit = 0;
    void clear(int n) {
        pos = 0;
        used = 0;
        limit = n;
        value.clear();
        fresh.clear();
    }
    void push(const Slice& cell) {
        if (used == limit)
            value.add(ring[pos], -1.0);
        else
            ++used;
        ring[pos] = cell;
        fresh.add(cell, 1.0);
        value.add(cell, 1.0);
        ++pos;
        // Replace the rolling sum each lap without an unbounded sum
        // of roundoff errors or a separate trip around the ring.
        if (pos == limit) {
            pos = 0;
            value = fresh;
            fresh.clear();
        }
    }
};

struct Stereo {
    double rho = 0.0, side = 0.0, pan = 0.0, loss = 0.0, offset = -120.0, crest = 0.0;
    void measure(const Slice& recent, double peak) {
        const double ll = max(0.0, recent.ll), rr = max(0.0, recent.rr);
        const double all = ll + rr;
        const double n = max(1.0, recent.frames);
        const double cross = sqrt(ll * rr);
        rho = cross > 1e-15 * n ? clamp(recent.lr / cross, -1.0, 1.0) : 0.0;
        side = all > 1e-15 * n ? clamp(.5 - recent.lr / all, 0.0, 1.0) : 0.0;
        pan = all > 1e-15 * n ? (rr - ll) / all : 0.0;
        loss = 10.0 * log10(max(1e-12, 1.0 - side));
        crest = all > 1e-15 * n ? max(0.0, gainToDb(peak * sqrt(2.0 * n / all))) : 0.0;
        offset = gainToDb(max(abs(recent.dl), abs(recent.dr)) / n);
    }
};

struct Record {
    KWeighting left, right;
    TruePeak scanL, scanR;
    Distribution blocks, longs;
    Slice instant;
    Recent current, shortTerm;
    Stereo field;
    Array<double, 40> peaks;
    double high = 0.0, peak = 0.0, quick = 0.0, sliceTop = 0.0, within = 0.0;
    double momentary = -120.0, three = -120.0, total = -120.0, range = 0.0, gate = -70.0;
    double time = 0.0;
    int phase = 0;

    void clear() {
        left.clear();
        right.clear();
        scanL.clear();
        scanR.clear();
        blocks.clear();
        longs.clear();
        instant.clear();
        current.clear(40);
        shortTerm.clear(300);
        peaks.fill(0.0);
        high = 0.0;
        peak = 0.0;
        quick = 0.0;
        sliceTop = 0.0;
        within = 0.0;
        field.measure(instant, 0.0);
        momentary = -120.0;
        three = -120.0;
        total = -120.0;
        range = 0.0;
        gate = -70.0;
        time = 0.0;
        phase = 0;
    }
    void prepare(double rate) {
        left.design(rate);
        right.design(rate);
        clear();
    }
    void frame(double l, double r, bool pair, bool isp, const Array<Array<double, 4>, 48>& fir) {
        const double u = left.process(l);
        const double v = pair ? right.process(r) : 0.0;
        instant.take(l, r, u * u + v * v);
        const double raw = max(abs(l), abs(r));
        high = max(high, raw);
        double top = raw;
        if (isp) {
            top = max(top, scanL.push(l, fir));
            if (pair) top = max(top, scanR.push(r, fir));
        }
        peak = max(peak, top);
        sliceTop = max(sliceTop, top);
        within = max(within, top);
    }
    void closeSlice() {
        time += instant.frames;
        peaks[current.pos] = sliceTop;
        current.push(instant);
        shortTerm.push(instant);
        quick = 0.0;
        for (int j = 0; j < 40; ++j) quick = max(quick, peaks[j]);
        sliceTop = 0.0;
        field.measure(current.value, quick);
        momentary = lufs(current.value.mean());
        three = lufs(shortTerm.value.mean());
        ++phase;
        if (phase % 10 == 0 && current.used == 40) {
            blocks.add(momentary, current.value.mean());
            total = blocks.integrated();
            gate = blocks.level(10.0);
        }
        if (phase == 10) {
            phase = 0;
            if (shortTerm.used == 300) {
                longs.add(three, shortTerm.value.mean());
                range = longs.spread();
            }
        }
        instant.clear();
    }
};

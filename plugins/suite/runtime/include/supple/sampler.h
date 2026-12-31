// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A sampler voice, filter and hit detection for scripts that play recordings.
// Included inside the script namespace, once per script.

constexpr int kTick = 16;    // frames between a voice's control updates
constexpr int kHops = 4096;  // the most hops a search for hits looks at
// Loops and filters, by their choices' indices.
constexpr int kLoopOff = 0;
constexpr int kForward = 1;
constexpr int kPingPong = 2;
constexpr int kOff = 0;
constexpr int kLadder = 1;
constexpr int kSvf = 2;

// --- small pieces ------------------------------------------------------------------------

double wrap01(double x) { return x - floor(x); }

double fastTanh(double x) {
    if (x > 4.97) return 1.0;
    if (x < -4.97) return -1.0;
    const double x2 = x * x;
    return x * (27.0 + x2) / (27.0 + 9.0 * x2);
}

double rise(double x, double c) {
    const double k = 1.0 + c * 8.0;
    return (1.0 - exp(-k * x)) / (1.0 - exp(-k));
}
double fall(double x, double c) { return 1.0 - rise(1.0 - x, c); }

// A value from -1 to 1 for each whole number n and seed, the same everywhere:
// a random LFO's for its cycle n.
double scatter(int n, int seed) {
    int h = n * 374761393 + seed * 668265263;
    h = (h ^ (h >> 13)) * 1274126177;
    h = h ^ (h >> 16);
    return (h & 0xFFFFFF) / 8388608.0 - 1.0;
}

// An LFO's wave at phase t (0..1) of cycle n: sine, triangle, saw up, saw
// down, square, random (a new value each cycle) and drift (gliding from one
// to the next).
double lfoWave(int shape, double t, int n, int seed) {
    if (shape == 0) return sin(twoPi * t);
    if (shape == 1) return t < 0.25 ? 4.0 * t : t < 0.75 ? 2.0 - 4.0 * t : 4.0 * t - 4.0;
    if (shape == 2) return 2.0 * t - 1.0;
    if (shape == 3) return 1.0 - 2.0 * t;
    if (shape == 4) return t < 0.5 ? 1.0 : -1.0;
    if (shape == 5) return scatter(n, seed);
    const double e = t * t * (3.0 - 2.0 * t);
    return lerp(scatter(n, seed), scatter(n + 1, seed), e);
}

// A synced LFO's cycle in quarter notes, by its division's index.
double divisionBeats(int d) {
    if (d == 0) return 0.125;
    if (d == 1) return 0.25;
    if (d == 2) return 1.0 / 3.0;
    if (d == 3) return 0.5;
    if (d == 4) return 0.75;
    if (d == 5) return 2.0 / 3.0;
    if (d == 6) return 1.0;
    if (d == 7) return 1.5;
    if (d == 8) return 2.0;
    if (d == 9) return 4.0;
    if (d == 10) return 8.0;
    return 16.0;
}

int clampInt(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

// --- the voice ---------------------------------------------------------------------------
//
// What plays a sound, given numbers and the file: the envelope, the filter,
// where a note reads its file and what it hears there. None of it reads a
// parameter.

// Attack, decay, sustain, release, each segment exactly as long as its time:
// the attack straight, the decay and release exponential. It starts from
// wherever it is, so retriggering never clicks.
struct Env {
    int stage = 0;  // 0 idle, 1 attack, 2 decay, 3 sustain, 4 release
    double level = 0.0;
    double start = 0.0;
    double x = 0.0;

    void gate() {
        start = level;
        stage = 1;
        x = 0.0;
    }
    void release() {
        if (stage == 0 || stage == 4) return;
        start = level;
        stage = 4;
        x = 0.0;
    }
    void kill() {
        stage = 0;
        level = 0.0;
        start = 0.0;
        x = 0.0;
    }
    // On by dt samples, times in samples; the level at the end.
    double advance(double dt, double a, double d, double s, double r) {
        int guard = 0;
        while (dt > 0.0 && guard < 6) {
            ++guard;
            if (stage == 0) {
                level = 0.0;
                return level;
            }
            if (stage == 3) {
                level = s;
                return level;
            }
            const double length = stage == 1 ? a : stage == 2 ? d : r;
            if (length <= 0.5) {
                x = 1.0;
            } else {
                const double left = (1.0 - x) * length;
                if (dt < left) {
                    x += dt / length;
                    dt = 0.0;
                } else {
                    dt -= left;
                    x = 1.0;
                }
            }
            if (stage == 1)
                level = start + (1.0 - start) * x;
            else if (stage == 2)
                level = 1.0 + (s - 1.0) * fall(x, 0.5);
            else
                level = start * (1.0 - fall(x, 0.5));
            if (x >= 1.0) {
                x = 0.0;
                stage = stage == 1 ? 2 : stage == 2 ? 3 : 0;
                if (stage == 2) start = 1.0;
                if (stage == 0) level = 0.0;
            }
        }
        return level;
    }
};

// One channel of the filter: the ladder's four stages and the state-variable
// filter's two, so switching type never reads the other's.
struct Filter {
    Array<double, 4> stage;
    double ic1 = 0.0;
    double ic2 = 0.0;

    void clear() {
        stage.fill(0.0);
        ic1 = 0.0;
        ic2 = 0.0;
    }
    void follow(const Filter& o) {
        stage = o.stage;
        ic1 = o.ic1;
        ic2 = o.ic2;
    }

    // A transistor ladder: four one-poles with their feedback solved at once,
    // the input saturating. g the integrators' gain, k 0..4, drive a gain.
    double ladder(double x, double g, double k, double drive, bool steep) {
        const double G = g / (1.0 + g);
        const double B = 1.0 / (1.0 + g);
        const double S =
            G * G * G * B * stage[0] + G * G * B * stage[1] + G * B * stage[2] + B * stage[3];
        const double G4 = G * G * G * G;
        const double y4 = (G4 * x * drive + S) / (1.0 + k * G4);
        double u = fastTanh(x * drive - k * y4);
        double half = 0.0;
        for (int i = 0; i < 4; ++i) {
            const double v = (u - stage[i]) * G;
            const double y = v + stage[i];
            stage[i] = y + v;
            u = y;
            if (i == 1) half = y;
        }
        return (steep ? u : half) * (1.0 + 0.5 * k) / max(1.0, drive * 0.5 + 0.5);
    }

    // A state-variable filter (trapezoidal), k = 1/Q. Mode: low, band, high
    // pass, notch.
    double svf(double x, double g, double k, int mode) {
        const double a1 = 1.0 / (1.0 + g * (g + k));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double v3 = x - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        if (mode == 0) return v2;
        if (mode == 1) return v1;
        const double high = x - k * v1 - v2;
        if (mode == 2) return high;
        return v2 + high;
    }
};

// Where a note reads: its span of the file, [a, b), played forward or
// reversed, and the loop inside it, all in "play" frames counted from where
// it starts (0 to b - a, whichever way it reads).
struct Span {
    int a = 0;
    int b = 0;
    bool reversed = false;
    int loop = kLoopOff;
    double l0 = 0.0;  // the loop, in play frames
    double l1 = 0.0;
    double fade = 0.0;  // the forward loop's crossfade, in play frames

    int length() const { return b - a; }
    // File frame of play frame q.
    double frame(double q) const { return reversed ? b - 1 - q : a + q; }
    // The loop [ls, le) of the file in play frames, its crossfade `xf`
    // frames at most: half the loop, and no more than the sound before it.
    void loopOn(int mode, int ls, int le, double xf) {
        loop = mode;
        const int lo = clampInt(ls, a, b), hi = clampInt(le, a, b);
        l0 = reversed ? b - hi : lo - a;
        l1 = reversed ? b - lo : hi - a;
        if (l1 - l0 < 2.0) loop = kLoopOff;
        fade = mode == kForward ? min(xf, min((l1 - l0) * 0.5, l0)) : 0.0;
    }
};

// Channel c of the file at play frame q of span s.
double readAt(const AudioFile& f, const Span& s, int c, double q) { return f.read(c, s.frame(q)); }

// What a note hears at play frame q: the file, and across the last `fade`
// frames before a forward loop's end, the same distance before its start
// faded in, so the loop's seam is not heard.
double hear(const AudioFile& f, const Span& s, int c, double q, bool looping) {
    const double x = readAt(f, s, c, q);
    if (!looping || s.loop != kForward || s.fade < 1.0 || q < s.l1 - s.fade || q >= s.l1) return x;
    const double t = (q - (s.l1 - s.fade)) / s.fade;
    return x * (1.0 - t) + readAt(f, s, c, q - (s.l1 - s.l0)) * t;
}

// The nearest rising zero crossing to `at` on channel 0 within `reach`
// frames each way, or `at` when there is none.
int zeroNear(const AudioFile& f, int at, int reach) {
    for (int d = 0; d <= reach; ++d) {
        if (f.sample(0, at + d - 1) < 0.0 && f.sample(0, at + d) >= 0.0) return at + d;
        if (d > 0 && f.sample(0, at - d - 1) < 0.0 && f.sample(0, at - d) >= 0.0) return at - d;
    }
    return at;
}

// The rising zero crossing at or before `at`, within `reach` frames, or
// `at` itself.
int zeroBefore(const AudioFile& f, int at, int reach) {
    for (int d = 0; d <= reach; ++d)
        if (f.sample(0, at - d - 1) < 0.0 && f.sample(0, at - d) >= 0.0) return at - d;
    return at;
}

// The loudest of the file's channels over [from, to).
double peakOf(const AudioFile& f, int from, int to) {
    double most = 0.0;
    for (int c = 0; c < min(f.channels(), 2); ++c) most = max(most, f.peak(c, from, to));
    return most;
}
double rmsOf(const AudioFile& f, int from, int to) {
    double most = 0.0;
    for (int c = 0; c < min(f.channels(), 2); ++c) most = max(most, f.rms(c, from, to));
    return most;
}

// Where the hits are in [from, to): each place the level jumps well above
// what came just before, `sensitivity` (0..1) setting how far and how loud;
// at most `most`, the first at `from`, at least 50 ms apart. A hit starts at
// the rising zero crossing just before its first loud sample.
int findHits(const AudioFile& f, int from, int to, double sensitivity, double rate,
             Array<int, 65>& at, Array<double, 4096>& level, int most) {
    at[0] = from;
    int count = 1;
    const int length = to - from;
    if (length < 512) return count;
    const int hop = max(256, (length + kHops - 1) / kHops);
    const int hops = min(kHops, idiv(length, hop));
    double loudest = 0.0;
    for (int h = 0; h < hops; ++h) {
        level[h] = rmsOf(f, from + h * hop, from + (h + 1) * hop);
        loudest = max(loudest, level[h]);
    }
    if (loudest <= 0.0) return count;
    const double quiet = loudest * dbToGain(-(12.0 + 36.0 * sensitivity));
    const double jump = 3.0 - 2.4 * sensitivity;
    const int gap = max(1, ceilToInt(0.05 * rate / hop));
    int last = 0;
    for (int h = 1; h < hops && count < most; ++h) {
        // Against the level a little before: a hit rising over two hops still counts.
        const double before = max(h >= 2 ? level[h - 2] : 0.0, h >= 3 ? level[h - 3] : 0.0);
        if (level[h] < quiet || level[h] < jump * before + loudest * 0.002 || h - last < gap)
            continue;
        // Its first loud sample, found by halving with peak(): the start of
        // the hop before, to the end of this one.
        const int lo0 = from + (h - 1) * hop, hi0 = from + (h + 1) * hop;
        const double loud = 0.3 * peakOf(f, from + h * hop, hi0);
        int lo = lo0, hi = hi0;
        for (int k = 0; k < 20 && hi - lo > 1; ++k) {
            const int mid = (lo + hi) / 2;
            if (peakOf(f, lo0, mid) > loud)
                hi = mid;
            else
                lo = mid;
        }
        const int start = max(from + 1, zeroBefore(f, hi, ceilToInt(0.002 * rate)));
        if (start - at[count - 1] < 0.05 * rate) continue;
        at[count] = start;
        ++count;
        last = h;
    }
    return count;
}

// A voice: where it is in its span, how fast it goes, and what shapes it.
struct Voice {
    Span span;
    double q = 0.0;       // the play frame
    double dir = 1.0;     // ping-pong's way
    double step = 0.0;    // play frames per (oversampled) sample, gliding
    double stepTo = 0.0;  // ... toward this
    double stepStep = 0.0;
    bool looping = false;  // in its loop (no longer, once Play On lets it go)
    bool gated = true;     // the key's release releases it
    bool narrow = true;    // the file is mono: one channel filtered and copied
    int slice = -1;

    Array<Filter, 2> filter;
    double g = 0.0, gStep = 0.0, k = 0.0, kStep = 0.0, drive = 1.0;

    Env amp;
    Env mod;
    // The LFOs a note has of its own: phase (in cycles), whole cycles, and a
    // seed for random; and how long the note has played, for their delay.
    Array<double, 2> lfoPhase;
    Array<int, 2> lfoCycle;
    int lfoSeed = 0;
    double age = 0.0;

    double ampL = 0.0, ampLStep = 0.0, ampR = 0.0, ampRStep = 0.0;
    double ampPanAt = 2.0, ampCos = 0.0, ampSin = 0.0;
    double velocity = 0.0;
    bool sounding = false;
    bool fresh = false;
    bool done = false;
    bool ending = false;  // the amp's last target was silence
    int tickLeft = 0;
    double lastL = 0.0, lastR = 0.0;
};

// Voice s on by `frames` frames from frame `from` of the block, all within
// one control tick: its file read where it is (wrapping in its loop),
// faded over a region's last `endFade` frames, filtered (`type` kOff,
// kLadder or kSvf; `steep` the ladder's 24 dB; `mode` the state-variable
// filter's) and through its amp, `factor` samples a frame, added into
// mixL and mixR from `base`. It stops, done, once it runs past its span.
void render(Voice& s, const AudioFile& f, int from, int frames, int factor, double endFade,
            int type, bool steep, int mode, Buffer<double>& mixL, Buffer<double>& mixR, int base) {
    const double length = s.span.length();
    for (int i = from; i < from + frames; ++i) {
        for (int k = 0; k < factor; ++k) {
            // Past the end, or its loop.
            if (s.looping && s.span.loop == kForward && s.q >= s.span.l1) {
                s.q -= s.span.l1 - s.span.l0;
            } else if (s.looping && s.span.loop == kPingPong) {
                if (s.dir > 0.0 && s.q >= s.span.l1) {
                    s.q = 2.0 * s.span.l1 - s.q;
                    s.dir = -1.0;
                } else if (s.dir < 0.0 && s.q < s.span.l0) {
                    s.q = 2.0 * s.span.l0 - s.q;
                    s.dir = 1.0;
                }
            }
            if (s.q >= length || s.q < 0.0) {
                s.done = true;
                return;
            }
            double l = hear(f, s.span, 0, s.q, s.looping);
            double r = s.narrow ? l : hear(f, s.span, 1, s.q, s.looping);
            if (!s.looping) {
                const double left = (length - s.q) / endFade;
                if (left < 1.0) {
                    l *= left;
                    r *= left;
                }
            }
            if (type != kOff) {
                if (type == kLadder) {
                    l = s.filter[0].ladder(l, s.g, s.k, s.drive, steep);
                    if (!s.narrow) r = s.filter[1].ladder(r, s.g, s.k, s.drive, steep);
                } else {
                    l = s.filter[0].svf(l * s.drive, s.g, s.k, mode);
                    if (!s.narrow) r = s.filter[1].svf(r * s.drive, s.g, s.k, mode);
                }
                if (s.narrow) r = l;
                s.g += s.gStep;
                s.k += s.kStep;
            }
            s.ampL += s.ampLStep;
            s.ampR += s.ampRStep;
            l *= s.ampL;
            r *= s.ampR;
            s.lastL = l;
            s.lastR = r;
            const int at = base + i * factor + k;
            mixL[at] += l;
            mixR[at] += r;
            s.q += s.step * s.dir;
            s.step += s.stepStep;
        }
    }
}

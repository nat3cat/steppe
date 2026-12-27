// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Grain left, right, auxL, auxR;
Array<Line, kMaxBin + 1> bins;
Bands bands, ratios;
Voice voice;
Listen monitor;

int n = 0, hop = 0, mask = 0, cursor = 0, phase = 0, stride = 1, start = 0, last = 0;
int action = 0, channel = 0;
bool first = true, pair = false, connected = false;
double spacing = 0.0, scale = 0.0, dt = 0.0, rise = 0.0, decay = 0.0, remember = 0.0;
double cutoff = 0.0, goal = 0.0, high = 0.0, shape = 0.0, guard = 0.0, tolerance = 0.0;
double level = 0.0, peak = 0.0, removed = 0.0, relative = 0.0, noiseScale = 0.0;
double smoothNoise = 0.0, minimum = 0.0, caution = 0.0;
double firstMoment = 0.0, printTime = 0.0, slope = 0.0;
Array<double, 41> focus, colour;
SharedArray<float, kMaxBin + 1> curve, reductionDb, other;
SharedArray<double, 41> background;
Shared<double> binHz, measured, maximum, density, score;
Shared<int> binEnd;
Shared<bool> available;

void prepare() {
    n = sampleRate() <= 32000.0    ? 256
        : sampleRate() <= 64000.0  ? 512
        : sampleRate() <= 128000.0 ? 1024
        : sampleRate() <= 256000.0 ? 2048
                                   : 4096;
    for (int i = 0; i < size.index(); ++i) n = min(8192, 2 * n);
    hop = idiv(n, 4);
    mask = 2 * n - 1;
    stride = idiv(hop, 16);
    spacing = sampleRate() / n;
    last = idiv(n, 2);
    scale = 8.0 / (n * n);
    dt = hop / sampleRate();
    noiseScale = 3.0 * spacing / 20480.0;
    remember = follow(dt, 58.0);
    slope = follow(dt, 470.0);
    monitor.ramp = max(1, roundToInt(.004 * sampleRate()));
    for (int k = 0; k <= last; ++k) bins[k].prepare(k, spacing);
    left.prepare(n);
    right.prepare(n);
    auxL.prepare(n);
    auxR.prepare(n);
    setLatency(n + hop);
    setTail(n);
    binHz.set(spacing);
    binEnd.set(last);
}

// A line lets go of 60 dB until a hundred-thousandth is left, and what it
// expects around it falls a hundred and twenty.
void update() {
    setSettling(lasting(n + .001 * sampleRate() * (20.0 * release + 18.0 * attack + 2000.0)));
}

void begin(bool have, bool stereo) {
    pair = stereo;
    connected = have;
    start = (cursor - n) & mask;
    action = mode.index();
    channel = place.index();
    rise = follow(dt, attack);
    decay = follow(dt, action == 3 ? release * .35 : release);
    smoothNoise = follow(dt, clamp(.46 * release, 8.0, 26.0));
    caution = clamp(4.65 * sqrt(smoothNoise), .7, 4.55);
    cutoff = threshold;
    goal = depth;
    minimum = dbToGain(-goal);
    high = edge;
    relative = ratio;
    shape = spread;
    guard = protect;
    tolerance = contrast;
    peak = 0.0;
    removed = 0.0;
    bands.clear();
    ratios.clear();
    voice.clear();
    for (int j = 0; j <= 40; ++j) {
        focus[j] = contour[j].weight;
        colour[j] = contour[j].colour;
    }
}

double power(double a, double b) const { return a * a + b * b; }
void observe(int a, int b) {
    for (int k = a; k < b; ++k) {
        Line& bin = bins[k];
        const double x = left.fft.real(k), y = left.fft.imag(k);
        const double u = pair ? right.fft.real(k) : x, v = pair ? right.fft.imag(k) : y;
        double l = x, r = u, m = y, s = v;
        if (channel == 1 || channel == 2) {
            const double sign = channel == 1 ? 1.0 : -1.0;
            l = .5 * (x + sign * u);
            m = .5 * (y + sign * v);
            r = l;
            s = m;
        }
        if (channel == 3) {
            r = l;
            s = m;
        }
        if (channel == 4) {
            l = r;
            m = s;
        }
        const double calibration = (k == 0 || k == last) ? scale * .5 : scale;
        bin.observe(l, m, r, s, calibration);
        if (action == 2 && connected) {
            const double kl = power(auxL.fft.real(k), auxL.fft.imag(k));
            const double kr = pair ? power(auxR.fft.real(k), auxR.fft.imag(k)) : kl;
            bin.key = (kl + kr) * calibration;
        } else
            bin.key = 0.0;
        bands.add(bin.p);
        peak = max(peak, action == 2 ? bin.key : bin.p);
        const int j = min(39, floorToInt(bin.at));
        bin.weight = lerp(focus[j], focus[j + 1], bin.at - j);
        bin.floorDb = cutoff + lerp(colour[j], colour[j + 1], bin.at - j);
        if (action == 3) ratios.add(bin.p * dbToGain(-2.0 * bin.floorDb) / noiseScale);
        bin.hiss = ease((k * spacing / high - .74) / .52);
        voice.hear(bin, k * spacing);
        // The attenuation carried to the next line has a constant width
        // in octaves away from DC. It cannot jump a painted gap.
        bin.reach = exp(-1.0 / (.20 + shape * shape * (.18 * k + 1.0)));
    }
}

void decide() {
    voice.decide(cutoff, relative);
    level = action == 1 ? voice.level : action == 3 ? cutoff : powerDb(peak);
    firstMoment = printTime <= 0.0 ? 1.0 : slope;
    printTime += dt;
}

void attend(int a, int b) {
    for (int k = a; k < b; ++k) {
        Line& bin = bins[k];
        const double local = bands.average(k - bin.radius, k + bin.radius);
        const double prior = bin.mean;
        bin.mean = lerp(prior, local, remember);
        bin.noise = lerp(bin.noise, local, firstMoment);
        bin.held = lerp(bin.held, bin.p, smoothNoise);
        bin.flux = lerp(bin.flux, bin.motion, smoothNoise);
        double drive = 0.0;
        if (action == 0) {
            const double centre = powerDb(bin.p);
            const double floor = powerDb(max(peak * .00001, bands.shoulders(k, bin.width)));
            const double excess = centre - floor - tolerance;
            const double confidence =
                1.0 - guard * max(bin.motion, ease((local - prior * 1.8) / max(local, 1e-12)));
            drive = climb(centre - cutoff) * ease((excess + 3.0) / 13.0) * confidence;
        } else if (action == 1) {
            drive = voice.drive * bin.hiss;
        } else if (action == 2) {
            drive = climb(powerDb(bin.key) - cutoff);
        } else {
            // Express density as equivalent full-band RMS so a print
            // still means the same thing after changing the FFT length.
            // Track a narrow, predictable line independently of its
            // neighbours. A second path opens promptly for a fresh attack.
            const double steady = bin.held * (1.38 - .75 * bin.flux);
            const double power = max(steady, .52 * guard * bin.p);
            // A long hop leaves fewer independent observations. In
            // regions that still match the print, raise the burden of
            // evidence for a lone high bin before opening its neighbours.
            const int w = max(4, bin.radius);
            const double evidence = ratios.average(k - w, k + w);
            const double reserve = caution * (1.0 - ease((evidence - .88) / 1.9));
            const double over = powerDb(power / noiseScale) - bin.floorDb - reserve;
            // Spread protection around the foreground. Spreading the
            // cut instead would swallow weak notes next to background.
            drive = ease((over - 1.5) / 9.5);
        }
        bin.desired = drive;
    }
}

void widen() {
    if (action == 0) {
        for (int k = 0; k <= last; ++k) {
            Line& b = bins[k];
            double aligned = b.desired;
            if (k > 0 && bins[k - 1].p > b.p)
                aligned = max(aligned, bins[k - 1].desired * b.same(bins[k - 1]));
            if (k < last && bins[k + 1].p > b.p)
                aligned = max(aligned, bins[k + 1].desired * b.same(bins[k + 1]));
            b.aligned = aligned;
        }
    }
    double carried = 0.0;
    for (int k = 0; k <= last; ++k) {
        Line& b = bins[k];
        carried = max(action == 0 ? b.aligned : b.desired, carried * b.reach);
        b.desired = carried;
        if (b.weight <= 0.0) carried = 0.0;
    }
    carried = 0.0;
    for (int k = last; k >= 0; --k) {
        Line& b = bins[k];
        carried = max(b.desired, carried * b.reach);
        b.desired = carried;
        if (b.weight <= 0.0) carried = 0.0;
    }
}

void subtract(int a, int b) {
    for (int k = a; k < b; ++k) {
        Line& bin = bins[k];
        // Blend Hush in amplitude: a partial just above the noise
        // remains audible even under deep suppression.
        const double target =
            (action == 3 ? -gainToDb(lerp(minimum, 1.0, bin.desired)) : goal * bin.desired) *
            bin.weight;
        const double change = target - bin.reduction;
        bin.reduction =
            abs(change) < 1e-8
                ? target
                : bin.reduction + change * ((change > 0.0) != (action == 3) ? rise : decay);
        removed = max(removed, bin.reduction);
        const double gain = bin.reduction > 0.0 ? 1.0 - dbToGain(-bin.reduction) : 0.0;
        if (channel == 1 || channel == 2) {
            const double sign = channel == 1 ? 1.0 : -1.0;
            const double a = left.fft.real(k), b = left.fft.imag(k);
            const double u = .5 * gain * (a + sign * (pair ? right.fft.real(k) : a));
            const double v = .5 * gain * (b + sign * (pair ? right.fft.imag(k) : b));
            left.fft.set(k, u, v);
            if (pair) right.fft.set(k, sign * u, sign * v);
        } else {
            left.fft.scale(k, channel == 4 && pair ? 0.0 : gain);
            if (pair) right.fft.scale(k, channel == 3 ? 0.0 : gain);
        }
    }
}

void report() {
    // Publish the whole result at once, even if a host block ends
    // halfway through computing the cut. Use a short meter release so
    // the input remains visible through the output's latency.
    const double fall = dt * 128.0;
    const double baseline = powerDb(noiseScale);
    for (int k = 0; k <= last; ++k) {
        const Line& b = bins[k];
        const double previous = printTime == dt ? -120.0 : curve[k] * 1.0;
        const double oldKey = printTime == dt ? -120.0 : other[k] * 1.0;
        curve[k] = static_cast<float>(max(powerDb(b.p), previous - fall));
        other[k] = static_cast<float>(action == 3 ? b.floorDb + baseline
                                                  : max(powerDb(b.key), oldKey - fall));
        reductionDb[k] = static_cast<float>(b.reduction);
    }
    for (int j = 0; j <= 40; ++j) {
        const double x = clamp(lineHz(j) / spacing, 1.0, last * 1.0);
        const int k = min(last - 1, floorToInt(x));
        background[j] = powerDb(lerp(bins[k].noise, bins[k + 1].noise, x - k) / noiseScale);
    }
    measured.set(printTime);
    maximum.set(removed);
    available.set(connected);
    density.set(voice.random);
    score.set(level);
    detector.set(level);
    noise.set(voice.random);
    reduction.set(removed);
}

// A hop of extra latency leaves time for the complete frame. Spread
// its jobs through that hop instead of bunching six transforms, the
// detector and two sets of overlap adds into the same sample.
void work(int job, bool have, bool stereo) {
    const int half = idiv(last, 2);
    if (job == 0) {
        begin(have, stereo);
        left.forward(start, n, mask);
    }
    if (job == 1 && pair) right.forward(start, n, mask);
    if (job == 2 && action == 2 && connected) auxL.forward(start, n, mask);
    if (job == 3 && action == 2 && connected && pair) auxR.forward(start, n, mask);
    if (job == 4) observe(0, half);
    if (job == 5) observe(half, last + 1);
    if (job == 6) decide();
    if (job == 7) attend(0, half);
    if (job == 8) attend(half, last + 1);
    if (job == 9) widen();
    if (job == 10) subtract(0, half);
    if (job == 11) subtract(half, last + 1);
    if (job == 12) left.inverse(start, n, mask);
    if (job == 13 && pair) right.inverse(start, n, mask);
    if (job == 14) report();
}

double clean(double x) const { return isFinite(x) ? x : 0.0; }
void process(Block& io) {
    const bool stereo = io.channels > 1, have = io.sidechainConnected;
    if (io.slept > 0.0 && !first) {
        // The frames start where they would have.
        cursor = toInt(fmod(cursor + io.slept, mask + 1.0));
        phase = cursor & (hop - 1);
    }
    for (int i = 0; i < io.frames; ++i) {
        if (!first && (phase & (stride - 1)) == 0) work(idiv(phase, stride), have, stereo);
        const double x = clean(io[0][i]), y = stereo ? clean(io[1][i]) : x;
        left.in[cursor] = x;
        right.in[cursor] = y;
        auxL.in[cursor] = have ? clean(io.sidechain(0)[i]) : 0.0;
        auxR.in[cursor] = have && stereo ? clean(io.sidechain(1)[i]) : auxL.in[cursor];
        const int j = (cursor - n - hop) & mask;
        monitor.move(listen.index());
        const double mix = amount.at(i);
        io[0][i] = monitor.hear(left.in[j], mix * left.out[j], auxL.in[j]);
        if (stereo) io[1][i] = monitor.hear(right.in[j], mix * right.out[j], auxR.in[j]);
        left.out[j] = 0.0;
        right.out[j] = 0.0;
        cursor = (cursor + 1) & mask;
        ++phase;
        if (phase == hop) {
            phase = 0;
            first = false;
        }
    }
}

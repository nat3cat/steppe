// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Three windows of the same shape. The high one makes two observations
// in the time each lower one makes one. They share one prepared transform.
// All counters follow input frames. Only this copy of the input decimates.

struct Bank {
    Array<double, 2048> left, right;
    int head = 0, input = -1;
    double rate = 0.0, centre = 0.0, delay = 0.0;
    Pitch pitch;
    void prepare(double sr, int stride) {
        rate = sr / stride;
        delay = 511.0 / rate + 15.0 * (stride - 1) / sr;
    }
    void push(double l, double r) {
        left[head] = l;
        right[head] = r;
        head = (head + 1) & 2047;
    }
    double at(int j, int channel) const {
        if (channel == 1) return left[j];
        if (channel == 2) return right[j];
        if (channel == 3) return 0.5 * (left[j] + right[j]);
        return 0.5 * (left[j] - right[j]);
    }
};

struct Listener {
    Array<Octave, 9> l, r;
    Array<Bank, 3> bands;
    Array<double, 1024> window;
    Fft fft;
    Comb comb;
    int top = 0, bottom = 0, frame = 0;
    int next = 0, stage = 0, cadence = 0, task = 0, source = 1, stronger = 1, start = 0;
    double now = 0.0, dt = 0.0, balance = 0.0, power = 0.0, weight = 0.0, follow = 0.0;
    double last = 0.0, previous = 0.0;
    double startTime = 0.0, memoryL = 0.0, memoryR = 0.0, pole = 0.0;
    int winner = -1, mode = -1;
    double onset = 0.0, audible = 0.0;

    void prepare(double sr) {
        int stride = 1;
        for (int j = 0; j < 6 && sr / stride >= 21000.0; ++j) {
            stride *= 2;
            ++top;
        }
        const double rate = sr / stride;
        const bool extra = rate > 16000.0;
        bottom = top + (extra ? 3 : 2);
        bands[0].prepare(sr, stride);
        bands[1].prepare(sr, 2 * stride);
        bands[2].prepare(sr, (extra ? 8 : 4) * stride);
        dt = 1.0 / sr;
        cadence = max(1, roundToInt(sr * 0.001));
        weight = 1.0 - exp(-1.0 / (rate * 0.038));
        follow = 1.0 - exp(-1.0 / (rate * 0.011));
        pole = 1.0 - exp(-twoPi * 11.0 / rate);
        for (int i = 0; i < 1024; ++i) {
            const double hann = 0.5 - 0.5 * cos(twoPi * i / 1024.0);
            window[i] = hann * hann / 192.0;
        }
        fft.prepare(2048);
    }

    void collect(double a, double b, int channel, double gate) {
        int head = frame;
        frame = (frame + 1) & 1048575;
        for (int j = 0; j <= bottom; ++j) {
            if (j == top) {
                // A long window centred before a rest must not make the
                // next note start on the previous note's register.
                const double raw = channel == 1   ? abs(a)
                                   : channel == 2 ? abs(b)
                                   : channel == 3 ? .5 * abs(a + b)
                                   : channel == 4 ? .5 * abs(a - b)
                                                  : max(abs(a), abs(b));
                if (raw > gate * 0.5) audible = now;
                memoryL += pole * (a - memoryL);
                memoryR += pole * (b - memoryR);
                a -= memoryL;
                b -= memoryR;
                bands[0].push(a, b);
                balance += weight * (a * a - b * b - balance);
                const double listen = channel == 1   ? a
                                      : channel == 2 ? b
                                      : channel == 3 ? 0.5 * (a + b)
                                      : channel == 4 ? 0.5 * (a - b)
                                                     : max(abs(a), abs(b));
                power += follow * (listen * listen - power);
            } else if (j == top + 1)
                bands[1].push(a, b);
            else if (j == bottom)
                bands[2].push(a, b);
            if (j == bottom) break;
            l[j].memory[head & 31] = a;
            r[j].memory[head & 31] = b;
            if ((head & 1) == 0) break;
            a = l[j].read(head);
            b = r[j].read(head);
            head = head >> 1;
        }
    }

    void gather(const Bank& band, int a) {
        for (int i = a; i < a + 512; ++i)
            fft.setSample(i, band.at((start + i) & 2047, source) * window[i]);
    }

    // For a fourth power of sine and double zero padding, the two
    // ordinates half a window bin either side have ratio (5+d)/(5-d),
    // with d in padded bins. Their sum cancels the sine in the kernel.
    // Phase at the centre of the window is independent of the chosen bin.
    void peaks(int first, int past) {
        for (int j = first; j < past; ++j) {
            const double a = fft.magnitude(j);
            comb.sum += a * a;
            if (last > previous && last >= a && j > 3 && last > 1.0e-8) {
                const double d =
                    clamp(5.0 * (a - previous) / max(1.0e-18, a + previous), -0.5, 0.5);
                const double amp = last * (1.0 + d * d * (0.09874 + 0.00523 * d * d));
                const int k = j - 1;
                comb.keep((k + d) * comb.step, amp, fft.phase(k) / twoPi + 0.25 * (k & 3));
            }
            previous = last;
            last = a;
        }
    }

    int choose() const {
        // Prefer a prompt attack. The slower branch can veto an octave
        // when the short window has not separated the low harmonics.
        int pick = -1;
        for (int j = 0; j < 3; ++j) {
            const Bank& b = bands[j];
            if (!b.pitch.found || b.centre < onset) continue;
            const double periods = b.pitch.first * 1024.0 / b.rate;
            if (j < 2 && periods < (b.pitch.count > 1 ? 6.8 : 5.8)) continue;
            if (pick < 0)
                pick = j;
            else {
                const Pitch& fast = bands[pick].pitch;
                const double ratio = fast.first / b.pitch.first;
                const double cycles = b.pitch.first * 1024.0 / bands[pick].rate;
                if (cycles < 7.0 && ratio > 1.6 && ratio < 6.4 && b.pitch.count > 1 &&
                    b.pitch.level > 0.45 * fast.level &&
                    (abs(ratio - roundToInt(ratio)) < 0.065 ||
                     (b.pitch.clarity > fast.clarity + 0.045 && b.pitch.count > fast.count)))
                    pick = j;
            }
        }
        return pick;
    }

    bool tick(double a, double b, int channel, double gate) {
        collect(a, b, channel, gate);
        now += dt;
        if (next > 0) {
            --next;
            return false;
        }
        next = cadence - 1;
        if (mode != channel) {
            mode = channel;
            stage = 0;
            onset = now;
            for (int i = 0; i < 3; ++i) bands[i].pitch.found = false;
            winner = -1;
        }
        if (power < gate * gate * 0.04 || now - audible > 0.036) onset = now;
        const int section = stage & 7;
        task = (stage & 8) == 0 ? 0 : stage < 16 ? 1 : 2;
        stage = (stage + 1) & 31;
        Bank& band = bands[task];
        if (section == 0) {
            if (balance > power * 0.2) stronger = 1;
            if (balance < -power * 0.2) stronger = 2;
            source = channel == 0 ? stronger : channel;
            start = (band.head - 1024) & 2047;
            startTime = now - band.delay;
            comb.clear(band.rate / 2048.0);
            gather(band, 0);
        } else if (section == 1)
            gather(band, 512);
        else if (section == 2) {
            fft.forward();
            last = fft.magnitude(0);
            previous = last;
        } else if (section == 3)
            peaks(1, 342);
        else if (section == 4)
            peaks(342, 684);
        else if (section == 5)
            peaks(684, 1025);
        else if (section == 6) {
            if (source == band.input && band.centre >= onset)
                comb.refine(band.pitch, startTime - band.centre);
            comb.candidates(0, 3);
        } else {
            comb.candidates(3, 6);
            comb.fit(gate);
            band.input = source;
            band.pitch = comb.result;
            band.centre = startTime;
            const int pick = choose();
            if (pick != winner || pick == task || pick < 0) {
                winner = pick;
                return true;
            }
        }
        return false;
    }
};

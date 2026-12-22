// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Compare a phrase with delayed copies of itself. Zero padding keeps
// the FFT correlation linear through the longest lag. Normalize by
// the energy in the two overlapping pieces at each lag, so a longer
// period is not penalized for having a shorter overlap.
struct Tracker : Module {
    static constexpr ModuleInfo info = {
        .name = "Pitch Tracker",
        .id = "com.suppleaudio.rack.tracker",
        .vendor = "Supple Audio",
        .description = "Tune a guitar or play a synth with a single sung or plucked note.",
        .tags = {"analysis", "tuner", "pitch", "guitar"}};
    Param low = frequency("Lowest", 35, 240, 65)
                    .help(
                        "Lowest expected fundamental in Hz. Higher values hear changes sooner. The "
                        "upper limit is about 1.5 kHz.");
    Param threshold =
        decibels("Thresh", -80, -6, -48).help("Minimum RMS level for opening the gate.");
    Param clarity =
        percent("Clarity", 82, 50, 99)
            .help("Required agreement between cycles. Raise it to reject breath and pick noise.");
    Param glide = milliseconds("Glide", 0, 200, 8)
                      .help("Smooth the pitch between estimates. A fresh attack starts on pitch.");
    Input in = audioIn("In").help(
        "Single note on channel one. For a chord, track individual voices separately.");
    Output pitch = pitchOut("Pitch").help(
        "Continuous pitch in octaves above C4. Holds the last good reading in silence.");
    Output gate = gateOut("Gate").help(
        "High while tracking a tone, with a one-sample break on a new semitone.");
    Output velocity =
        unipolarOut("Vel").help("Strength at each attack or note change, held for Capture.");
    Output confidence =
        unipolarOut("Match").help("Cycle agreement from zero to one, even when below Clarity.");
    Output quantized =
        pitchOut("Note").help("Nearest semitone with a small dead band to avoid chatter.");
    Output change = gateOut("Hit").help("One millisecond at each gate opening or semitone change.");

    Fft correlation;
    Biquad bass, antiA, antiB;
    Array<double, 1024> ring;
    Array<double, 1025> energy;
    Array<double, 350> match;
    int stride = 1, skip = 0, pos = 0, until = 0;
    double rate = 0, target = 0, smooth = 0, quality = 0, loudness = 0;
    int key = 60, trackedSamples = 0;
    double lastPeriod = 0;
    bool open = false, gap = false;
    Pulse onset;
    Shared<double> detected, strength;
    Shared<bool> active;

    void prepare() {
        correlation.prepare(1024);
        stride = max(1, ceilToInt(sampleRate() / 10800.0));
        rate = sampleRate() / stride;
        bass.highpass(24, 0.7071);
        antiA.lowpass(0.36 * rate, 0.5411961);
        antiB.lowpass(0.36 * rate, 1.306563);
    }
    double refine(int k) {
        const double a = match[k - 1], b = match[k], d = match[k + 1];
        return k + clamp(0.5 * (d - a) / max(1e-12, 2 * b - a - d), -0.5, 0.5);
    }
    // A narrow peak between two samples can look weaker than the one
    // two cycles later. Estimate its height with a short windowed sinc
    // before choosing an octave. Correlation is even around lag zero.
    double score(int k) {
        const double center = refine(k);
        double total = 0;
        for (int j = -7; j <= 7; ++j) {
            const double x = pi * (k + j - center);
            const double weight =
                abs(x) < 0.00001 ? 1.0 : (sin(x) / x) * (sin(x / 8.0) / (x / 8.0));
            total += match[abs(k + j)] * weight;
        }
        return total;
    }
    // A fading note and a fresh one can repeat together at a much lower
    // pitch. Measure how much of that proposed fundamental actually sounds.
    // This is one Goertzel bin on a triangular window of the same samples.
    double fractionAt(double period, int n) {
        const double c = 2.0 * cos(2.0 * pi / period);
        double a = 0, b = 0, power = 0;
        for (int k = 0; k < n; ++k) {
            const double weight = 1.0 - abs((2.0 * k + 1.0 - n) / n);
            const double x = ring[(pos - n + k + 1024) & 1023];
            power += weight * x * x;
            const double y = weight * x + c * a - b;
            b = a;
            a = y;
        }
        return 4.0 * (a * a + b * b - c * a * b) / (n * max(power, 1e-15));
    }
    // Look one sample either side. The first peak can be skewed enough
    // that rounding its double lands just off the next maximum.
    int nearPeak(double lag, int last) {
        int k = roundToInt(lag);
        if (match[k - 1] > match[k])
            --k;
        else if (match[k + 1] > match[k])
            ++k;
        if (k > last || match[k - 1] >= match[k] || match[k + 1] > match[k]) return 0;
        return k;
    }
    double resolvePeriod(double period, double height, int n, double longest) {
        // A strong second harmonic can mask a real bass note. Require
        // both a nearly perfect repeat and energy at the octave below.
        if (height < 0.98 && 2.0 * period <= longest) {
            const int k = nearPeak(2.0 * period, ceilToInt(longest));
            if (k > 0 && score(k) > 0.99) {
                const double lower = refine(k);
                if (lower <= longest && fractionAt(lower, n) >= 0.007) return lower;
            }
        }
        // Let a new attack fill the window before using pitch history.
        // Keep a precise repeat (even a missing fundamental) unless a
        // much shorter period continues the line we were tracking.
        const bool steady = height > 0.99;
        const bool drop = period > 1.6 * lastPeriod;
        if (trackedSamples < n || (steady && !drop)) return period;
        // A leap to a pair of nearly pure second and third harmonics
        // still has a clear missing fundamental.
        if (steady && fractionAt(period / 2, n) + fractionAt(period / 3, n) > 0.97) return period;
        for (int d = 2; d <= 6; ++d) {
            const double expected = period / d;
            if (expected < rate / 1550.0 - 0.5) break;
            const int k = nearPeak(expected, ceilToInt(period));
            if (k == 0 || match[k] < 0.5 * quality) continue;
            const double shorter = refine(k);
            if (shorter < rate / 1550.0 || abs(shorter - expected) > 0.04 * expected ||
                score(k) < 0.55 * quality)
                continue;
            if (steady && (shorter < lastPeriod / 1.6 || shorter > 1.6 * lastPeriod)) continue;
            // The shorter period must explain at least four percent of
            // the energy, the shared root less than a tenth of that.
            if (fractionAt(shorter, n) < 0.04) continue;
            if (fractionAt(period, n) >= 0.004) return period;
            return shorter;
        }
        // Leave the gate closed during an unsupported downward jump.
        // Misses spend the pitch history in at most one window.
        if (drop && fractionAt(period, n) < 0.004) return 0.0;
        return period;
    }
    void analyse(int i) {
        const double longest = rate / low.at(i, 0);
        const int last = ceilToInt(longest) + 1;
        const int n = max(100, ceilToInt(last * 2.2));
        correlation.clear();
        double sum = 0;
        for (int k = 0; k < n; ++k) {
            const double x = ring[(pos - n + k + 1024) & 1023];
            correlation.setSample(k, x);
            sum += x * x;
            energy[k + 1] = sum;
        }
        const double level = sqrt(sum / n);
        quality = 0.0;
        if (level < dbToGain(threshold.at(i, 0))) {
            trackedSamples = 0;
            open = false;
            return;
        }
        correlation.forward();
        correlation.multiplyConjugate(correlation);
        correlation.inverse();
        for (int k = 0; k <= last + 7; ++k) {
            const double scale = energy[n - k] + (sum - energy[k]);
            match[k] = clamp(2 * correlation.sample(k) / max(scale, 1e-15), -1.0, 1.0);
        }
        // Prefer the first strong maximum after the first zero crossing.
        // Later near-identical maxima are often multiples of the period.
        int first = 1;
        while (first < last && match[first] > 0.0) ++first;
        for (int k = first; k <= last; ++k) {
            if (match[k] > match[k - 1] && match[k] >= match[k + 1])
                quality = max(quality, match[k]);
        }
        if (quality < clarity.at(i, 0)) {
            open = false;
            return;
        }
        double period = 0.0, height = 0.0;
        for (int k = first; k <= last; ++k) {
            if (match[k] <= match[k - 1] || match[k] < match[k + 1] || match[k] < quality * 0.52)
                continue;
            height = score(k);
            if (height >= quality * 0.94) {
                period = refine(k);
                break;
            }
        }
        if (period >= rate / 1550.0 && period <= longest + 0.1)
            period = resolvePeriod(period, height, n, longest);
        else
            period = 0.0;
        if (period == 0.0) {
            open = false;
            return;
        }
        // A measurement over several cycles reduces interpolation error at
        // the treble end. Keep the first estimate for changing pitches.
        for (int cycles = 2; cycles * period <= last; ++cycles) {
            const int t = roundToInt(cycles * period);
            if (match[t] < 0.5 * quality) break;
            int best = t;
            if (match[t - 1] > match[best]) best = t - 1;
            if (match[t + 1] > match[best] && t < last) best = t + 1;
            if (match[best] < 0.8 * quality) continue;
            const double candidate = refine(best) / cycles;
            if (abs(candidate - period) * cycles < 0.7) period = candidate;
        }
        lastPeriod = period;
        trackedSamples = min(2 * n, trackedSamples + until);
        const double midi = ftom(rate / period);
        target = (midi - 60.0) / 12.0;
        if (!open || abs(midi - key) > 0.59) {
            gap = open;
            key = roundToInt(midi);
            loudness = min(1.0, sqrt(2.0 * level));
            if (!open) {
                smooth = target;
                onset.fire();
            }
        }
        open = true;
    }
    void process(int frames) {
        pitch.setChannels(1);
        gate.setChannels(1);
        velocity.setChannels(1);
        confidence.setChannels(1);
        quantized.setChannels(1);
        change.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            if (gap) onset.fire();
            gap = false;
            const double x = antiB.process(antiA.process(bass.process(in[0][i])));
            if (++skip >= stride) {
                skip = 0;
                ring[pos] = x;
                pos = (pos + 1) & 1023;
                if (--until <= 0) {
                    until = roundToInt(0.006 * rate);
                    analyse(i);
                    if (!open) trackedSamples = max(0, trackedSamples - until);
                }
            }
            const double ms = glide.at(i, 0);
            smooth +=
                (target - smooth) * (ms <= 0.0 ? 1.0 : 1.0 - exp(-1000.0 / (sampleRate() * ms)));
            pitch[0][i] = smooth;
            gate[0][i] = open && !gap ? 1.0 : 0.0;
            velocity[0][i] = loudness;
            confidence[0][i] = quality;
            quantized[0][i] = (key - 60.0) / 12.0;
            change[0][i] = onset.next();
        }
        detected.set(60 + 12 * smooth);
        strength.set(quality);
        active.set(open);
    }
    void panel(Panel& p) {
        p.size(222, 262);
        p.display(8, 32, 206, 64);
        p.knob(low, 32, 122);
        p.knob(threshold, 85, 122);
        p.knob(clarity, 138, 122);
        p.knob(glide, 190, 122);
        p.input(in, 32, 180);
        p.output(pitch, 85, 180);
        p.output(gate, 138, 180);
        p.output(velocity, 190, 180);
        p.output(quantized, 85, 226);
        p.output(confidence, 138, 226);
        p.output(change, 190, 226);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 206, 64, 4);
        const double m = detected.get();
        const int k = clamp(roundToInt(m), 0, 127);
        const double error = 100 * (m - k);
        Array<const char*, 12> names;
        names[0] = "C";
        names[1] = "C#";
        names[2] = "D";
        names[3] = "D#";
        names[4] = "E";
        names[5] = "F";
        names[6] = "F#";
        names[7] = "G";
        names[8] = "G#";
        names[9] = "A";
        names[10] = "A#";
        names[11] = "B";
        g.monoFont(11);
        g.fillStyle(Theme::lineLit);
        for (int i = -5; i <= 5; ++i) g.fillRect(110 + 18 * i, 64, 2, i == 0 ? 16 : 9);
        g.fillRect(20, 86, 182, 3);
        g.fillStyle(Theme::modulation);
        g.fillRect(20, 86, 182 * strength.get(), 3);
        if (active.get()) {
            g.fillStyle(Theme::text);
            g.fillText(format("%.2f Hz", mtof(m)), 64, 53);
            g.fillText(format("%+.1f ct", error), 148, 53);
            g.boldFont(16);
            g.fillText(names[imod(k, 12)], 17, 54);
            g.monoFont(12);
            g.fillText(format("%d", idiv(k, 12) - 1), 41, 54);
            g.fillStyle(abs(error) < 4 ? Theme::modulation : Theme::accent);
            g.fillCircle(111 + 1.8 * error, 68, 4);
        } else {
            g.fillStyle(Theme::textMuted);
            g.fillText("Listening for a note", 20, 53);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Bass").set(low, 35).set(glide, 15);
        p.add("Voice").set(low, 96).set(clarity, 73).set(glide, 20);
        p.add("Guitar lead").set(low, 80).set(threshold, -54).set(glide, 3);
    }
};

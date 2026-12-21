// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Spectral : Module {
    static constexpr ModuleInfo info = {
        .name = "Spectral Cut",
        .id = "com.suppleaudio.rack.spectral",
        .vendor = "Supple Audio",
        .description =
            "Split audio into frequencies shared with a second sound and everything left over.",
        .tags = {"spectral", "sidechain", "gate", "freeze"}};

    Param threshold = decibels("Floor", -84, -3, -42)
                          .smoothed(12)
                          .help(
                              "Key level per bin in dB above which a frequency passes. Drag the "
                              "line to change it.");
    Param knee =
        decibels("Softness", 1, 30, 12).smoothed(12).help("Transition width around Floor in dB.");
    Param bleed = continuous("Bleed", 0, 8, 0.6)
                      .smoothed(15)
                      .help("Spread to each side in bins, down about 9 dB at this distance.");
    Param shift = semitones("Shift", -24, 24, 0)
                      .smoothed(22)
                      .help("Move the selection in semitones. Input frequencies stay in place.");
    Param release = milliseconds("Release", 0, 800, 74)
                        .smoothed(15)
                        .help("Time in ms for a key peak to fall by 60 dB.");

    Input in = audioIn("In").help("Sound to separate. Audio inputs average all channels.");
    Input key =
        audioIn("Key").help("Frequencies to keep. Empty uses In itself for a spectral noise gate.");
    Input hold = gateIn("Hold").help(
        "Hold the last completed key spectrum while high. Controls use channel 1.");
    Output out = audioOut("Match").help(
        "The frequencies selected by Key. The analysis adds 1023 samples at 48 kHz.");
    Output rest = audioOut("Rest").help(
        "The complement. Add Match at unity to reconstruct the delayed input.");
    Output share = unipolarOut("Share").help(
        "Fraction of input spectral power passed at the latest analysis.");

    Stft sound;
    Stft guide;
    DelayLine direct;
    Trigger freeze;
    Buffer<double> memory;
    Buffer<double> shape;
    Buffer<int> column;
    Array<double, 56> peak;
    SharedArray<double, 56> display;
    Shared<bool> latched;
    double ratio = 0.0;

    void prepare() {
        double sr = sampleRate();
        int n = sr <= 12000
                    ? 256
                    : (sr <= 24000 ? 512 : (sr <= 48000 ? 1024 : (sr <= 96000 ? 2048 : 4096)));
        sound.prepare(n, 4);
        guide.prepareAnalysis(n, 4);
        direct.prepare(n);
        memory.resize(sound.bins());
        shape.resize(sound.bins());
        column.resize(sound.bins());
        double mapping = 56.0 / log2(1.0 + 0.03 * sound.bins());
        for (int k = 0; k < sound.bins(); ++k)
            column[k] = min(55, floorToInt(log2(1.0 + 0.03 * k) * mapping));
    }

    double mono(const Input& jack, int i) {
        int n = max(1, jack.channels());
        double sum = jack[0][i];
        for (int c = 1; c < n; ++c) sum += jack[c][i];
        return sum / n;
    }

    void separate(int i) {
        int n = sound.bins();
        double ms = release.at(i, 0);
        double decay = ms > 0.0 ? exp(-6907.755278982137 * sound.hop() / (ms * sampleRate())) : 0.0;
        double spread = bleed.at(i, 0);
        double spill = spread > 0.0 ? exp(-1.0 / spread) : 0.0;
        // Two linear passes spread peaks with an exponential skirt. Keep the
        // held spectrum untouched so Bleed and Shift stay playable on Hold.
        double carried = 0.0;
        for (int k = 0; k < n; ++k) {
            if (!freeze.high()) {
                double magnitude = key.connected() ? guide.magnitude(k) : sound.magnitude(k);
                memory[k] = max(magnitude, memory[k] * decay);
            }
            carried = max(memory[k], carried * spill);
            shape[k] = carried;
        }
        for (int k = n - 2; k >= 0; --k) shape[k] = max(shape[k], spill * shape[k + 1]);

        double pitch = exp2(-shift.at(i, 0) / 12.0);
        double lo = dbToGain(threshold.at(i, 0) - knee.at(i, 0) * 0.5);
        double hi = dbToGain(threshold.at(i, 0) + knee.at(i, 0) * 0.5);
        double total = 0.0;
        double kept = 0.0;
        peak.fill(0.0);
        for (int k = 0; k < n; ++k) {
            double source = pitch * k;
            int at = floorToInt(source);
            double level = 0.0;
            if (at < n) level = lerp(shape[at], shape[min(n - 1, at + 1)], source - at);
            double t = clamp((level - lo) / (hi - lo), 0.0, 1.0);
            double weight = t * t * (3.0 - 2.0 * t);
            double m = sound.magnitude(k);
            total += m * m;
            kept += m * m * weight * weight;
            sound.scale(k, weight);
            int j = column[k];
            peak[j] = max(peak[j], level);
        }
        ratio = total > 1e-20 ? clamp(kept / total, 0.0, 1.0) : 0.0;
        for (int j = 0; j < 56; ++j) display[j] = peak[j];
    }

    void process(int frames) {
        out.setChannels(1);
        rest.setChannels(1);
        share.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            double x = mono(in, i);
            direct.push(x);
            freeze.rose(hold[0][i]);
            guide.push(mono(key, i));
            if (sound.push(x)) separate(i);
            double y = sound.pull();
            out[0][i] = y;
            rest[0][i] = direct.read(sound.latency()) - y;
            share[0][i] = ratio;
        }
        latched.set(freeze.high());
    }

    void panel(Panel& p) {
        p.size(264, 304);
        p.display(10, 34, 244, 94);
        p.knob(threshold, 32, 158);
        p.knob(knee, 82, 158);
        p.knob(bleed, 132, 158);
        p.knob(shift, 182, 158);
        p.knob(release, 232, 158);
        p.input(in, 52, 219);
        p.input(key, 132, 219);
        p.input(hold, 212, 219);
        p.output(out, 52, 265);
        p.output(rest, 132, 265);
        p.output(share, 212, 265);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 244, 94, 6);
        g.fillStyle(Theme::textMuted);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        if (latched.get())
            g.fillText("HOLD", 20, 47);
        else
            g.fillText("KEY", 20, 47);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(format("%.1f dB", threshold.value()), 244, 47);
        double cut = 57.0 - 0.75 * threshold.value();
        for (int j = 0; j < 56; ++j) {
            double x = 20.0 + 4.0 * j;
            double y = 57.0 - 0.75 * clamp(gainToDb(display[j]), -84.0, 0.0);
            g.fillStyle(Theme::lineLit);
            g.fillRect(x, y, 3, 120 - y);
            if (y < cut) {
                g.fillStyle(Theme::accent);
                g.fillRect(x, y, 3, cut - y);
            }
        }
        g.setStroke(Theme::accent2, 1.5);
        g.strokeLine(18, cut, 246, cut);
    }

    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) dragging = p.over(18, 55, 228, 67);
        if (p.action() == PointerAction::Release) dragging = false;
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            threshold.edit((57.0 - p.y()) / 0.75);
    }

    void factoryPatches(Patches& p) {
        p.add("Only peaks").set(threshold, -23).set(knee, 6).set(bleed, 0).set(release, 28);
        p.add("High shadow").set(shift, 12).set(threshold, -37).set(bleed, 1.6).set(release, 160);
        p.add("Soft stencil").set(threshold, -50).set(knee, 24).set(bleed, 3).set(release, 440);
    }
};

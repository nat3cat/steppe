// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Blur : Module {
    static constexpr ModuleInfo info = {
        .name = "Spectral Trail",
        .id = "com.suppleaudio.rack.blur",
        .vendor = "Supple Audio",
        .description =
            "Turn a chord into a cascade by delaying each band of frequencies separately.",
        .tags = {"spectral", "delay", "freeze", "random"}};

    Param time = milliseconds("Time", 0, 350, 70)
                     .in("Pattern")
                     .help("Shortest delay in ms, rounded to analysis steps, minimum one step.");
    Param spread = milliseconds("Spread", 0, 650, 390)
                       .in("Pattern")
                       .help("Additional delay in ms for the last band in the pattern.");
    Param bands = integer("Bands", 1, 16, 8)
                      .in("Pattern")
                      .help("Equal pitch ranges across six octaves. One delays the whole sound.");
    Param order = choice("Order", {"Rise", "Fall", "Out", "Dice"}, 0)
                      .in("Pattern")
                      .help("Low first, high first, middle first or a random pattern.");
    Param centre =
        frequency("Centre", 100, 5000, 750)
            .smoothed(24)
            .in("Echo")
            .help("Centre of the pitch ranges in Hz. Outer bands include all sound beyond them.");
    Param feedback =
        percent("Repeat", 36, 0, 94)
            .smoothed(20)
            .in("Echo")
            .help("Keep this much in each band loop, replacing the rest with new input.");
    Param mix = percent("Mix", 63).smoothed(12).in("Echo").help(
        "Balance the aligned original against the cascade.");

    Input in = audioIn("In").help("Audio, averaging all channels. Controls use channel 1.");
    Input hold = gateIn("Hold").help(
        "While high each band repeats its own loop without decay or new input.");
    Input shuffle = gateIn("Shuffle").help("Roll new delays for Dice mode on a rising edge.");
    Output out = audioOut("Out").help("Mix of aligned input and spectral delays.");
    Output dry = audioOut("Dry").help(
        "Original delayed by the analysis window less one sample, 1023 at 48 kHz.");
    Output age = unipolarOut("Age").help(
        "Mean delay of the sounding bands weighted by power, 1 for one second.");

    Stft bank;
    DelayLine align;
    Buffer<float> tape;
    Buffer<double> pitch;
    Array<double, 16> random;
    Array<int, 16> lag;
    Array<double, 16> energy;
    Trigger held;
    Trigger roll;
    Random dice;
    int slot = 0;
    int slots = 0;
    double mean = 0.0;
    SharedArray<double, 16> peaks;
    SharedArray<double, 16> pattern;

    void deal() {
        for (int j = 0; j < 16; ++j) {
            random[j] = dice.next();
            pattern[j] = random[j];
        }
    }

    void prepare() {
        double sr = sampleRate();
        int n = sr <= 12000
                    ? 256
                    : (sr <= 24000 ? 512 : (sr <= 48000 ? 1024 : (sr <= 96000 ? 2048 : 4096)));
        bank.prepare(n, 4);
        align.prepare(n);
        out.setLatency(bank.latency());
        dry.setLatency(bank.latency());
        slots = ceilToInt(sr / bank.hop()) + 1;
        // A second of complex spectra in single precision, approximately
        // 16 bytes per input frame rather than a delay line per band.
        tape.resize(2 * slots * bank.bins());
        pitch.resize(bank.bins());
        for (int k = 0; k < bank.bins(); ++k) pitch[k] = log2(max(1.0, bank.binHz(k)));
        dice.seed(seed());
        deal();
    }

    double shape(int j, int n, int style, double draw) {
        if (n == 1) return 0.0;
        double x = static_cast<double>(j) / (n - 1);
        if (style == 1) return 1.0 - x;
        if (style == 2) {
            // When there are two middle bands they arrive together.
            int rank = min(j, n - 1 - j);
            int outer = (n - 1) / 2;
            return outer == 0 ? 0.0 : 1.0 - static_cast<double>(rank) / outer;
        }
        if (style == 3) return draw;
        return x;
    }

    void cascade(int i) {
        int n = roundToInt(bands.at(i, 0));
        int style = roundToInt(order.at(i, 0));
        int width = bank.bins();
        double frameMs = bank.hop() * 1000.0 / sampleRate();
        energy.fill(0.0);
        for (int j = 0; j < n; ++j) {
            double amount = shape(j, n, style, random[j]);
            double ms = time.at(i, 0) + spread.at(i, 0) * amount;
            lag[j] = clamp(roundToInt(ms / frameMs), 1, slots - 1);
        }
        double base = log2(centre.at(i, 0)) - 3.0;
        double f = held.high() ? 1.0 : feedback.at(i, 0);
        for (int k = 0; k < width; ++k) {
            int j = clamp(floorToInt((pitch[k] - base) * n / 6.0), 0, n - 1);
            int from = slot - lag[j];
            if (from < 0) from += slots;
            int read = 2 * (from * width + k);
            int write = 2 * (slot * width + k);
            double a = static_cast<double>(tape[read]);
            double b = static_cast<double>(tape[read + 1]);
            tape[write] = static_cast<float>((1.0 - f) * bank.real(k) + f * a);
            tape[write + 1] = static_cast<float>((1.0 - f) * bank.imag(k) + f * b);
            bank.set(k, a, b);
            energy[j] += a * a + b * b;
        }
        double power = 0.0;
        double weighted = 0.0;
        for (int j = 0; j < 16; ++j) {
            peaks[j] = sqrt(energy[j]);
            power += energy[j];
            weighted += energy[j] * lag[j];
        }
        mean = power > 1e-20 ? min(1.0, frameMs * 0.001 * weighted / power) : 0.0;
        slot = imod(slot + 1, slots);
    }

    void process(int frames) {
        out.setChannels(1);
        dry.setChannels(1);
        age.setChannels(1);
        int count = max(1, in.channels());
        for (int i = 0; i < frames; ++i) {
            held.rose(hold[0][i]);
            if (roll.rose(shuffle[0][i])) deal();
            double x = 0.0;
            for (int c = 0; c < count; ++c) x += in[c][i];
            x /= count;
            align.push(x);
            if (bank.push(x)) cascade(i);
            double wet = bank.pull();
            double direct = align.read(bank.latency());
            double blend = mix.at(i, 0);
            out[0][i] = (1.0 - blend) * direct + blend * wet;
            dry[0][i] = direct;
            age[0][i] = mean;
        }
    }

    void panel(Panel& p) {
        p.size(232, 394);
        p.display(10, 34, 212, 82);
        p.knob(time, 40, 145);
        p.knob(spread, 116, 145);
        p.knob(bands, 192, 145);
        p.knob(centre, 40, 211);
        p.knob(feedback, 116, 211);
        p.knob(mix, 192, 211);
        p.choice(order, 12, 260, 208, 24);
        p.input(in, 40, 310);
        p.input(hold, 116, 310);
        p.input(shuffle, 192, 310);
        p.output(out, 40, 356);
        p.output(dry, 116, 356);
        p.output(age, 192, 356);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 212, 82, 6);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        g.fillText("LOW", 19, 47);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText("HIGH", 213, 47);
        int n = clamp(roundToInt(bands.value()), 1, 16);
        double stride = 194.0 / n;
        for (int j = 0; j < n; ++j) {
            double x = 19.0 + stride * j;
            double delay = time.value() + spread.value() * shape(j, n, order.index(), pattern[j]);
            double y = 103.0 - delay * 0.044;
            g.fillStyle(Theme::line);
            g.fillRect(x + 1, y, stride - 2, 107 - y);
            g.fillStyle(Theme::accent);
            g.fillRect(x + 1, y, stride - 2, 3);
            g.fillStyle(Theme::accent2);
            g.fillCircle(x + stride * 0.5, y + 1.5, min(4.5, peaks[j] * 12.0));
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Down the stairs")
            .set(order, "fall")
            .set(bands, 6)
            .set(time, 25)
            .set(spread, 560)
            .set(feedback, 42);
        p.add("Glass beads")
            .set(order, "dice")
            .set(bands, 16)
            .set(time, 0)
            .set(spread, 120)
            .set(feedback, 58)
            .set(mix, 82);
        p.add("Opening chord")
            .set(order, "out")
            .set(centre, 420)
            .set(bands, 9)
            .set(spread, 625)
            .set(mix, 74);
    }
};

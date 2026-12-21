// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Reel : Module {
    static constexpr ModuleInfo info = {
        .name = "Reel",
        .id = "com.suppleaudio.rack.reel",
        .vendor = "Supple Audio",
        .description =
            "Sample a live phrase, drag a loop on its waveform and play it with many heads.",
        .tags = {"sampler", "looper", "scrub", "reverse"}};

    Param take = milliseconds("Take", 10, 4000, 1000)
                     .in("Record")
                     .help("Maximum ms to record, read on the first sample of a take.");
    Param arm = toggle("Record", false)
                    .in("Record")
                    .help("Turn on to replace the sample, off to play it. A take stops at Take.");
    Param start = percent("Start", 0, 0, 99.9)
                      .in("Head")
                      .help("Start as a share of the take. Drag in the display to set the range.");
    Param length =
        percent("Length", 100, 0.1, 100)
            .in("Head")
            .help("Share of the whole take to play, ending no later than its last frame.");
    Param tune = semitones("Tune", -24, 24, 0)
                     .in("Head")
                     .smoothed(8)
                     .help("Playback interval in semitones. Address bypasses Tune and Mode.");
    Param edge =
        milliseconds("Edge", 0, 15, 2)
            .in("Head")
            .smoothed(8)
            .help("Fade each end in ms, up to a quarter of the selection. Zero reads raw samples.");
    Param mode = choice("Mode", {"Loop", "Once", "Back", "Bounce"}, 0)
                     .in("Head")
                     .help("Repeat, play once, loop backwards or turn around at each end.");

    Input in = audioIn("In").help(
        "One shared sample of the channel average. Listen through while recording.");
    Input record = gateIn("Rec").help(
        "Record while high on channel 1. Empty auto-records the first sound once.");
    Input play =
        gateIn("Play").help("Trigger or restart each head. Empty plays when recording ends.");
    Input pitch = pitchIn("Pitch").help(
        "Polyphonic speed in octaves, 0 at original speed. Total range -3 to +2.");
    Input address =
        phaseIn("Address").help("Read anywhere in the selection, 0 first, 1 last. Overrides Play.");
    Output out = audioOut("Out").help("One playback head per channel of the widest cable.");
    Output position =
        phaseOut("Pos").help("Head position in the whole take. Patch it to another Address.");
    Output end = gateOut("End").help("1 ms pulse on wrapping or finishing an internal cycle.");
    Output span =
        unipolarOut("Span").help("Take duration for Slice, 1 for four seconds. Zero until ready.");

    struct Voice {
        Trigger edge;
        Pulse finished;
        double travel = 0.0;
        bool running = false;
        bool started = false;
    };

    Array<Voice, 16> voices;
    Buffer<float> tape;
    Trigger write;
    int used = 0;
    int limit = 0;
    bool recording = false;
    bool automatic = false;
    int stride = 1;
    Array<double, 128> peaks;
    SharedArray<double, 128> wave;
    Shared<int> bins;
    Shared<bool> writing;
    Shared<double> duration;
    Shared<double> head;

    void prepare() { tape.resize(ceilToInt(sampleRate() * 4.0)); }

    // Double the scale only as needed. A tiny snip and a four-second
    // phrase both fill the overview, with no scan of the finished take.
    void capture(double x) {
        tape[used] = static_cast<float>(x);
        if (used == 128 * stride) {
            for (int j = 0; j < 64; ++j) {
                peaks[j] = max(peaks[2 * j], peaks[2 * j + 1]);
                wave[j] = peaks[j];
            }
            stride *= 2;
        }
        int k = idiv(used, stride);
        if (used == k * stride) peaks[k] = 0.0;
        peaks[k] = max(peaks[k], abs(x));
        wave[k] = peaks[k];
        ++used;
    }

    // Four-point cubic, clamped to the selection at either end. No old
    // material can leak through when a new take is shorter than the last.
    double read(double pos, int first, int last) {
        int j = floorToInt(pos);
        double f = pos - j;
        double a = static_cast<double>(tape[max(j - 1, first)]);
        double b = static_cast<double>(tape[j]);
        double c = static_cast<double>(tape[min(j + 1, last)]);
        double d = static_cast<double>(tape[min(j + 2, last)]);
        return b +
               0.5 * f *
                   (c - a + f * (2.0 * a - 5.0 * b + 4.0 * c - d + f * (3.0 * (b - c) + d - a)));
    }

    void playHead(int c, int i, Voice& v, bool launch) {
        int first = min(used - 1, floorToInt(start.at(i, c) * used));
        int n = clamp(roundToInt(length.at(i, c) * used), 1, used - first);
        int style = roundToInt(mode.at(i, c));
        int period = style == 3 && n > 1 ? 2 * (n - 1) : n;
        double pos = 0.0;
        if (launch || (!v.started && !play.connected())) {
            v.started = true;
            v.travel = 0.0;
            v.running = true;
            v.finished.clear();
        }
        if (address.connected()) {
            v.finished.clear();
            pos = clamp(address[c][i] * n, 0.0, n - 1.0);
        } else {
            if (v.running && v.travel >= period) {
                v.finished.fire();
                v.travel -= floor(v.travel / period) * period;
                if (style == 1) v.running = false;
            }
            end[c][i] = v.finished.next();
            if (!v.running) return;
            pos = v.travel;
            if (style == 2) pos = n - 1.0 - pos;
            if (style == 3 && pos > n - 1) pos = period - pos;
            pos = clamp(pos, 0.0, n - 1.0);
            v.travel += exp2(clamp(tune.at(i, c) / 12.0 + pitch[c][i], -3.0, 2.0));
        }
        double sample = read(first + pos, first, first + n - 1);
        double fade = min(edge.at(i, c) * 0.001 * sampleRate(), 0.25 * (n - 1));
        double distance = min(pos, n - 1.0 - pos);
        if (n > 2 && fade > 0.0 && distance < fade) sample *= 0.5 - 0.5 * cos(pi * distance / fade);
        position[c][i] = (first + pos) / used;
        out[c][i] = sample;
    }

    void process(int frames) {
        int count = max(1, in.channels());
        span.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            double x = 0.0;
            for (int c = 0; c < count; ++c) x += in[c][i];
            x /= count;
            bool pressed = write.rose(arm.on() ? 1.0 : record[0][i]);
            if (pressed || (!record.connected() && !recording && used == 0 && abs(x) > 0.00001)) {
                recording = true;
                automatic = !pressed;
                limit = clamp(roundToInt(take.at(i, 0) * sampleRate() * 0.001), 1, tape.size());
                used = 0;
                stride = 1;
                for (auto& v : voices) {
                    v.running = false;
                    v.started = false;
                    v.finished.clear();
                }
            }
            bool complete = recording && (used >= limit || (!automatic && !write.high()));
            if (complete) recording = false;
            if (recording) capture(x);
            span[0][i] = recording ? 0.0 : used / (sampleRate() * 4.0);
            for (int c = 0; c < channels(); ++c) {
                bool trigger = voices[c].edge.rose(play[c][i]);
                if (recording)
                    out[c][i] = x;
                else if (used > 0)
                    playHead(c, i, voices[c], trigger);
            }
        }
        bins.set(idiv(used + stride - 1, stride));
        writing.set(recording);
        duration.set(1000.0 * used / sampleRate());
        head.set(position[0][frames - 1]);
    }

    void panel(Panel& p) {
        p.size(264, 356);
        p.display(10, 34, 244, 98);
        p.knob(take, 32, 163);
        p.knob(start, 82, 163);
        p.knob(length, 132, 163);
        p.knob(tune, 182, 163);
        p.knob(edge, 232, 163);
        p.toggle(arm, 12, 213, 70, 25);
        p.choice(mode, 89, 213, 163, 25);
        p.input(in, 32, 269);
        p.input(record, 82, 269);
        p.input(play, 132, 269);
        p.input(pitch, 182, 269);
        p.input(address, 232, 269);
        p.output(out, 42, 316);
        p.output(position, 102, 316);
        p.output(end, 162, 316);
        p.output(span, 222, 316);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 244, 98, 6);
        double a = start.value();
        double b = min(1.0, a + length.value());
        g.fillStyle(Theme::surface);
        g.fillRect(18 + 228 * a, 59, 228 * (b - a), 62);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(18, 90, 246, 90);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(writing.get() ? Theme::alert : Theme::textMuted);
        if (writing.get())
            g.fillText("REC", 18, 48);
        else if (bins.get() > 0)
            g.fillText("TAKE", 18, 48);
        else
            g.fillText("WAITING FOR AUDIO", 18, 48);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(format("%.1f ms", duration.get()), 246, 48);
        int n = bins.get();
        for (int j = 0; j < n; ++j) {
            double x = (j + 0.5) / n;
            double height = min(28.0, wave[j] * 32.0);
            g.fillStyle(x >= a && x < b ? Theme::accent : Theme::textFaint);
            g.fillRect(18 + 228.0 * j / n, 90 - height, 175.0 / n, 2 * height);
        }
        g.setStroke(Theme::accent, 1);
        g.strokeLine(18 + 228 * a, 59, 18 + 228 * a, 121);
        g.strokeLine(18 + 228 * b, 59, 18 + 228 * b, 121);
        if (!writing.get() && n > 0) {
            double x = 18 + 228 * head.get();
            g.setStroke(Theme::text, 1.5);
            g.strokeLine(x, 56, x, 124);
        }
    }

    bool selecting = false;
    double anchor = 0.0;

    void pointer(const Pointer& p) {
        double x = clamp((p.x() - 18.0) / 228.0, 0.0, 1.0);
        if (p.action() == PointerAction::Press) {
            selecting = p.over(18, 59, 228, 62);
            if (selecting) {
                anchor = x;
                start.edit(x * 100.0);
                length.edit((1.0 - x) * 100.0);
            }
        }
        if (selecting && p.action() == PointerAction::Drag) {
            start.edit(min(anchor, x) * 100.0);
            length.edit(abs(x - anchor) * 100.0);
        }
        if (p.action() == PointerAction::Release) selecting = false;
    }

    void factoryPatches(Patches& p) {
        p.add("Backward glance").set(mode, "back").set(take, 625).set(tune, -5).set(edge, 7);
        p.add("First syllable").set(take, 750).set(length, 12.5).set(tune, 7).set(edge, 4);
        p.add("Slow shuttle")
            .set(mode, "bounce")
            .set(take, 2000)
            .set(start, 18)
            .set(length, 60)
            .set(tune, -12)
            .set(edge, 0);
    }
};

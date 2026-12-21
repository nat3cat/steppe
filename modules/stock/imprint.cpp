// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Overlap-save with up to sixteen partitions. The tail depends only on
// previous input frames, so sum one bin per sample while the next frame
// arrives. Only the first partition has to wait for the frame boundary.
struct Imprint : Module {
    static constexpr ModuleInfo info = {
        .name = "Imprint",
        .id = "com.suppleaudio.rack.imprint",
        .vendor = "Supple Audio",
        .description =
            "Sample a short impulse response and convolve another sound with it while you play.",
        .tags = {"sampler", "convolution", "ir", "cabinet"}};

    Param length =
        milliseconds("Length", 0.1, 40, 20)
            .in("Capture")
            .help(
                "Duration in ms, read at each capture. Drag on the graph to set the next length.");
    Param taper =
        percent("Fade", 20)
            .in("Capture")
            .help("Taper the end of the recording to zero over this fraction, before reversing.");
    Param threshold =
        decibels("Sense", -84, -6, -54)
            .in("Capture")
            .help("Start on the first IR sample above this level unless Grab is connected.");
    Param follow =
        toggle("Follow", false)
            .in("Capture")
            .help("Without Grab, retake on new attacks after 5 ms below Sense. Off learns once.");
    Param reverse = toggle("Reverse", false)
                        .in("Capture")
                        .help("Read the next impulse backwards for a swell before each attack.");
    Param scale = choice("Scale", {"Safe", "Body", "Raw"}, 0)
                      .in("Capture")
                      .help(
                          "Set on capture. Safe limits the sum of absolute taps to unity. Body "
                          "normalizes energy. Raw keeps tap levels. Both cap peak gain at four.");
    Param trim = decibels("Trim", -24, 12, 0)
                     .in("Play")
                     .smoothed(10)
                     .help("Gain after convolution, before blending with Dry.");
    Param mix = percent("Mix", 100)
                    .in("Play")
                    .smoothed(8)
                    .help("Blend the aligned dry signal and the new body.");

    Input in = audioIn("In").help("Signal to filter. Each audio jack averages its voices.");
    Input ir = audioIn("IR").help(
        "Feed a cabinet impulse, a drum hit or a resonator here. A transport restart clears the "
        "capture.");
    Input grab = gateIn("Grab").help(
        "A rise on voice 1 starts a take immediately. Wait until Busy falls for the next.");
    Output out = audioOut("Out").help(
        "Mono convolution. Passes Dry until the first take, then fades between responses.");
    Output dry = audioOut("Dry").help("Aligned input delayed one hop, 128 samples at 48 kHz.");
    Output busy =
        gateOut("Busy").help("High while recording, preparing or fading to the new sound.");
    Output ready = gateOut("Ready").help(
        "1 ms pulse on the first fully changed sample. A silent take leaves the last response "
        "playing.");

    struct Body {
        Buffer<double> re;
        Buffer<double> im;
        Fft result;
        int parts = 0;
        double gain = 1.0;
    };
    Array<Body, 2> bodies;
    Fft inputFrame;
    Fft fragment;
    Buffer<double> previous;
    Buffer<double> realHistory;
    Buffer<double> imagHistory;
    int hop = 0, bins = 0, index = 0, slot = 0;
    int live = 0;
    bool pending = false, switching = false, fading = false;
    Trigger trigger;
    Pulse changed;

    int recorded = 0, count = 0, quiet = 0;
    bool taking = false, backwards = false, armed = true;
    int law = 0;
    double release = 0.0, absolute = 0.0, energy = 0.0, peak = 0.0;
    Array<double, 96> levels;
    SharedArray<double, 96> wave;
    Shared<double> captured;
    Shared<double> progress;
    Shared<bool> silent;

    void prepare() {
        hop = 32;
        while (hop * 375.0 < sampleRate() && hop < 1024) hop *= 2;
        bins = hop + 1;
        inputFrame.prepare(2 * hop);
        fragment.prepare(2 * hop);
        previous.resize(hop);
        realHistory.resize(16 * bins);
        imagHistory.resize(16 * bins);
        for (int k = 0; k < 2; ++k) {
            bodies[k].re.resize(16 * bins);
            bodies[k].im.resize(16 * bins);
            bodies[k].result.prepare(2 * hop);
        }
    }

    double mono(const Input& jack, int i) {
        int n = max(1, jack.channels());
        double sum = 0.0;
        for (int c = 0; c < n; ++c) sum += jack[c][i];
        return sum / n;
    }

    void begin(int i) {
        count = clamp(roundToInt(length.at(i, 0) * sampleRate() * 0.001), 1, hop * 16);
        release = (count - 1) * taper.at(i, 0);
        backwards = reverse.on();
        law = roundToInt(scale.at(i, 0));
        recorded = 0;
        absolute = 0.0;
        energy = 0.0;
        peak = 0.0;
        levels.fill(0.0);
        fragment.clear();
        taking = true;
        silent.set(false);
    }

    void record(Body& next, double x) {
        int left = count - 1 - recorded;
        if (left < release) x *= 0.5 - 0.5 * cos(pi * left / release);
        int at = backwards ? left : recorded;
        int part = idiv(at, hop);
        int offset = at - part * hop;
        fragment.setSample(offset, x);
        absolute += abs(x);
        energy += x * x;
        peak = max(peak, abs(x));
        int bar = idiv(96 * at, count);
        levels[bar] = max(levels[bar], abs(x));
        ++recorded;
        if (recorded < count && offset != (backwards ? 0 : hop - 1)) return;

        fragment.forward();
        for (int k = 0; k < bins; ++k) {
            next.re[part * bins + k] = fragment.real(k);
            next.im[part * bins + k] = fragment.imag(k);
        }
        fragment.clear();
        if (recorded < count) return;
        taking = false;
        if (peak < 1.0e-8) {
            silent.set(true);
            return;
        }
        next.parts = idiv(count + hop - 1, hop);
        next.gain =
            law == 0 ? 1.0 / absolute : min(4.0 / absolute, law == 1 ? 1.0 / sqrt(energy) : 1.0);
        for (int j = 0; j < 96; ++j) wave[j] = levels[j] / peak;
        captured.set(1000.0 * count / sampleRate());
        pending = true;
    }

    void tail(Body& body, int k) {
        double a = 0.0;
        double b = 0.0;
        for (int p = 1; p < body.parts; ++p) {
            int old = (slot + 16 - p) % 16 * bins + k;
            double xr = realHistory[old], xi = imagHistory[old];
            double hr = body.re[p * bins + k], hi = body.im[p * bins + k];
            a += xr * hr - xi * hi;
            b += xr * hi + xi * hr;
        }
        body.result.set(k, a, b);
    }

    void head(Body& body, int k, double xr, double xi) {
        double hr = body.re[k], hi = body.im[k];
        body.result.set(k, body.result.real(k) + xr * hr - xi * hi,
                        body.result.imag(k) + xr * hi + xi * hr);
    }

    void finish() {
        inputFrame.forward();
        for (int k = 0; k < bins; ++k) {
            double xr = inputFrame.real(k), xi = inputFrame.imag(k);
            realHistory[slot * bins + k] = xr;
            imagHistory[slot * bins + k] = xi;
            if (bodies[live].parts > 0) head(bodies[live], k, xr, xi);
            if (switching) head(bodies[1 - live], k, xr, xi);
        }
        slot = (slot + 1) % 16;
        if (bodies[live].parts > 0) bodies[live].result.inverse();
        if (switching) {
            live = 1 - live;
            bodies[live].result.inverse();
        }
        // Each transformation owns its output frame until the next boundary.
        // Prime the new tail for one hop, then blend two complete frames.
        if (fading) changed.fire();
        fading = switching;
        switching = pending;
        pending = false;
    }

    double listen(Body& body, double x, double level) {
        return body.parts == 0 ? x : body.result.sample(hop + index) * body.gain * level;
    }

    void process(int frames) {
        out.setChannels(1);
        dry.setChannels(1);
        busy.setChannels(1);
        ready.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            double key = mono(ir, i);
            bool strike = trigger.rose(grab[0][i]);
            if (!grab.connected()) {
                if (abs(key) >= dbToGain(threshold.at(i, 0))) {
                    strike = armed && (follow.on() || bodies[live].parts == 0);
                    quiet = 0;
                    armed = false;
                } else if (!armed && ++quiet >= 0.005 * sampleRate()) {
                    armed = true;
                }
            }
            if (strike && !taking && !pending && !switching && !fading) begin(i);
            if (taking) record(bodies[1 - live], key);
            double x = mono(in, i);
            double delayed = previous[index];
            inputFrame.setSample(index, delayed);
            inputFrame.setSample(hop + index, x);
            previous[index] = x;

            double level = dbToGain(trim.at(i, 0));
            double wet = listen(bodies[live], delayed, level);
            if (fading)
                wet = lerp(listen(bodies[1 - live], delayed, level), wet, (index + 1.0) / hop);
            out[0][i] = lerp(delayed, wet, mix.at(i, 0));
            dry[0][i] = delayed;
            busy[0][i] = taking || pending || switching || fading ? 1.0 : 0.0;
            ready[0][i] = changed.next();

            if (bodies[live].parts > 0) tail(bodies[live], index);
            if (switching) tail(bodies[1 - live], index);
            ++index;
            if (index == hop) {
                if (bodies[live].parts > 0) tail(bodies[live], hop);
                if (switching) tail(bodies[1 - live], hop);
                finish();
                index = 0;
            }
        }
        progress.set(taking ? 1.0 * recorded / count : 0.0);
    }

    void panel(Panel& p) {
        p.size(272, 358);
        p.display(10, 34, 252, 98);
        p.knob(length, 32, 163);
        p.knob(taper, 84, 163);
        p.knob(threshold, 136, 163);
        p.knob(trim, 188, 163);
        p.knob(mix, 240, 163);
        p.toggle(follow, 11, 210, 62, 24);
        p.toggle(reverse, 80, 210, 69, 24);
        p.choice(scale, 156, 210, 104, 24);
        p.input(in, 56, 264);
        p.input(ir, 136, 264);
        p.input(grab, 216, 264);
        p.output(out, 42, 316);
        p.output(dry, 104, 316);
        p.output(busy, 168, 316);
        p.output(ready, 230, 316);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 252, 98, 6);
        double ms = captured.get();
        double next = length.value() / 40.0;
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(progress.get() > 0.0 ? Theme::alert : Theme::textMuted);
        if (progress.get() > 0.0)
            g.fillText("CAPTURING", 18, 48);
        else if (silent.get())
            g.fillText("SILENT TAKE", 18, 48);
        else if (ms > 0.0)
            g.fillText(format("IR %.1f ms", ms), 18, 48);
        else
            g.fillText("WAITING FOR IR", 18, 48);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(format("Next %.1f ms", next * 40.0), 254, 48);
        g.fillStyle(Theme::surface);
        g.fillRect(18, 60, 236 * next, 60);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(18, 90, 254, 90);
        if (ms > 0.0) {
            g.fillStyle(Theme::accent);
            for (int j = 0; j < 96; ++j) {
                double h = 28 * wave[j];
                if (h > 0.0)
                    g.fillRect(18 + 236 * (ms / 40.0) * j / 96.0, 90 - h, max(1.0, 2.2 * ms / 40.0),
                               2 * h);
            }
        }
        g.setStroke(Theme::accent, 1);
        g.strokeLine(18 + 236 * next, 59, 18 + 236 * next, 122);
    }
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)
            length.edit(clamp((p.x() - 18.0) * 40.0 / 236.0, 0.1, 40.0));
    }
    void factoryPatches(Patches& p) {
        p.add("Cabinet").set(length, 38).set(taper, 25).set(scale, "body");
        p.add("Changing drum").set(length, 14).set(follow, 1).set(scale, "body").set(mix, 68);
        p.add("Before the strike")
            .set(length, 40)
            .set(reverse, 1)
            .set(taper, 45)
            .set(scale, "body");
    }
};

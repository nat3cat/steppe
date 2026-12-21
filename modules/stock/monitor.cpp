// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// The acquisition runs at the rack rate. Two extrema per column preserve
// narrow gates at slow sweep speeds. X/Y uses a synchronous pair instead.
struct Monitor : Module {
    static constexpr ModuleInfo info = {
        .name = "Trace Scope",
        .id = "com.suppleaudio.rack.monitor",
        .vendor = "Supple Audio",
        .description = "Compare two waveforms, plot a transfer curve or sync a sweep to a gate.",
        .tags = {"analysis", "oscilloscope", "utility", "xy"}};

    Param time = milliseconds("Sweep", 1, 10000, 20)
                     .curved(Curve::Log)
                     .help(
                         "Time across the screen. Scroll over the trace to zoom. Changes take "
                         "effect at the next sweep.");
    Param range = continuous("Range", 0.01, 16, 1)
                      .curved(Curve::Log)
                      .help("Magnitude at the screen edge. Affects only the drawing.");
    Param level = continuous("Edge", -8, 8, 0)
                      .help(
                          "Start on a rising crossing of X. Drag vertically in the display to set "
                          "the threshold.");
    Param channel =
        integer("Voice", 1, 16, 1)
            .help("Voice to display and trigger from. Mono inputs appear at every position.");
    Param xy = toggle("X / Y", false)
                   .help("Plot Y against X to see phase differences, waveshaping and orbits.");
    Param hold = toggle("Hold", false)
                     .help("Freeze the display. The through signal and sweep clock keep running.");
    Input in = audioIn("X").help(
        "First trace, audio or CV. Also feeds the through output at original width.");
    Input y = audioIn("Y").help("Second trace, drawn in a second color.");
    Input sync = gateIn("Sync").help(
        "Wait for a rising edge to start each sweep instead of auto-triggering on X.");
    Output out = audioOut("Thru").help("Exact X signal, independent of the display.");
    Output start = gateOut("Start").help(
        "One millisecond at each sweep start. Without Sync, a missing crossing times out after 40 "
        "ms or one sweep.");

    SharedArray<double, 192> xLow, xHigh, yLow, yHigh, traceX, traceY;
    Shared<int> cursor, columns;
    Shared<bool> second;
    int position = 0, span = 0, idle = 0, prev = -1;
    double previous = 0;
    Trigger edge;
    Pulse tick;

    void process(int frames) {
        const int width = max(1, in.channels());
        out.setChannels(width);
        start.setChannels(1);
        for (int c = 0; c < width; ++c)
            for (int i = 0; i < frames; ++i) out[c][i] = in[c][i];
        for (int i = 0; i < frames; ++i) {
            const int c = roundToInt(channel.at(i, 0)) - 1;
            const double a = in[c][i], b = y[c][i];
            const double d = a - level.at(i, 0);
            const bool rise = edge.rose(sync[c][i]);
            const bool cross = previous <= 0.0 && d > 0.0;
            previous = d;
            if (position >= span) {
                const int length = max(2, roundToInt(time.at(i, 0) * 0.001 * sampleRate()));
                if (sync.connected()
                        ? rise
                        : (cross || idle >= min(length, roundToInt(0.04 * sampleRate())))) {
                    position = 0;
                    span = length;
                    prev = -1;
                    idle = 0;
                    tick.fire();
                } else if (!sync.connected())
                    ++idle;
            }
            start[0][i] = tick.next();
            if (position < span) {
                if (!hold.on()) {
                    const int count = min(192, span);
                    const int n = floorToInt(1.0 * position * count / span);
                    if (n != prev) {
                        xLow[n] = a;
                        xHigh[n] = a;
                        yLow[n] = b;
                        yHigh[n] = b;
                    } else {
                        xLow[n] = min(xLow[n], a);
                        xHigh[n] = max(xHigh[n], a);
                        yLow[n] = min(yLow[n], b);
                        yHigh[n] = max(yHigh[n], b);
                    }
                    traceX[n] = a;
                    traceY[n] = b;
                    prev = n;
                    cursor.set(n);
                    columns.set(count);
                    second.set(y.connected());
                } else
                    prev = -1;
                ++position;
            }
        }
    }
    void panel(Panel& p) {
        p.size(242, 326);
        p.display(8, 32, 226, 140);
        p.knob(time, 34, 197);
        p.knob(range, 92, 197);
        p.knob(level, 150, 197);
        p.knob(channel, 208, 197);
        p.toggle(xy, 10, 236, 108, 22);
        p.toggle(hold, 124, 236, 108, 22);
        p.input(in, 26, 283);
        p.input(y, 72, 283);
        p.input(sync, 118, 283);
        p.output(out, 170, 283);
        p.output(start, 216, 283);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 226, 140, 5);
        g.save();
        g.clip(10, 34, 222, 118);
        for (int k = -4; k <= 4; ++k) {
            g.setStroke(k == 0 ? Theme::lineLit : Theme::line, 0.8);
            g.strokeLine(121 + k * 27, 34, 121 + k * 27, 152);
            if (abs(k) <= 2) g.strokeLine(10, 93 + k * 28, 232, 93 + k * 28);
        }
        const double gain = 56.0 / range.value();
        const int count = max(2, columns.get());
        const double dx = 216.0 / (count - 1);
        if (xy.on()) {
            g.setStroke(Theme::accent, 1.25);
            g.beginPath();
            for (int k = 0; k < count; ++k) {
                const double xx = 121 + gain * traceX[k], yy = 93 - gain * traceY[k];
                if (k == 0)
                    g.moveTo(xx, yy);
                else if (k != cursor.get() + 1)
                    g.lineTo(xx, yy);
                else
                    g.moveTo(xx, yy);
            }
            g.stroke();
            g.fillStyle(Theme::modulation);
            g.fillCircle(121 + gain * traceX[cursor.get()], 93 - gain * traceY[cursor.get()], 2.5);
        } else {
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(13 + dx * cursor.get(), 34, 13 + dx * cursor.get(), 152);
            g.fillStyle(Theme::alert);
            g.fillRect(10, 92 - level.value() * gain, 8, 2);
            for (int t = second.get() ? 1 : 0; t >= 0; --t) {
                g.setStroke(t == 0 ? Theme::accent : Theme::modulation, 1.3);
                g.beginPath();
                for (int k = 0; k < count; ++k) {
                    const double xx = 13 + dx * k;
                    const double top = 93 - gain * (t == 0 ? xHigh[k] : yHigh[k]);
                    const double bottom = 93 - gain * (t == 0 ? xLow[k] : yLow[k]);
                    if (k == 0 || k == cursor.get() + 1)
                        g.moveTo(xx, top);
                    else
                        g.lineTo(xx, top);
                    g.lineTo(xx, bottom);
                }
                g.stroke();
            }
        }
        g.restore();
        g.monoFont(10);
        g.fillStyle(Theme::accent);
        g.fillText(format("X %+.3f", traceX[cursor.get()]), 14, 165);
        if (second.get()) {
            g.fillStyle(Theme::modulation);
            g.fillText(format("Y %+.3f", traceY[cursor.get()]), 88, 165);
        }
        g.fillStyle(hold.on() ? Theme::alert : Theme::textMuted);
        g.textAlign(TextAlign::Right);
        if (hold.on())
            g.fillText("HOLD", 226, 165);
        else
            g.fillText(time.text(), 226, 165);
    }
    bool drag = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) drag = p.over(8, 32, 226, 140);
        if (p.action() == PointerAction::Wheel && p.over(8, 32, 226, 140))
            time.edit(time.value() * exp2(-p.wheel() * 0.25));
        if (drag && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            level.edit((93 - p.y()) * range.value() / 56.0);
        if (p.action() == PointerAction::Release) drag = false;
    }
    void factoryPatches(Patches& p) {
        p.add("Transfer curve").set(xy, 1).set(time, 8);
        p.add("Slow motion").set(time, 4000);
        p.add("Gate detail").set(level, 0.5).set(time, 5);
    }
};

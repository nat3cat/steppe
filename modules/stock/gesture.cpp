// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Keep a control-rate curve and its exact duration in audio frames. The
// final, possibly short interval also has an endpoint, even on a quick tap.
struct Track {
    Buffer<double> points;
    double last = 0.0;

    void write(int frame, int stride, double x) {
        if (imod(frame, stride) == 0) points[idiv(frame, stride)] = x;
        last = x;
    }

    double read(int frames, int stride, double time) {
        const int k = idiv(floorToInt(time), stride);
        const int first = k * stride;
        const int next = first + stride;
        if (next < frames) return lerp(points[k], points[k + 1], (time - first) / stride);
        if (time >= frames - 1.0) return last;
        return lerp(points[k], last, (time - first) / (frames - 1.0 - first));
    }
};

struct GestureTape : Module {
    static constexpr ModuleInfo info = {
        .name = "Gesture Tape",
        .id = "com.suppleaudio.rack.gesture",
        .vendor = "Supple Audio",
        .description =
            "Record two CV gestures together, then loop, reverse or scrub them by phase.",
        .tags = {"controller", "recorder", "loop", "modulation"}};

    Param arm = toggle("Record", false)
                    .help(
                        "Record up to 16 seconds while on. Switch off to play. A transport restart "
                        "clears the take.");
    Param speed =
        percent("Speed", 100, -200, 200)
            .help("Playback rate. Negative runs backwards, zero holds the current point.");
    Param play = choice("Play", {"Loop", "Bounce", "Once"}, 0)
                     .help(
                         "Loop wraps, Bounce turns around at each end and Once holds the last "
                         "point until Reset.");
    Param join = percent("Join", 5, 0, 40)
                     .activeWhen(play, {"Loop"})
                     .help(
                         "Fade the last part of a loop back to its first point. Zero preserves the "
                         "original ending.");

    Input xIn = cvIn("X In").help(
        "First control to record at about 250 points per second. Try Vector Pad X.");
    Input yIn = cvIn("Y In").help("Second control recorded in sync with X. Try Vector Pad Y.");
    Input record = gateIn("Rec").help(
        "High records a new pair per channel. The falling edge starts playback. Try Vector Pad "
        "Gate.");
    Input reset =
        gateIn("Reset").help("Restart the take from the beginning, or the end at negative speed.");
    Input scan = phaseIn("Scan").help(
        "Direct read position, 0 to 1. Overrides playback speed, direction and Join.");
    Output x = cvOut("X").help("Recorded X, or live X In while recording or empty.");
    Output y = cvOut("Y").help("Recorded Y, or live Y In while recording or empty.");
    Output phase = phaseOut("Phase").help(
        "Read position from 0 to 1. While recording, fraction of available time used.");
    Output end =
        gateOut("End").help("A 1 ms pulse at each wrap, turn or stop during internal playback.");

    struct Take {
        Trigger capture;
        Trigger rewind;
        Pulse done;
        Track east;
        Track north;
        int frames = 0;
        double cursor = 0.0;
        bool writing = false;
        bool back = false;
        bool resting = false;
    };
    Array<Take, 16> take;
    int stride = 1;
    int capacity = 1;
    SharedArray<double, 112> lineX;
    SharedArray<double, 112> lineY;
    Shared<double> readHead;
    Shared<double> seconds;
    Shared<bool> recording;
    int dot = 0;

    void prepare() {
        stride = max(1, roundToInt(sampleRate() / 250.0));
        capacity = roundToInt(sampleRate() * 16.0);
        const int count = idiv(capacity - 1, stride) + 1;
        for (int c = 0; c < 16; ++c) {
            take[c].east.points.resize(count);
            take[c].north.points.resize(count);
        }
    }

    void rewindToStart(Take& t, double rate) {
        t.cursor = rate < 0.0 ? max(0, t.frames - 1) : 0;
        t.resting = false;
        t.back = false;
        t.done.clear();
    }

    void advance(Take& t, double rate, int mode) {
        if (mode != 2) t.resting = false;
        if (mode != 1) t.back = false;
        if (rate == 0.0 || t.frames < 2 || t.resting) return;
        const double edge = t.frames - 1.0;
        const double next = t.cursor + (t.back && mode == 1 ? -rate : rate);
        if (mode == 0) {
            if (next < 0.0 || next >= t.frames) t.done.fire();
            t.cursor = next - t.frames * floor(next / t.frames);
        } else if (next >= 0.0 && next <= edge) {
            t.cursor = next;
        } else {
            t.done.fire();
            if (mode == 1) {
                // A two-frame take at double speed may cross both ends.
                const double folded = next - 2.0 * edge * floor(next / (2.0 * edge));
                t.cursor = edge - abs(folded - edge);
                if (next >= -edge && next <= 2.0 * edge) t.back = !t.back;
            } else {
                t.cursor = clamp(next, 0.0, edge);
                t.resting = true;
            }
        }
    }

    // Refresh one point at a time, only while the recorded shape changes.
    void preview(Take& t) {
        if (dot >= 112 || t.frames == 0) return;
        const double at = dot * (t.frames - 1.0) / 111.0;
        lineX[dot] = t.east.read(t.frames, stride, at);
        lineY[dot] = t.north.read(t.frames, stride, at);
        ++dot;
        if (dot == 112 && t.writing) dot = 0;
    }

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            Take& t = take[c];
            for (int i = 0; i < frames; ++i) {
                const double rate = speed.at(i, c);
                const bool restart = t.rewind.rose(reset[c][i]);
                if (t.capture.rose(arm.on() ? 1.0 : record[c][i])) {
                    t.frames = 0;
                    t.writing = true;
                    t.done.clear();
                    if (c == 0) dot = 0;
                }
                if (t.writing && (!t.capture.high() || t.frames >= capacity)) {
                    t.writing = false;
                    rewindToStart(t, rate);
                    if (c == 0) dot = 0;
                }
                const double a = xIn[c][i];
                const double b = yIn[c][i];
                if (t.writing || t.frames == 0) {
                    if (t.writing) {
                        t.east.write(t.frames, stride, a);
                        t.north.write(t.frames, stride, b);
                        ++t.frames;
                    }
                    x[c][i] = a;
                    y[c][i] = b;
                    phase[c][i] = t.frames * 1.0 / capacity;
                    end[c][i] = 0.0;
                } else {
                    if (restart) rewindToStart(t, rate);
                    const int mode = roundToInt(play.at(i, c));
                    const double last = t.frames - 1.0;
                    const bool external = scan.connected();
                    const double pos =
                        external ? last * clamp(scan[c][i], 0.0, 1.0) : min(last, t.cursor);
                    const double part = pos / max(1.0, last);
                    const double tail = mode == 0 && !external ? join.at(i, c) : 0.0;
                    const double f = tail > 0.0 ? clamp((part + tail - 1.0) / tail, 0.0, 1.0) : 0.0;
                    const double fade = f * f * (3.0 - 2.0 * f);
                    x[c][i] = lerp(t.east.read(t.frames, stride, pos), t.east.points[0], fade);
                    y[c][i] = lerp(t.north.read(t.frames, stride, pos), t.north.points[0], fade);
                    phase[c][i] = part;
                    end[c][i] = t.done.next();
                    if (!external) advance(t, rate, mode);
                }
                if (c == 0) preview(t);
            }
        }
        readHead.set(phase[0][frames - 1]);
        seconds.set(take[0].frames / sampleRate());
        recording.set(take[0].writing);
    }

    void factoryPatches(Patches& p) {
        p.add("Half Speed").set(speed, 50).set(play, "bounce");
        p.add("Backspin").set(speed, -150).set(join, 12);
        p.add("One Pass").set(play, "once");
    }

    void panel(Panel& p) {
        p.size(244, 336);
        p.display(8, 32, 228, 100);
        p.toggle(arm, 12, 146, 78, 24);
        p.knob(speed, 132, 158);
        p.knob(join, 206, 158);
        p.choice(play, 10, 201, 224, 22);
        p.input(xIn, 26, 249);
        p.input(yIn, 74, 249);
        p.input(record, 122, 249);
        p.input(reset, 170, 249);
        p.input(scan, 218, 249);
        p.output(x, 50, 298);
        p.output(y, 98, 298);
        p.output(phase, 146, 298);
        p.output(end, 194, 298);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 228, 100, Theme::ground, Theme::recess);
        g.boldFont(9);
        g.align(TextAlign::Left, TextBaseline::Middle);
        const bool live = recording.get() || (arm.on() && seconds.get() == 0.0);
        g.fillStyle(live ? Theme::alert : Theme::textMuted);
        g.fillCircle(20, 45, 3);
        g.fillText(live ? "RECORD" : seconds.get() > 0.0 ? "TAKE" : "LIVE", 30, 45);
        g.monoFont(10);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(Theme::text);
        g.fillText(format("%.2f s", seconds.get()), 225, 45);
        g.setStroke(Theme::line, 1);
        g.strokeLine(18, 71, 226, 71);
        g.strokeLine(18, 107, 226, 107);
        if (seconds.get() <= 0.0) {
            g.fillStyle(Theme::textMuted);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.fillText("Hold Rec to capture X + Y", 122, 89);
            return;
        }
        for (int lane = 0; lane < 2; ++lane) {
            g.setStroke(lane == 0 ? Theme::accent : Theme::modulation, 1.6);
            g.beginPath();
            for (int k = 0; k < 112; ++k) {
                const double v = lane == 0 ? lineX[k] : lineY[k];
                const double px = 18.0 + 208.0 * k / 111.0;
                const double py = 71.0 + 36.0 * lane - 15.0 * clamp(v, -1.0, 1.0);
                if (k == 0)
                    g.moveTo(px, py);
                else
                    g.lineTo(px, py);
            }
            g.stroke();
        }
        // The trace follows the take's length. During capture the head is
        // at its right edge and a separate bar shows used recording time.
        if (live) {
            g.fillStyle(Theme::raised);
            g.fillRoundRect(86, 43, 74, 4, 2);
            g.fillStyle(Theme::alert);
            g.fillRect(86, 43, 74 * readHead.get(), 4);
        }
        const double head = live ? 226.0 : 18.0 + 208.0 * readHead.get();
        g.setStroke(live ? Theme::alert : Theme::text, 1.5);
        g.strokeLine(head, 55, head, 125);
    }
};

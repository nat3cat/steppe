// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Walk : Module {
    static constexpr ModuleInfo info = {.name = "Guided Walk",
                                        .id = "com.suppleaudio.rack.walk",
                                        .vendor = "Supple Audio",
                                        .description =
                                            "Improvise between two notes, steering each step while "
                                            "landing exactly on the chosen goal.",
                                        .tags = {"generative", "random", "melody", "song"}};

    Param from = integer("A", -12, 12, 0)
                     .in("Journey")
                     .help(
                         "Starting note in semitones above Root. Drag the left half of the graph "
                         "to move A.");
    Param to = integer("B", -12, 12, 7)
                   .in("Journey")
                   .help("Destination in semitones above Root. Drag the right half to move B.");
    Param length =
        integer("Steps", 2, 64, 16)
            .in("Journey")
            .help("Number of clock steps including both endpoints, read at the start of a walk.");
    Param shuttle = toggle("Return", true)
                        .in("Journey")
                        .help(
                            "Travel back from B to A on alternate walks. Without Return, each one "
                            "starts at A.");
    Param room =
        integer("Room", 0, 12, 6)
            .in("Motion")
            .help("Extra semitones allowed above and below the two endpoints, read at departure.");
    Param leap = integer("Leap", 1, 12, 3)
                     .in("Motion")
                     .help(
                         "Largest step in semitones. Raised at departure only as far as needed to "
                         "reach the goal in time.");
    Param pull = percent("Pull", 34)
                     .in("Motion")
                     .help(
                         "Pull toward a straight path. At 100 percent there is no random drift, "
                         "but Steer still works.");
    Input clock =
        gateIn("Clock").help("Take one step on a rise, or play song eighths without a cable.");
    Input reset = gateIn("Reset").help(
        "Restart the random stream and play A on the next clock, including a simultaneous one.");
    Input root = pitchIn("Root").help(
        "Base pitch for both endpoints, latched at departure. Defaults to C4.");
    Input steer = cvIn("Steer").help(
        "Nudge the next step down or up. At -1 or 1 take the lowest or highest reachable note.");
    Output pitch = pitchOut("Pitch").help("Current note in octaves from C4.");
    Output gate = gateOut("Gate").help("High for the clock gate on each note.");
    Output velocity =
        unipolarOut("Vel").help("Larger steps sound stronger. Both endpoints are accented.");
    Output target =
        pitchOut("Target").help("Destination note in octaves from C4, held throughout the walk.");
    Output offset = cvOut("Offset").help(
        "Distance above or below the straight route as bipolar CV. One octave reaches full scale.");
    Output progress =
        unipolarOut("Place").help("Position in this walk from departure at 0 to arrival at 1.");
    Output start = gateOut("Start").help("A 1 ms pulse on departure.");
    Output land = gateOut("Land").help("A 1 ms pulse exactly on the destination note.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Pulse leaves;
        Pulse arrives;
        Random random;
        int step = -1;
        int count = 0;
        int origin = 0;
        int goal = 0;
        int margin = 0;
        int jump = 1;
        int note = 0;
        bool back = false;
        double base = 0.0;
        double force = 0.0;
        double place = 0.0;
        double delta = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<int, 64> trail;
    Shared<int> drawn;
    Shared<int> span;
    Shared<bool> backwards;
    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].random.seed(seed() ^ (7211 * c));
    }
    void depart(Voice& v, int i, int c) {
        v.back = v.step >= 0 && shuttle.on() && !v.back;
        v.step = 0;
        v.count = roundToInt(length.at(i, c));
        int a = roundToInt(from.at(i, c));
        int b = roundToInt(to.at(i, c));
        v.origin = v.back ? b : a;
        v.goal = v.back ? a : b;
        v.margin = roundToInt(room.at(i, c));
        int necessary = ceilToInt(abs(b - a) / (v.count - 1.0));
        v.jump = max(necessary, roundToInt(leap.at(i, c)));
        v.note = v.origin;
        v.base = root[c][i];
        v.place = 0.0;
        v.delta = 0.0;
        v.force = 0.94;
        v.leaves.fire();
        if (c == 0) {
            span.set(v.count);
            backwards.set(v.back);
        }
    }
    void move(Voice& v, int i, int c) {
        ++v.step;
        v.place = v.step / (v.count - 1.0);
        double line = lerp(v.origin, v.goal, v.place);
        // Intersect the possible next notes with those from which the
        // remaining number of leaps still suffices. The last interval is a point.
        int radius = (v.count - 1 - v.step) * v.jump;
        int low = max(max(v.note - v.jump, min(v.origin, v.goal) - v.margin), v.goal - radius);
        int high = min(min(v.note + v.jump, max(v.origin, v.goal) + v.margin), v.goal + radius);
        double toward = pull.at(i, c);
        double noise = v.random.bipolar();
        double wander = v.note + noise * (v.jump + 0.5);
        double aim = clamp(lerp(wander, line, toward), 1.0 * low, 1.0 * high);
        double tilt = clamp(steer[c][i], -1.0, 1.0);
        int next = roundToInt(lerp(aim, tilt > 0.0 ? high : low, abs(tilt)));
        v.force = 0.54 + 0.32 * abs(next - v.note) / v.jump;
        v.note = next;
        v.delta = clamp((v.note - line) / 12.0, -1.0, 1.0);
        if (radius == 0) {
            v.arrives.fire();
            v.force = 1.0;
        }
    }

    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 2.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.rewind.rose(reset[c][i])) {
                    v.step = -1;
                    v.force = 0.0;
                    v.leaves.clear();
                    v.arrives.clear();
                    v.random.seed(seed() ^ (7211 * c));
                    if (c == 0) drawn.set(0);
                }
                double clockLevel = clock[c][i];
                if (song) {
                    // Round sub-frame residue at exact boundaries. A locate only
                    // starts a step if its first frame crosses the song grid.
                    double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    double ticks = beat * 2.0 + 1.0e-10;
                    double phase = ticks - floor(ticks);
                    clockLevel =
                        phase < stepPerFrame || (v.edge.high() && phase < 0.65) ? 1.0 : 0.0;
                }
                if (v.edge.rose(clockLevel)) {
                    if (v.step < 0 || v.step + 1 >= v.count)
                        depart(v, i, c);
                    else
                        move(v, i, c);
                    if (c == 0) {
                        trail[v.step] = v.note;
                        drawn.set(v.step + 1);
                    }
                }
                pitch[c][i] = v.base + v.note / 12.0;
                gate[c][i] = v.step >= 0 && v.edge.high() ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                target[c][i] = v.base + v.goal / 12.0;
                offset[c][i] = v.delta;
                progress[c][i] = v.place;
                start[c][i] = v.leaves.next();
                land[c][i] = v.arrives.next();
            }
        }
    }
    void panel(Panel& p) {
        p.size(336, 374);
        p.display(8, 32, 320, 130);
        p.knob(from, 38, 191);
        p.knob(to, 111, 191);
        p.knob(length, 184, 191);
        p.toggle(shuttle, 237, 180, 80, 22);
        p.knob(room, 38, 255);
        p.knob(leap, 90, 255);
        p.knob(pull, 142, 255);
        p.input(clock, 185, 255);
        p.input(reset, 225, 255);
        p.input(root, 265, 255);
        p.input(steer, 305, 255);
        p.output(pitch, 28, 330);
        p.output(gate, 68, 330);
        p.output(velocity, 108, 330);
        p.output(target, 148, 330);
        p.output(offset, 188, 330);
        p.output(progress, 228, 330);
        p.output(start, 268, 330);
        p.output(land, 308, 330);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 320, 130, 6);
        int a = from.index();
        int b = to.index();
        int top = max(a, b) + room.index();
        int bottom = min(a, b) - room.index();
        // Shade only pitches that satisfy both the outgoing and remaining leap limits.
        int steps = length.index() - 1;
        int jump = max(leap.index(), ceilToInt(1.0 * abs(b - a) / steps));
        g.fillStyle(Theme::raised);
        g.beginPath();
        for (int k = 0; k <= steps; ++k) {
            int upper = min(top, min(a + k * jump, b + (steps - k) * jump));
            double x = 19 + 298.0 * k / steps;
            if (k == 0)
                g.moveTo(x, 97 - 2.4 * upper);
            else
                g.lineTo(x, 97 - 2.4 * upper);
        }
        for (int k = steps; k >= 0; --k) {
            int lower = max(bottom, max(a - k * jump, b - (steps - k) * jump));
            g.lineTo(19 + 298.0 * k / steps, 97 - 2.4 * lower);
        }
        g.closePath();
        g.fill();
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(19, 97, 317, 97);
        g.setStroke(Theme::textMuted, 1.2);
        g.strokeLine(19, 97 - a * 2.4, 317, 97 - b * 2.4);
        int n = drawn.get();
        if (n > 0) {
            g.setStroke(Theme::modulation, 2);
            double head = 19.0;
            g.beginPath();
            for (int k = 0; k < n; ++k) {
                double travel = 298.0 * k / max(1, span.get() - 1);
                head = backwards.get() ? 317 - travel : 19 + travel;
                double y = 97 - 2.4 * trail[k];
                if (k == 0)
                    g.moveTo(head, y);
                else
                    g.lineTo(head, y);
            }
            g.stroke();
            g.fillStyle(Theme::accent);
            g.fillCircle(head, 97 - 2.4 * trail[n - 1], 4.5);
        }
        g.setStroke(Theme::accent2, 2);
        g.strokeCircle(19, 97 - a * 2.4, 6);
        g.strokeCircle(317, 97 - b * 2.4, 6);
        g.fillStyle(Theme::text);
        g.boldFont(10);
        g.fillText("A", 16, 97 - a * 2.4 - 11);
        g.fillText("B", 314, 97 - b * 2.4 - 11);
    }
    int dragging = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) dragging = 0;
        if (p.action() == PointerAction::Press && p.over(8, 32, 320, 130))
            dragging = p.x() < 168 ? 1 : 2;
        if (p.action() != PointerAction::Press && p.action() != PointerAction::Drag) return;
        int key = clamp(roundToInt((97 - p.y()) / 2.4), -12, 12);
        if (dragging == 1) from.edit(key);
        if (dragging == 2) to.edit(key);
    }
    void factoryPatches(Patches& p) {
        p.add("Long bridge")
            .set(from, -12)
            .set(to, 12)
            .set(length, 64)
            .set(leap, 2)
            .set(room, 8)
            .set(pull, 14);
        p.add("Almost home")
            .set(from, 0)
            .set(to, 0)
            .set(length, 12)
            .set(room, 7)
            .set(leap, 5)
            .set(pull, 8);
        p.add("Staircase").set(from, -7).set(to, 7).set(length, 8).set(pull, 100);
    }
};

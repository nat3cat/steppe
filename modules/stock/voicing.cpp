// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct VoiceLead : Module {
    static constexpr ModuleInfo info = {
        .name = "Voice Lead",
        .id = "com.suppleaudio.rack.voicing",
        .vendor = "Supple Audio",
        .description =
            "Find smooth inversions by keeping common tones and moving the other parts together.",
        .tags = {"pitch", "chord", "inversion", "harmony"}};

    Param shape = choice("Shape", {"Close", "Drop 2", "Low bass", "Open"}, 0)
                      .in("Spacing")
                      .help(
                          "Keep the chord close, drop the second highest or bass an octave, or "
                          "lift alternate notes.");
    Param aim = choice("Aim", {"Centre", "Bass", "Top"}, 0)
                    .in("Spacing")
                    .help("Which part of the chord to draw towards Guide.");
    Param centre = integer("Offset", -24, 24, 0)
                       .in("Spacing")
                       .help("Move the target register by this many semitones from Guide.");
    Param follow =
        percent("Memory", 85)
            .in("Motion")
            .help("Balance the target register against small moves from the preceding voicing.");
    Param tie = toggle("Tie", true)
                    .in("Motion")
                    .help(
                        "Sustain common tones when the chord changes under held gates. Moves under "
                        "half a semitone can glide.");

    Input chord =
        pitchIn("Chord").help("One pitch per channel in any order. Defaults to C major seven.");
    Input active = gateIn("Active").normal(1.0).help(
        "Which notes to include. Open takes all. Held notes fill the lowest output channels "
        "first.");
    Input touch = unipolarIn("Touch").normal(0.8).help(
        "Velocity travels with each incoming tone. Normally 0.8.");
    Input guide = pitchIn("Guide").help(
        "Steer the register from a melody or bass line. First channel in octaves from C4.");
    Input strike = gateIn("Strike").help(
        "Voice on this mono gate and hold to its fall. Leave open to follow live chord changes.");
    Input reset = gateIn("Reset").help(
        "Forget the previous voicing on the next rise. A simultaneous Strike uses Guide alone.");
    Output pitch = pitchOut("Pitch").help("Voices from bass to treble, in octaves from C4.");
    Output gate = gateOut("Gate").help(
        "One gate per part, leaving a one-frame gap to rearticulate a held voice.");
    Output velocity = unipolarOut("Vel").help("Strength of each attack, retained while tied.");
    Output bass = pitchOut("Bass").help("Lowest sounding pitch on a separate mono cable.");
    Output top = pitchOut("Top").help("Highest sounding pitch on a separate mono cable.");
    Output motion = cvOut("Move").help("Last move of each part in octaves, limited to -1 to 1.");

    struct Shape {
        Array<double, 16> note;
        Array<int, 16> source;
        int size = 0;

        void insert(double x, int from) {
            // Octave doubles remain separate voices, even after spreading a chord.
            for (int k = 0; k < size; ++k)
                if (abs(x - note[k]) < 1.0e-9) x += 1.0;
            int pos = size;
            while (pos > 0 && x < note[pos - 1]) {
                note[pos] = note[pos - 1];
                source[pos] = source[pos - 1];
                --pos;
            }
            note[pos] = x;
            source[pos] = from;
            ++size;
        }
    };
    struct Voice {
        Trigger held;
        double raw = 0.0;
        bool included = false;
        double note = 0.0;
        double attack = 0.0;
        double level = 0.0;
        double travel = 0.0;
        bool open = false;
    };
    Array<Voice, 16> part;
    Trigger play;
    Trigger clear;
    int history = 0;
    int sounding = 0;
    int width = 0;
    int lastShape = -1;
    int lastAim = -1;
    double target = 0.0;
    double memory = 0.0;
    double bottom = 0.0;
    double highest = 0.0;
    SharedArray<double, 16> path;
    SharedArray<double, 16> destination;
    Shared<int> shown;

    double inputNote(int c, int i) {
        if (chord.connected()) return chord[c][i];
        if (c == 0) return 0.0;
        if (c == 1) return 4.0 / 12.0;
        return c == 2 ? 7.0 / 12.0 : 11.0 / 12.0;
    }

    void arrange(int i) {
        Array<double, 16> sorted;
        Array<int, 16> source;
        int count = 0;
        for (int c = 0; c < width; ++c) {
            if (!part[c].included) continue;
            const double value = part[c].raw;
            const double pc = value - floor(value + 1.0e-9);
            int j = count;
            while (j > 0 && pc < sorted[j - 1]) {
                sorted[j] = sorted[j - 1];
                source[j] = source[j - 1];
                --j;
            }
            sorted[j] = pc;
            source[j] = c;
            ++count;
        }
        sounding = count;
        if (count == 0) return;

        // For each inversion solve the register shift as a least-squares fit.
        // Its rounded optimum and neighbours also let exact common tones win a close call.
        const int common = min(history, count);
        const double weight = common > 0 ? min(0.99, memory) : 0.0;
        double best = 1.0e12;
        Shape chosen;
        for (int turn = 0; turn < count; ++turn) {
            Shape candidate;
            for (int j = 0; j < count; ++j) {
                const int k = imod(turn + j, count);
                double x = sorted[k] + (k < turn ? 1.0 : 0.0);
                if (lastShape == 1 && count > 2 && j == count - 2) x -= 1.0;
                if (lastShape == 2 && count > 1 && j == 0) x -= 1.0;
                if (lastShape == 3 && j % 2 == 1) x += 1.0;
                candidate.insert(x, source[k]);
            }
            double anchor = 0.0;
            for (int j = 0; j < count; ++j) anchor += candidate.note[j];
            anchor /= count;
            if (lastAim == 1) anchor = candidate.note[0];
            if (lastAim == 2) anchor = candidate.note[count - 1];
            double drift = 0.0;
            for (int j = 0; j < common; ++j) drift += part[j].note - candidate.note[j];
            const int optimum = roundToInt(lerp(target - anchor, drift / max(1, common), weight));
            for (int reg = optimum - 1; reg <= optimum + 1; ++reg) {
                const double error = anchor + reg - target;
                double effort = 0.0;
                for (int j = 0; j < common; ++j) {
                    const double step = candidate.note[j] + reg - part[j].note;
                    effort += step * step + (abs(step) < 1.0e-9 ? 0.0 : 0.0025);
                }
                const double cost = lerp(error * error, effort / max(1, common), weight);
                if (cost >= best - 1.0e-12) continue;
                best = cost;
                for (int j = 0; j < count; ++j) {
                    chosen.note[j] = candidate.note[j] + reg;
                    chosen.source[j] = candidate.source[j];
                }
            }
        }
        for (int c = 0; c < count; ++c) {
            Voice& v = part[c];
            const double next = chosen.note[c];
            path[c] = c < common ? v.note : next;
            destination[c] = next;
            v.travel = c < common ? clamp(next - v.note, -1.0, 1.0) : 0.0;
            v.note = next;
            if (!v.open || !tie.on() || abs(v.attack - next) >= 0.5 / 12.0) {
                v.level = clamp(touch[chosen.source[c]][i], 0.0, 1.0);
                v.attack = next;
            }
        }
        bottom = chosen.note[0];
        highest = chosen.note[count - 1];
        shown.set(count);
        history = count;
    }

    void process(int frames) {
        const int n = chord.connected() ? chord.channels() : 4;
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        motion.setChannels(n);
        bass.setChannels(1);
        top.setChannels(1);
        const bool played = strike.connected();
        for (int c = n; c < width; ++c) {
            part[c].held.clear();
            part[c].open = false;
        }
        for (int i = 0; i < frames; ++i) {
            const bool forget = clear.rose(reset[0][i]);
            const bool attack = play.rose(strike[0][i]);
            if (forget) history = 0;
            const bool sample = !played || attack;
            bool change = width != n || attack || forget;
            for (int c = 0; c < n; ++c) {
                Voice& v = part[c];
                v.held.rose(active[c][i]);
                if (!sample) continue;
                const double raw = inputNote(c, i);
                if (v.included != v.held.high() || (v.held.high() && raw != v.raw)) change = true;
                v.raw = raw;
                v.included = v.held.high();
            }
            if (sample) {
                const double goal =
                    clamp(guide[0][i], -12.0, 12.0) + roundToInt(centre.at(i, 0)) / 12.0;
                const int style = roundToInt(shape.at(i, 0));
                const int point = roundToInt(aim.at(i, 0));
                const double amount = follow.at(i, 0);
                if (goal != target || style != lastShape || point != lastAim || amount != memory)
                    change = true;
                target = goal;
                lastShape = style;
                lastAim = point;
                memory = amount;
                width = n;
            }
            Array<double, 16> previous;
            if (sample && change) {
                for (int c = 0; c < n; ++c) previous[c] = part[c].attack;
                arrange(i);
            }
            for (int c = 0; c < n; ++c) {
                Voice& v = part[c];
                const bool gap =
                    sample && change && v.open && (!tie.on() || v.attack != previous[c]);
                v.open = c < sounding && (!played || play.high()) && !gap;
                pitch[c][i] = v.note;
                gate[c][i] = v.open ? 1.0 : 0.0;
                velocity[c][i] = v.level;
                motion[c][i] = v.travel;
            }
            bass[0][i] = bottom;
            top[0][i] = highest;
        }
    }

    void panel(Panel& p) {
        p.size(264, 338);
        p.display(8, 32, 248, 90);
        p.choice(shape, 10, 132, 92, 23);
        p.choice(aim, 10, 161, 92, 23);
        p.knob(centre, 135, 151);
        p.knob(follow, 192, 151);
        p.toggle(tie, 219, 140, 36, 22);
        p.input(chord, 27, 207);
        p.input(active, 69, 207);
        p.input(touch, 111, 207);
        p.input(guide, 153, 207);
        p.input(strike, 195, 207);
        p.input(reset, 237, 207);
        p.output(pitch, 48, 257);
        p.output(gate, 132, 257);
        p.output(velocity, 216, 257);
        p.output(bass, 48, 305);
        p.output(top, 132, 305);
        p.output(motion, 216, 305);
    }
    void draw(Canvas& g) {
        g.shadedWell(8, 32, 248, 90, Theme::ground, Theme::recess);
        const int count = shown.get();
        g.monoFont(10);
        g.align(TextAlign::Center, TextBaseline::Middle);
        if (count == 0) {
            g.fillStyle(Theme::textMuted);
            g.fillText("Cmaj7", 63, 76);
            g.fillText(format("%+d st", centre.index()), 201, 76);
            for (int k = 0; k < 4; ++k) {
                g.setStroke(k == 0 ? Theme::accent : Theme::modulation, 1.5);
                g.strokeLine(96, 98 - 14 * k, 166, 98 - 14 * k);
            }
            return;
        }
        double lo = path[0];
        double hi = path[0];
        for (int k = 0; k < count; ++k) {
            lo = min(lo, min(path[k], destination[k]));
            hi = max(hi, max(path[k], destination[k]));
        }
        const double span = max(0.5, hi - lo);
        const double mid = (lo + hi) * 0.5;
        for (int k = 0; k < count; ++k) {
            const double a = 77.0 - 64.0 * (path[k] - mid) / span;
            const double b = 77.0 - 64.0 * (destination[k] - mid) / span;
            const int ink =
                abs(a - b) < 0.001 ? Theme::textMuted : (b < a ? Theme::accent : Theme::modulation);
            g.setStroke(ink, 1.75);
            g.beginPath();
            g.moveTo(55, a);
            g.bezierCurveTo(119, a, 145, b, 209, b);
            g.stroke();
            g.fillStyle(ink);
            g.fillCircle(55, a, 2);
            g.fillCircle(209, b, 3);
            if (k == 0 || (k == count - 1 && 64.0 * (path[k] - path[0]) / span >= 12.0)) {
                g.fillStyle(Theme::text);
                g.fillText(format("%d", roundToInt(60.0 + 12.0 * path[k])), 32, a);
            }
            if (k == 0 ||
                (k == count - 1 && 64.0 * (destination[k] - destination[0]) / span >= 12.0)) {
                g.fillStyle(Theme::text);
                g.fillText(format("%d", roundToInt(60.0 + 12.0 * destination[k])), 232, b);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Soprano guide").set(aim, 2).set(follow, 30);
        p.add("Drop two").set(shape, 1).set(centre, 3);
        p.add("Wide foundation").set(shape, 2).set(aim, 1).set(centre, -16).set(follow, 45);
    }
};

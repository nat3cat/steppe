// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct MemoryChord : Module {
    static constexpr ModuleInfo info = {
        .name = "Memory Chord",
        .id = "com.suppleaudio.rack.round",
        .vendor = "Supple Audio",
        .description =
            "Gather a chord from the notes of a melody and replay its intervals under a new root.",
        .tags = {"pitch", "chord", "memory", "harmony"}};

    Param voices =
        integer("Voices", 1, 8, 4)
            .in("Memory")
            .help(
                "Notes in the chord, newest first. Cable width changes on the 32-frame rack grid.");
    Param age = integer("Age", 0, 16, 0)
                    .in("Memory")
                    .help("How many recent notes to skip. Zero starts with the newest note.");
    Param stride = integer("Stride", 1, 8, 1)
                       .in("Memory")
                       .help(
                           "Read every note, every second note or up to every eighth note from the "
                           "last 80 attacks.");
    Param unique =
        toggle("Unique", true)
            .in("Memory")
            .help("Look further back past repeated pitch classes, including octave doubles.");
    Param length = milliseconds("Length", 1, 4000, 320)
                       .in("Playback")
                       .help(
                           "Gate duration in ms for each replayed note. Overlaps leave one frame "
                           "for a new attack.");
    Param fade = percent("Fade", 45)
                     .in("Playback")
                     .help(
                         "Reduce velocity towards the oldest part. At zero all parts keep their "
                         "recorded strengths.");

    Input in = pitchIn("In").help(
        "Melody in octaves from C4. For simultaneous attacks the lowest channel counts as newest.");
    Input strike = gateIn("Strike").help(
        "Record every rise, one note per voice. Leave open to sample In on Clock.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Velocity recorded with each note, normally 0.8.");
    Input clock = gateIn("Clock").help(
        "Sound the chord after recording any simultaneous notes. Open plays on each Strike.");
    Input root = pitchIn("Root").help(
        "Move the newest selected note to this pitch and keep the intervals. Open preserves the "
        "original notes.");
    Input freeze = gateIn("Freeze").help("High stops recording while the memory still plays.");
    Input reset =
        gateIn("Reset").help("Forget all notes before any simultaneous recording and playback.");
    Output pitch = pitchOut("Pitch").help(
        "The gathered notes, most recent on channel one. Use Gate to exclude unfilled parts.");
    Output gate = gateOut("Gate").help("One note gate per filled part.");
    Output velocity = unipolarOut("Vel").help("Recorded velocity of each note after Fade.");
    Output oldest =
        pitchOut("Oldest").help("The oldest selected pitch, for a separate delayed line.");
    Output ready = gateOut("Ready").help("High if the last stroke found every requested note.");

    struct Part {
        Pulse timer;
        bool open = false;
        double note = 0.0;
        double level = 0.0;
    };
    Array<double, 80> notes;
    Array<double, 80> levels;
    Array<Part, 8> parts;
    Array<Trigger, 16> keys;
    int inputWidth = 0;
    Trigger beat;
    Trigger hold;
    Trigger restart;
    int stored = 0;
    int head = 0;
    int width = 0;
    int found = 0;
    double last = 0.0;
    SharedArray<int, 8> ages;
    SharedArray<double, 8> heard;
    Shared<int> filled;
    Shared<int> total;

    void record(int c, int i) {
        head = wrap(head - 1, 80);
        notes[head] = in[c][i];
        levels[head] = clamp(touch[c][i], 0.0, 1.0);
        stored = min(80, stored + 1);
    }

    void recall(int i) {
        const int skip = roundToInt(age.at(i, 0));
        const int jump = roundToInt(stride.at(i, 0));
        double shift = 0.0;
        found = 0;
        for (int k = skip; k < stored && found < width; k += jump) {
            const int index = (head + k) % 80;
            if (found == 0 && root.connected()) shift = root[0][i] - notes[index];
            const double next = notes[index] + shift;
            bool duplicate = false;
            if (unique.on()) {
                for (int j = 0; j < found; ++j) {
                    const double d = parts[j].note - next;
                    if (abs(d - round(d)) < 1.0e-7) duplicate = true;
                }
            }
            if (duplicate) continue;
            Part& v = parts[found];
            v.note = next;
            const double amount = fade.at(i, 0) * found / max(1, width - 1);
            v.level = levels[index] * (1.0 - amount);
            v.timer.fire(roundToInt(length.at(i, found) * sampleRate() * 0.001));
            last = next;
            ages[found] = k;
            heard[found] = next;
            ++found;
        }
        for (int k = found; k < width; ++k) parts[k].timer.clear();
        filled.set(found);
    }

    void process(int frames) {
        const int n = max(1, max(in.channels(), strike.channels()));
        for (int c = n; c < inputWidth; ++c) keys[c].clear();
        inputWidth = n;
        const int before = width;
        if (width == 0 || gridTransport().offset == 0) width = roundToInt(voices.at(0, 0));
        for (int c = width; c < before; ++c) {
            parts[c].timer.clear();
            parts[c].open = false;
        }
        found = min(found, width);
        pitch.setChannels(width);
        gate.setChannels(width);
        velocity.setChannels(width);
        oldest.setChannels(1);
        ready.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            const bool tick = beat.rose(clock[0][i]);
            const bool first = restart.rose(reset[0][i]);
            hold.rose(freeze[0][i]);
            if (first) {
                stored = 0;
                found = 0;
                filled.set(0);
                last = 0.0;
                for (int c = 0; c < width; ++c) parts[c].timer.clear();
            }
            bool press = false;
            for (int c = n - 1; c >= 0; --c) {
                const bool hit = keys[c].rose(strike[c][i]);
                if (hit) press = true;
                if ((hit || (tick && !strike.connected())) && !hold.high()) record(c, i);
            }
            const bool play = tick || (!clock.connected() && press);
            if (play) recall(i);
            for (int c = 0; c < width; ++c) {
                Part& v = parts[c];
                const double high = play && v.open ? 0.0 : v.timer.next();
                v.open = high > 0.0;
                pitch[c][i] = v.note;
                gate[c][i] = high;
                velocity[c][i] = v.level;
            }
            oldest[0][i] = last;
            ready[0][i] = found == width ? 1.0 : 0.0;
        }
        total.set(stored);
    }
    void panel(Panel& p) {
        p.size(264, 354);
        p.display(8, 32, 248, 86);
        p.knob(voices, 39, 147);
        p.knob(age, 101, 147);
        p.knob(stride, 163, 147);
        p.toggle(unique, 201, 135, 54, 23);
        p.knob(length, 39, 213);
        p.knob(fade, 101, 213);
        p.input(root, 163, 213);
        p.input(freeze, 225, 213);
        p.input(in, 28, 266);
        p.input(strike, 80, 266);
        p.input(touch, 132, 266);
        p.input(clock, 184, 266);
        p.input(reset, 236, 266);
        p.output(pitch, 28, 316);
        p.output(gate, 80, 316);
        p.output(velocity, 132, 316);
        p.output(oldest, 184, 316);
        p.output(ready, 236, 316);
    }
    void draw(Canvas& g) {
        g.shadedWell(8, 32, 248, 86, Theme::ground, Theme::recess);
        const int count = voices.index();
        const int used = min(filled.get(), count);
        double lo = used > 0 ? heard[0] : 0.0;
        double hi = lo;
        for (int j = 1; j < used; ++j) {
            lo = min(lo, heard[j]);
            hi = max(hi, heard[j]);
        }
        g.fillStyle(Theme::textMuted);
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillText("NOTES AGO", 50, 45);
        g.fillText(format("%d / 80", total.get()), 223, 45);
        for (int c = 0; c < count; ++c) {
            const double x = 18.0 + (c + 0.5) * 228.0 / count;
            const double y =
                used > c ? 74.0 - 32.0 * (heard[c] - (lo + hi) * 0.5) / max(0.5, hi - lo) : 74.0;
            g.setStroke(Theme::line, 1);
            g.strokeLine(x, 54, x, 94);
            if (used > c) {
                g.fillStyle(c == 0 ? Theme::accent : Theme::modulation);
                g.fillCircle(x, y, 4.0);
            } else {
                g.setStroke(Theme::textMuted, 1.0);
                g.strokeCircle(x, y, 3.0);
            }
            g.fillStyle(used > c ? Theme::text : Theme::textMuted);
            const int offset = used > c ? ages[c] : age.index() + c * stride.index();
            g.fillText(format("%d", offset), x, 105);
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Every other note").set(voices, 3).set(stride, 2).set(fade, 25);
        p.add("Yesterday's bass").set(voices, 1).set(age, 4).set(length, 180);
        p.add("After the phrase").set(age, 1).set(unique, false).set(length, 1250);
    }
};

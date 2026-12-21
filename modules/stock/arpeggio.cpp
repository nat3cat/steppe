// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Arpeggio : Module {
    static constexpr ModuleInfo info = {
        .name = "Arpeggio",
        .id = "com.suppleaudio.rack.arpeggio",
        .vendor = "Supple Audio",
        .description =
            "Pick a path through a chord and hear a second line trace it from the other end.",
        .tags = {"pitch", "arpeggiator", "chord", "song"}};

    Param order =
        choice("Order", {"Up", "Down", "Bounce", "Outside in", "Inside out", "Pedal", "Thirds"}, 0)
            .in("Path")
            .help(
                "Travel by rank. Pedal returns to the bass and Thirds alternates each note with "
                "the one two places ahead.");
    Param span = integer("Span", 1, 4, 1)
                     .in("Path")
                     .help("Repeat the chord one octave higher each time, for this many octaves.");
    Param rotate = integer("Rotate", -16, 16, 0)
                       .in("Path")
                       .help(
                           "Begin this many clock steps into the pattern. Negative values start "
                           "near the end.");
    Param latch = toggle("Latch", false)
                      .in("Playing")
                      .help(
                          "Remember the group at the last key press, even after release. Reset "
                          "clears released keys.");
    Param length =
        milliseconds("Length", 1, 2000, 88)
            .in("Playing")
            .help("Note duration in ms. Overlaps leave a one-frame gap for a new attack.");
    Param accent =
        percent("Accent", 15)
            .in("Playing")
            .help("Reduce velocity away from the start of the pattern, from no change to silence.");

    Input chord =
        pitchIn("Chord").help("One pitch per channel in any order. Defaults to C major seven.");
    Input active =
        gateIn("Active").normal(1.0).help("Held notes of the chord. Leave open for all channels.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Strength of each chord note, normally 0.8.");
    Input clock = gateIn("Clock").help("One step per rise, or song sixteenths when open.");
    Input reset = gateIn("Reset").help("Return to the first step before any simultaneous Clock.");
    Output pitch = pitchOut("Pitch").help("One note per step, held between attacks.");
    Output gate = gateOut("Gate").help("The note gate for Pitch and Mirror.");
    Output velocity = unipolarOut("Vel").help("The picked note's Touch after Accent.");
    Output mirror =
        pitchOut("Mirror").help("A second melody with the order of the chord reversed.");
    Output cycle =
        gateOut("Cycle").help("A 1 ms pulse at the start of each trip through the pattern.");

    int period(int n, int style) {
        if (style == 2 || style == 5) return max(1, 2 * n - 2);
        if (style == 6 && n > 1) return 2 * n;
        return n;
    }
    int rank(int cursor, int n, int style, int offset) {
        const int k = wrap(cursor + offset, period(n, style));
        if (style == 1) return n - 1 - k;
        if (style == 2) return k < n ? k : 2 * n - 2 - k;
        if (style == 3 || style == 4) {
            const int x = style == 3 ? k : n - 1 - k;
            return x % 2 == 0 ? x / 2 : n - 1 - x / 2;
        }
        if (style == 5) return k % 2 == 0 ? 0 : (k + 1) / 2;
        if (style == 6) return imod(k / 2 + (k % 2) * 2, n);
        return k;
    }

    Array<Trigger, 16> held;
    Trigger beat;
    Trigger restart;
    Array<double, 16> notes;
    Array<double, 16> levels;
    int count = 0;
    int step = 0;
    int width = 0;
    double primary = 0.0;
    double opposite = 0.0;
    double strength = 0.0;
    bool open = false;
    bool latched = false;
    Pulse timer;
    Pulse turn;
    Shared<int> size;
    Shared<int> position;
    Shared<int> orderDelta;
    Shared<int> spanDelta;
    Shared<int> rotateDelta;

    double source(int c, int i) {
        if (chord.connected()) return chord[c][i];
        if (c == 0) return 0.0;
        if (c == 1) return 4.0 / 12.0;
        return c == 2 ? 7.0 / 12.0 : 11.0 / 12.0;
    }
    void collect(int i) {
        count = 0;
        for (int c = 0; c < width; ++c) {
            if (!held[c].high()) continue;
            const double note = source(c, i);
            int j = count;
            while (j > 0 && note < notes[j - 1]) {
                notes[j] = notes[j - 1];
                levels[j] = levels[j - 1];
                --j;
            }
            notes[j] = note;
            levels[j] = clamp(touch[c][i], 0.0, 1.0);
            ++count;
        }
        size.set(count);
    }
    double pick(int k) { return notes[imod(k, count)] + idiv(k, count); }

    void process(int frames) {
        pitch.setChannels(1);
        gate.setChannels(1);
        velocity.setChannels(1);
        mirror.setChannels(1);
        cycle.setChannels(1);
        const int n = chord.connected() ? chord.channels() : 4;
        for (int c = n; c < width; ++c) held[c].clear();
        width = n;
        const Transport song = gridTransport();
        const bool external = clock.connected();
        const bool remember = latch.on() && active.connected();
        for (int i = 0; i < frames; ++i) {
            const bool first = restart.rose(reset[0][i]);
            bool tick = beat.rose(clock[0][i]);
            if (!external && song.playing) {
                const double now =
                    song.beats + (song.offset + i) * song.tempo / 60.0 / sampleRate();
                const double before =
                    song.beats + (song.offset + i - 1) * song.tempo / 60.0 / sampleRate();
                tick = floor(now * 4.0 + 1.0e-9) > floor(before * 4.0 + 1.0e-9);
            }
            if (first || (!external && !song.playing)) {
                timer.clear();
                turn.clear();
                step = 0;
                position.set(0);
            }
            bool pressed = false;
            for (int c = 0; c < n; ++c)
                if (held[c].rose(active[c][i])) pressed = true;
            if ((remember && (pressed || first || !latched)) || (tick && !remember)) collect(i);
            latched = remember;
            bool gap = false;
            if (tick && count > 0) {
                const int total = count * roundToInt(span.at(i, 0));
                const int style = roundToInt(order.at(i, 0));
                const int steps = period(total, style);
                step = imod(step, steps);
                const int offset = roundToInt(rotate.at(i, 0));
                const int k = rank(step, total, style, offset);
                orderDelta.set(style - order.index());
                spanDelta.set(roundToInt(span.at(i, 0)) - span.index());
                rotateDelta.set(offset - rotate.index());
                primary = pick(k);
                opposite = pick(total - 1 - k);
                strength = levels[imod(k, count)] * (step == 0 ? 1.0 : 1.0 - accent.at(i, 0));
                if (step == 0) turn.fire();
                gap = open;
                timer.fire(max(1, roundToInt(sampleRate() * 0.001 * length.at(i, 0))));
                position.set(step + 1);
                step = imod(step + 1, steps);
            }
            const double high = gap ? 0.0 : timer.next();
            open = high > 0.0;
            pitch[0][i] = primary;
            mirror[0][i] = opposite;
            gate[0][i] = high;
            velocity[0][i] = strength;
            cycle[0][i] = turn.next();
        }
    }

    void panel(Panel& p) {
        p.size(252, 316);
        p.display(8, 32, 236, 72);
        p.choice(order, 10, 112, 155, 24);
        p.toggle(latch, 175, 112, 67, 24);
        p.knob(span, 33, 165);
        p.knob(rotate, 95, 165);
        p.knob(length, 157, 165);
        p.knob(accent, 219, 165);
        p.input(chord, 26, 225);
        p.input(active, 76, 225);
        p.input(touch, 126, 225);
        p.input(clock, 176, 225);
        p.input(reset, 226, 225);
        p.output(pitch, 26, 279);
        p.output(gate, 76, 279);
        p.output(velocity, 126, 279);
        p.output(mirror, 176, 279);
        p.output(cycle, 226, 279);
    }
    void draw(Canvas& g) {
        g.shadedWell(8, 32, 236, 72, Theme::ground, Theme::recess);
        const int notesInChord = size.get() > 0 ? size.get() : 4;
        const int n = notesInChord * clamp(span.index() + spanDelta.get(), 1, 4);
        const int style = clamp(order.index() + orderDelta.get(), 0, 6);
        const int steps = period(n, style);
        const int hot = position.get() - 1;
        const int visible = min(16, steps);
        const int start = min(steps - visible, max(0, hot / 16 * 16));
        const double cell = 220.0 / visible;
        for (int k = 0; k < visible; ++k) {
            const double x = 16.0 + (k + 0.5) * cell;
            const int note = rank(start + k, n, style, rotate.index() + rotateDelta.get());
            const double y = n > 1 ? 90.0 - 44.0 * note / (n - 1) : 68.0;
            if (hot == start + k) {
                g.fillStyle(Theme::raised);
                g.fillRoundRect(x - cell * 0.45, 38, cell * 0.9, 60, 3);
            }
            g.setStroke(Theme::modulation, 1.5);
            g.strokeCircle(x, 136.0 - y, 3.5);
            g.fillStyle(hot == start + k ? Theme::accent2 : Theme::accent);
            g.fillRoundRect(x - min(6.0, cell * 0.36), y - 2.5, min(12.0, cell * 0.72), 5, 2);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Meet in the middle").set(order, 3).set(span, 2).set(rotate, 1);
        p.add("Pedal point").set(order, 5).set(latch, true).set(length, 105);
        p.add("Climbing thirds").set(order, 6).set(span, 2).set(accent, 33).set(length, 55);
        p.add("High return").set(order, 2).set(span, 2).set(rotate, -1).set(accent, 5);
    }
};

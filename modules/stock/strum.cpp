// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Strum : Module {
    static constexpr ModuleInfo info = {
        .name = "Strum",
        .id = "com.suppleaudio.rack.strum",
        .vendor = "Supple Audio",
        .description =
            "Brush through a chord on a beat or drag a pick across individual strings with CV.",
        .tags = {"pitch", "chord", "guitar", "song"}};

    Param direction = choice("Stroke", {"Up", "Down", "Alternate"}, 2)
                          .in("Stroke")
                          .help(
                              "Stroke from low to high, high to low or alternate. Reset starts "
                              "Alternate upwards.");
    Param sweep = milliseconds("Sweep", 0, 800, 54)
                      .in("Stroke")
                      .help(
                          "Time from first to last string in ms. A new Clock replaces any unplayed "
                          "part of a stroke.");
    Param curve = percent("Curve", 0, -100, 100)
                      .in("Stroke")
                      .help(
                          "Positive crowds notes near the beginning of a stroke. Negative crowds "
                          "them near the end.");
    Param length = milliseconds("Length", 5, 5000, 480)
                       .in("Strings")
                       .help("Gate time of each string in ms from the moment it is picked.");
    Param brush = percent("Brush", 30, -100, 100)
                      .in("Strings")
                      .help(
                          "Reduce velocity towards the end of the stroke, or towards the start "
                          "when negative.");

    Input chord = pitchIn("Chord").help(
        "One string per channel in any order. Defaults to the six open strings of a guitar, E2 to "
        "E4.");
    Input active =
        gateIn("Active").normal(1).help("Strings available at each stroke. Leave open to use all.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Velocity of each string before Brush, normally 0.8.");
    Input clock = gateIn("Clock").help(
        "Snapshot a chord and start the stroke. Open uses rises on Active, or song quarter notes "
        "if both are open.");
    Input reset =
        gateIn("Reset").help("Damp the strings and rewind the direction before the next stroke.");
    Input pick = unipolarIn("Pick").help(
        "Move from 0 to 1 across the strings or back again. Replaces Clock, Stroke, Sweep and "
        "Curve.");
    Output pitch = pitchOut("Pitch").help(
        "Each string keeps its original channel and pitch until picked again.");
    Output gate = gateOut("Gate").help("A fresh note gate when the pick reaches each string.");
    Output velocity = unipolarOut("Vel").help(
        "Per-string attack strength after Brush, held through the release.");
    Output done =
        gateOut("End").help("A 1 ms trigger at the last string of a stroke in either direction.");

    struct StringVoice {
        Trigger held;
        Pulse timer;
        double raw = 0.0;
        bool available = false;
        int waiting = -1;
        int duration = 0;
        bool last = false;
        double planned = 0.0;
        double strength = 0.0;
        double note = 0.0;
        double level = 0.0;
        bool open = false;
    };
    Array<StringVoice, 16> strings;
    Array<int, 16> order;
    Array<bool, 16> above;
    int count = 0;
    int width = 0;
    bool down = false;
    bool manual = false;
    Trigger beat;
    Trigger restart;
    Pulse finish;

    double source(int c, int i) {
        if (chord.connected()) return chord[c][i];
        return (-20.0 + 5.0 * c - (c >= 4 ? 1.0 : 0.0)) / 12.0;
    }

    void sortStrings(int n) {
        count = 0;
        for (int c = 0; c < n; ++c) {
            if (!strings[c].available) continue;
            int j = count;
            while (j > 0 && strings[order[j - 1]].raw > strings[c].raw) {
                order[j] = order[j - 1];
                --j;
            }
            order[j] = c;
            ++count;
        }
    }

    void plan(int c, int rank, int i, int delay) {
        StringVoice& v = strings[c];
        const double amount = brush.at(i, 0);
        const double along = count > 1 ? rank * 1.0 / (count - 1) : 0.0;
        const double shade = count > 1 ? abs(amount) * (amount < 0.0 ? 1.0 - along : along) : 0.0;
        v.waiting = delay;
        v.duration = roundToInt(length.at(i, c) * sampleRate() * 0.001);
        v.last = rank == count - 1;
        v.planned = v.raw;
        v.strength = clamp(touch[c][i], 0.0, 1.0) * (1.0 - shade);
    }

    void stroke(int i) {
        const int style = roundToInt(direction.at(i, 0));
        const bool reverse = style == 1 || (style == 2 && down);
        const double total = sweep.at(i, 0) * sampleRate() * 0.001;
        const double bend = curve.at(i, 0);
        for (int j = 0; j < count; ++j) {
            const double t = count > 1 ? j * 1.0 / (count - 1) : 0.0;
            const double shaped = t - bend * t * (1.0 - t);
            plan(order[reverse ? count - 1 - j : j], j, i, roundToInt(total * shaped));
        }
        if (count > 0) down = !reverse;
    }

    void process(int frames) {
        const int n = chord.connected() ? chord.channels() : 6;
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        done.setChannels(1);
        const Transport song = gridTransport();
        const bool hand = pick.connected();
        for (int c = n; c < width; ++c) {
            strings[c].timer.clear();
            strings[c].held.clear();
            strings[c].waiting = -1;
            strings[c].open = false;
        }
        for (int i = 0; i < frames; ++i) {
            const bool first = restart.rose(reset[0][i]);
            bool tick = beat.rose(clock[0][i]);
            bool sort = first || n != width || manual != hand;
            bool press = false;
            if (first) {
                down = false;
                finish.clear();
            }
            const double position = clamp(pick[0][i], 0.0, 1.0);
            for (int c = 0; c < n; ++c) {
                StringVoice& v = strings[c];
                if (v.held.rose(active[c][i])) press = true;
                if (first) {
                    v.timer.clear();
                    v.open = false;
                }
                if (first || manual != hand) v.waiting = -1;
                const double raw = source(c, i);
                if (v.available != v.held.high() || raw != v.raw) sort = true;
                v.available = v.held.high();
                v.raw = raw;
            }
            if (!clock.connected()) {
                const double now =
                    song.beats + (song.offset + i) * song.tempo / 60.0 / sampleRate();
                const double before =
                    song.beats + (song.offset + i - 1) * song.tempo / 60.0 / sampleRate();
                tick = active.connected()
                           ? press
                           : song.playing && floor(now + 1.0e-9) > floor(before + 1.0e-9);
            }
            if (hand) {
                // Keep crossing history by position, even when a string bends or changes rank.
                const int previous = count;
                if (sort) sortStrings(n);
                if (first || !manual || count != previous)
                    for (int j = 0; j < count; ++j) above[j] = position * count >= j + 0.5;
                for (int k = 0; k < count; ++k) {
                    const int c = order[k];
                    const double x = position * count - (k + 0.5);
                    const bool upward = !above[k] && x >= 0.025;
                    const bool downward = above[k] && x <= -0.025;
                    if (upward || downward) {
                        plan(c, upward ? k : count - 1 - k, i, 0);
                        above[k] = upward;
                    }
                }
            } else if (tick) {
                for (int c = 0; c < n; ++c) strings[c].waiting = -1;
                sortStrings(n);
                stroke(i);
            }
            manual = hand;
            width = n;
            for (int c = 0; c < n; ++c) {
                StringVoice& v = strings[c];
                bool gap = false;
                if (v.waiting == 0) {
                    gap = v.open;
                    v.note = v.planned;
                    v.level = v.strength;
                    v.timer.fire(v.duration);
                    if (v.last) finish.fire();
                }
                if (v.waiting >= 0) --v.waiting;
                const double high = gap ? 0.0 : v.timer.next();
                v.open = high > 0.0;
                pitch[c][i] = v.note;
                gate[c][i] = high;
                velocity[c][i] = v.level;
            }
            done[0][i] = finish.next();
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Muted upstroke").set(direction, 1).set(sweep, 27).set(length, 72).set(brush, 60);
        p.add("Harp roll")
            .set(direction, 0)
            .set(sweep, 310)
            .set(curve, 65)
            .set(length, 1750)
            .set(brush, -20);
        p.add("Two way brush").set(sweep, 145).set(curve, -50).set(length, 320).set(brush, 42);
    }
};

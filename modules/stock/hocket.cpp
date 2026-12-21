// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Hocket : Module {
    static constexpr ModuleInfo info = {
        .name = "Hocket",
        .id = "com.suppleaudio.rack.hocket",
        .vendor = "Supple Audio",
        .description =
            "Pass notes between two players, from alternating a melody to trading chord parts.",
        .tags = {"pitch", "chord", "song", "rhythm"}};

    Param style = choice("Share", {"Weave", "Halves", "Solo", "Outside", "All"}, 0)
                      .help(
                          "Trade alternate notes, halves, one moving soloist, outer notes or the "
                          "entire chord. A single note always alternates.");
    Param stay =
        integer("Stay", 1, 8, 1)
            .help("How many sounding strokes to keep the same division before handing over.");
    Param rotate = integer("Rotate", -8, 8, 0)
                       .help(
                           "Rotate the split through the held notes by pitch rank. One moves the "
                           "bass to the top of the list.");
    Param swap =
        toggle("Swap", false).help("Exchange the players, including who starts a solo melody.");
    Param length = milliseconds("Length", 1, 2000, 115)
                       .help("Note length in ms. Each new stroke ends the previous one.");
    Param balance = percent("Balance", 0, -100, 100)
                        .help(
                            "Positive values fade Gate, negative values fade Reply. At zero both "
                            "keep their Touch.");

    Input chord =
        pitchIn("Chord").help("One melody or a chord in any order. Defaults to C, E, G and A.");
    Input active =
        gateIn("Active").normal(1.0).help("Include only held notes. Leave open for all notes.");
    Input touch = unipolarIn("Touch").normal(0.8).help(
        "Velocity of each incoming note before Balance, normally 0.8.");
    Input clock = gateIn("Clock").help(
        "Divide the chord on each rise. Open uses rises of Active or song eighths when neither is "
        "patched.");
    Input reset = gateIn("Reset").help(
        "Clear the stroke and return to the first division before a simultaneous Clock.");
    Output pitch = pitchOut("Pitch").help(
        "Send this pitch cable to both players. Notes stay on their original channels.");
    Output gate = gateOut("Gate").help("First player's notes, one gate per input voice.");
    Output velocity = unipolarOut("Vel").help(
        "The two players share this velocity cable, one strength per voice.");
    Output reply = gateOut("Reply").help(
        "Second player's notes. Exactly one player takes each held voice on the stroke.");
    Output pass = gateOut("Pass").help("A 1 ms pulse when a new turn begins, including the first.");

    struct Part {
        Trigger held;
        Pulse timer;
        bool second = false;
        bool open = false;
        double note = 0.0;
        double level = 0.0;
    };
    Array<Part, 16> parts;
    Array<int, 16> order;
    int width = 0;
    Trigger beat;
    Trigger restart;
    Pulse handover;
    int turn = 0;
    int repeats = 0;

    double source(int c, int i) {
        if (chord.connected()) return chord[c][i];
        if (c == 0) return 0.0;
        if (c == 1) return 4.0 / 12.0;
        return c == 2 ? 7.0 / 12.0 : 9.0 / 12.0;
    }

    bool secondPlayer(int rank, int n, int mode) {
        const bool flip = turn % 2 == 1;
        if (n == 1 || mode == 4) return flip;
        if (mode == 2) return rank != imod(turn, n);
        if (mode == 1) return (rank >= (n + 1) / 2) != flip;
        if (mode == 3 && n > 2) return (rank > 0 && rank < n - 1) != flip;
        return (rank % 2 == 1) != flip;
    }

    void stroke(int i) {
        int count = 0;
        for (int c = 0; c < width; ++c) {
            Part& v = parts[c];
            v.timer.clear();
            if (!v.held.high()) continue;
            v.note = source(c, i);
            int j = count;
            while (j > 0 && parts[order[j - 1]].note > v.note) {
                order[j] = order[j - 1];
                --j;
            }
            order[j] = c;
            ++count;
        }
        if (count == 0) return;
        const int mode = roundToInt(style.at(i, 0));
        const int cycle = mode == 2 && count > 1 ? count : 2;
        turn = imod(turn, cycle);
        const int offset = roundToInt(rotate.at(i, 0));
        if (repeats == 0) handover.fire();
        for (int k = 0; k < count; ++k) {
            const int c = order[k];
            Part& v = parts[c];
            const bool who = secondPlayer(wrap(k - offset, count), count, mode) != swap.on();
            if (who != v.second) v.open = false;
            v.second = who;
            const double tilt = balance.at(i, c);
            v.level = clamp(touch[c][i], 0.0, 1.0) * (1.0 - max(0.0, who ? -tilt : tilt));
            v.timer.fire(roundToInt(length.at(i, c) * sampleRate() * 0.001));
        }
        ++repeats;
        if (repeats >= roundToInt(stay.at(i, 0))) {
            repeats = 0;
            turn = imod(turn + 1, cycle);
        }
    }

    void process(int frames) {
        const int n = chord.connected() ? chord.channels() : 4;
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        reply.setChannels(n);
        pass.setChannels(1);
        const Transport song = gridTransport();
        for (int c = n; c < width; ++c) {
            parts[c].timer.clear();
            parts[c].held.clear();
            parts[c].open = false;
        }
        width = n;
        for (int i = 0; i < frames; ++i) {
            bool tick = beat.rose(clock[0][i]);
            bool press = false;
            for (int c = 0; c < n; ++c)
                if (parts[c].held.rose(active[c][i])) press = true;
            const bool free = !clock.connected() && !active.connected();
            if (!clock.connected()) {
                const double now =
                    song.beats + (song.offset + i) * song.tempo / 60.0 / sampleRate();
                const double before =
                    song.beats + (song.offset + i - 1) * song.tempo / 60.0 / sampleRate();
                tick =
                    free ? song.playing && floor(now * 2.0 + 1.0e-9) > floor(before * 2.0 + 1.0e-9)
                         : press;
            }
            if (restart.rose(reset[0][i]) || (free && !song.playing)) {
                repeats = 0;
                turn = 0;
                handover.clear();
                for (int c = 0; c < n; ++c) parts[c].timer.clear();
            }
            if (tick) stroke(i);
            for (int c = 0; c < n; ++c) {
                Part& v = parts[c];
                const double high = tick && v.open ? 0.0 : v.timer.next();
                v.open = high > 0.0;
                pitch[c][i] = v.note;
                velocity[c][i] = v.level;
                gate[c][i] = v.second ? 0.0 : high;
                reply[c][i] = v.second ? high : 0.0;
            }
            pass[0][i] = handover.next();
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Solo and choir").set(style, 2).set(balance, -35).set(stay, 2);
        p.add("High and low").set(style, 1).set(stay, 4).set(length, 180);
        p.add("Bookends").set(style, 3).set(length, 63).set(rotate, -1);
        p.add("Trade the whole chord").set(style, 4).set(swap, true);
    }
};

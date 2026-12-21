// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Start with one hit. Each round adds a copy of the previous row one
// tick later. Cancel groups of p coincident hits. The residue is a
// binomial coefficient modulo p. Read it directly by base-p digits so
// jumping between generations costs the same as playing the next one.
struct Sieve : Module {
    static constexpr ModuleInfo info = {
        .name = "Echo Sieve",
        .id = "com.suppleaudio.rack.sieve",
        .vendor = "Supple Audio",
        .description =
            "Grow a rhythm from echoes and play the hits each generation gains or loses.",
        .tags = {"rhythm", "generative", "pattern", "song"}};

    Param steps = integer("Steps", 1, 32, 16)
                      .help("Repeat the first part of the echo row after this many steps.");
    Param rounds =
        integer("Rounds", 0, 63, 14)
            .help("Each round adds a copy of the rhythm one step later. Zero starts with one hit.");
    Param cancel = choice("Cancel", {"2", "3", "5", "7"}, 1)
                       .keys({"two", "three", "five", "seven"})
                       .help("Erase this many stacked hits at a time. Leftovers set the strength.");
    Param advance = integer("Advance", -8, 8, 1)
                        .help(
                            "Move this many rows each lap, wrapping through all 64 rows. Zero "
                            "holds the pattern.");
    Param turn = integer("Turn", -31, 31, 0).help("Rotate the row by steps. Positive is later.");

    Input clock = gateIn("Clock").help(
        "A rising edge plays one step. Without a cable, follow song sixteenths.");
    Input reset = gateIn("Reset").help(
        "Start the original row at the next clock, including a simultaneous one.");
    Output gate = gateOut("Gate").help("A 1 ms pulse on each surviving hit.");
    Output velocity = unipolarOut("Level").help(
        "Held strength of the last hit, increasing with the number of leftovers.");
    Output birth = gateOut("New").help("A hit here that was silent one echo round earlier.");
    Output lost = gateOut("Lost").help("A rest where the previous echo round had a hit.");
    Output first = gateOut("First").help("A 1 ms pulse on the first step of every row.");

    int prime(int k) const { return k == 0 ? 2 : (k == 1 ? 3 : (k == 2 ? 5 : 7)); }
    int weight(int row, int j, int p) const {
        if (j > row) return 0;
        int result = 1;
        while (j > 0) {
            const int n = imod(row, p);
            const int r = imod(j, p);
            if (r > n) return 0;
            int choose = 1;
            for (int a = 1; a <= min(r, n - r); ++a) choose = idiv(choose * (n - a + 1), a);
            result = imod(result * choose, p);
            j = idiv(j, p);
            row = idiv(row, p);
        }
        return result;
    }

    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse hit;
        Pulse added;
        Pulse removed;
        Pulse lap;
        double level = 0.0;
        double count = -1.0;
        double last = 0.0;
        double origin = 0.0;
        bool playing = false;
        bool armed = false;
        void clear() {
            hit.clear();
            added.clear();
            removed.clear();
            lap.clear();
            level = 0.0;
            count = -1.0;
        }
    };
    Array<Voice, 16> voices;
    Shared<int> current;
    Shared<int> drift;

    void play(Voice& v, int i, int c) {
        const int n = roundToInt(steps.at(i, c));
        const int step = wrap(toInt(fmod(v.count, n)), n);
        const int j = wrap(step - roundToInt(turn.at(i, c)), n);
        const int cycle = toInt(fmod(floor(v.count / n), 64.0));
        const int shift = cycle * roundToInt(advance.at(i, c));
        const int row = wrap(roundToInt(rounds.at(i, c)) + shift, 64);
        const int p = prime(roundToInt(cancel.at(i, c)));
        const int w = weight(row, j, p);
        const int before = weight(row - 1, j, p);
        if (step == 0) v.lap.fire();
        if (w > 0) {
            v.hit.fire();
            v.level = 0.25 + 0.75 * w / (p - 1);
            if (before == 0) v.added.fire();
        } else if (before > 0) {
            v.removed.fire();
        }
        if (c == 0) {
            current.set(step + 1);
            drift.set(shift);
        }
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const double stepPerFrame = 4.0 * t.tempo / 60.0 / sampleRate();
        const bool cable = clock.connected();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.restart.rose(reset[c][i]);
                if (restart) v.armed = true;
                const bool stop = !cable && !t.playing;
                if (restart || (stop && v.playing)) {
                    v.clear();
                    if (c == 0) {
                        current.set(0);
                        drift.set(0);
                    }
                }
                bool step = v.edge.rose(clock[c][i]);
                if (cable) {
                    v.armed = false;
                    if (step) v.count += 1.0;
                } else if (!stop) {
                    const double pos =
                        4.0 * (t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate());
                    const double cell = floor(pos + 1e-10);
                    step = v.playing ? cell != v.last : floor(pos - stepPerFrame + 1e-10) != cell;
                    // Anchor on the actual edge, even if it falls a fraction
                    // of a frame after the mathematical step boundary.
                    if (step && v.armed) {
                        v.origin = cell;
                        v.armed = false;
                    }
                    v.last = cell;
                    v.count = cell - v.origin;
                } else {
                    v.origin = 0.0;
                }
                v.playing = !cable && !stop;
                if (step) play(v, i, c);
                gate[c][i] = v.hit.next();
                birth[c][i] = v.added.next();
                lost[c][i] = v.removed.next();
                velocity[c][i] = v.level;
                first[c][i] = v.lap.next();
            }
        }
    }

    void panel(Panel& p) {
        p.size(320, 350);
        p.display(10, 34, 300, 138);
        p.choice(cancel, 12, 180, 296, 22);
        p.knob(steps, 42, 231);
        p.knob(rounds, 120, 231);
        p.knob(advance, 200, 231);
        p.knob(turn, 278, 231);
        p.input(clock, 23, 312);
        p.input(reset, 68, 312);
        p.output(gate, 116, 312);
        p.output(velocity, 162, 312);
        p.output(birth, 207, 312);
        p.output(lost, 252, 312);
        p.output(first, 297, 312);
    }
    void draw(Canvas& g) {
        const int n = max(1, steps.index());
        const int p = prime(cancel.index());
        const int row = wrap(rounds.index() + drift.get(), 64);
        const double w = 256.0 / n;
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 300, 138, 6);
        g.monoFont(10);
        for (int k = -4; k <= 4; ++k) {
            const int r = wrap(row + k, 64);
            const double y = 103.0 + 14.0 * k;
            g.fillStyle(k == 0 ? Theme::text : Theme::textMuted);
            g.fillText(format("%02d", r), 18, y + 3.0);
            for (int j = 0; j < n; ++j) {
                const double x = 44.0 + j * w;
                const int slot = wrap(j - turn.index(), n);
                const int here = weight(r, slot, p);
                const bool before = weight(r - 1, slot, p) > 0;
                g.fillStyle(Theme::line);
                g.fillRoundRect(x + 1.0, y - 5.0, w - 2.0, 10, 1.5);
                if (here > 0) {
                    g.fillStyle(before ? Theme::accent : Theme::accent2);
                    g.globalAlpha((k == 0 ? 1.0 : 0.56) * (0.45 + 0.55 * here / (p - 1)));
                    g.fillRoundRect(x + 1.0, y - 5.0, w - 2.0, 10, 1.5);
                    g.globalAlpha(1.0);
                } else if (before && k == 0) {
                    g.fillStyle(Theme::textMuted);
                    g.fillCircle(x + 0.5 * w, y, 1.7);
                }
                if (k == 0 && current.get() == j + 1) {
                    g.setStroke(Theme::text, 1.5);
                    g.strokeRoundRect(x, y - 6.0, w, 12, 2);
                }
            }
        }
    }
    void pointer(const Pointer& p) {
        if (!p.over(10, 34, 300, 138)) return;
        if (p.action() == PointerAction::Press)
            rounds.edit(
                wrap(rounds.index() + clamp(roundToInt((p.y() - 103.0) / 14.0), -4, 4), 64));
        if (p.action() == PointerAction::Wheel)
            rounds.edit(wrap(rounds.index() - roundToInt(p.wheel()), 64));
    }
    void factoryPatches(Patches& p) {
        p.add("Pairs disappear").set(cancel, "two").set(rounds, 13).set(advance, 0);
        p.add("Five deep").set(cancel, "five").set(rounds, 18).set(advance, 2).set(steps, 12);
        p.add("Walk backwards")
            .set(cancel, "seven")
            .set(steps, 19)
            .set(rounds, 33)
            .set(advance, -1)
            .set(turn, 3);
    }
};

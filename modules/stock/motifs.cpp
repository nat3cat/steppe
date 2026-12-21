// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Motifs : Module {
    static constexpr ModuleInfo info = {
        .name = "Motif Book",
        .id = "com.suppleaudio.rack.motifs",
        .vendor = "Supple Audio",
        .description =
            "Write four notes and arrange eight playable variations into a miniature score.",
        .tags = {"sequencer", "melody", "variation"}};

    Param one = integer("Note 1", -12, 12, 0)
                    .in("Motif")
                    .help("First note in semitones above Root and axis for Mirror.");
    Param two =
        integer("Note 2", -12, 12, 2).in("Motif").help("Second note in semitones above Root.");
    Param three =
        integer("Note 3", -12, 12, 7).in("Motif").help("Third note in semitones above Root.");
    Param four =
        integer("Note 4", -12, 12, 5).in("Motif").help("Fourth note in semitones above Root.");
    Param reach =
        integer("Reach", -12, 12, 5).in("Score").help("Semitones up for Lift or down for Fall.");
    Param length =
        integer("Cards", 1, 8, 8).in("Score").help("Number of four-note cards in the score.");
    Param repeats = integer("Passes", 1, 8, 1)
                        .in("Score")
                        .help("Repeat each card this many times before advancing.");
    Param card_1 =
        choice("Card 1",
               {"Theme", "Echo", "Lift", "Back", "Mirror", "Fall", "Space", "Home", "Rest"}, 0)
            .in("Cards")
            .help(
                "Click a card to cycle its variation. Echo repeats the opening pair. Back "
                "reverses, Mirror inverts, Fall reverses lower, Space leaves gaps, Home resolves.");
    Param card_2 = card_1.repeat("Card 2", "card_2", "Cards", 1);
    Param card_3 = card_1.repeat("Card 3", "card_3", "Cards", 2);
    Param card_4 = card_1.repeat("Card 4", "card_4", "Cards", 3);
    Param card_5 = card_1.repeat("Card 5", "card_5", "Cards", 0);
    Param card_6 = card_1.repeat("Card 6", "card_6", "Cards", 4);
    Param card_7 = card_1.repeat("Card 7", "card_7", "Cards", 6);
    Param card_8 = card_1.repeat("Card 8", "card_8", "Cards", 7);
    const Param& cardAt(int k) {
        if (k == 0) return card_1;
        if (k == 1) return card_2;
        if (k == 2) return card_3;
        if (k == 3) return card_4;
        if (k == 4) return card_5;
        if (k == 5) return card_6;
        if (k == 6) return card_7;
        return card_8;
    }
    Input clock = gateIn("Clock").help("Advance one note per rising edge, default song eighths.");
    Input reset = gateIn("Reset").help(
        "Rewind to the first note of the first card on the next clock, including a simultaneous "
        "one.");
    Input root = pitchIn("Root").help("Pitch in octaves, sampled at each note. Defaults to C4.");
    Input select = unipolarIn("Select").help(
        "Choose a card from 0 to 1 at the start of each group of four, overriding automatic "
        "advance.");
    Input hold =
        gateIn("Hold").help("While high repeat the current card, delaying automatic advance.");
    Output pitch =
        pitchOut("Pitch").help("Current melody pitch in octaves from C4, held through rests.");
    Output gate = gateOut("Gate").help("Clock high while this card plays a note.");
    Output velocity =
        unipolarOut("Vel").help("Note level from 0 to 1. Echo fades its repeated pair.");
    Output theme = pitchOut("Theme").help("Original four notes in octaves, even during a rest.");
    Output position = unipolarOut("Card").help(
        "Current card from 0 at the start to 1 at the last, or 0 with one card.");
    Output phrase =
        gateOut("Phrase").help("A 1 ms pulse every four steps, including held cards and rests.");
    Output start = gateOut("Start").help(
        "A 1 ms pulse at the start of the score and each return to card one.");

    const Param& noteAt(int k) {
        if (k == 0) return one;
        if (k == 1) return two;
        if (k == 2) return three;
        return four;
    }
    int sourceFor(int mode, int k) {
        if (mode == 1) return k % 2;
        if (mode == 3 || mode == 5) return 3 - k;
        if (mode == 7) return max(0, 2 - k);
        return k;
    }
    int transform(int mode, int note, int axis, int interval) {
        if (mode == 2) return note + interval;
        if (mode == 4) return axis * 2 - note;
        if (mode == 5) return note - interval;
        return note;
    }
    double strength(int mode, int k) {
        if (mode == 8 || (mode == 6 && k % 2 != 0) || (mode == 7 && k == 3)) return 0.0;
        if (mode == 1 && k > 1) return k == 2 ? 0.52 : 0.37;
        if (mode == 7 && k == 2) return 1.0;
        return k == 0 ? 0.93 : k == 2 ? 0.79 : 0.64;
    }
    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger held;
        Pulse first;
        Pulse begins;
        int step = -1;
        int card = -1;
        int pass = 0;
        int mode = 0;
        double key = 0.0;
        double dry = 0.0;
        double force = 0.0;
        double place = 0.0;
    };
    Array<Voice, 16> voices;
    Shared<int> current;

    void play(Voice& v, int i, int c) {
        v.step = (v.step + 1) % 4;
        if (v.step == 0) {
            int size = roundToInt(length.at(i, c));
            int last = v.card;
            bool advanced = false;
            if (select.connected()) {
                v.card = roundToInt(clamp(select[c][i], 0.0, 1.0) * (size - 1));
                v.pass = 0;
                advanced = v.card != last;
            } else if (v.card < 0 || v.card >= size) {
                v.card = 0;
                v.pass = 0;
                advanced = true;
            } else if (!v.held.high()) {
                ++v.pass;
                if (v.pass >= roundToInt(repeats.at(i, c))) {
                    v.card = wrap(v.card + 1, size);
                    v.pass = 0;
                    advanced = true;
                }
            }
            v.first.fire();
            if (advanced && v.card == 0) v.begins.fire();
            v.place = v.card / (1.0 * max(1, size - 1));
            v.mode = roundToInt(cardAt(v.card).at(i, c));
        }
        int sourceNote = roundToInt(noteAt(sourceFor(v.mode, v.step)).at(i, c));
        int axis = roundToInt(one.at(i, c));
        int pitchStep = transform(v.mode, sourceNote, axis, roundToInt(reach.at(i, c)));
        v.force = strength(v.mode, v.step);
        if (v.force > 0.0) v.key = root[c][i] + pitchStep / 12.0;
        v.dry = root[c][i] + roundToInt(noteAt(v.step).at(i, c)) / 12.0;
        if (c == 0) current.set(v.card * 4 + v.step + 1);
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
                    v.card = -1;
                    v.force = 0.0;
                    v.first.clear();
                    v.begins.clear();
                }
                v.held.rose(hold[c][i]);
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
                if (v.edge.rose(clockLevel)) play(v, i, c);
                pitch[c][i] = v.key;
                gate[c][i] = v.edge.high() && v.force > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                theme[c][i] = v.dry;
                position[c][i] = v.place;
                phrase[c][i] = v.first.next();
                start[c][i] = v.begins.next();
            }
        }
    }
    void panel(Panel& p) {
        p.size(408, 392);
        p.display(8, 32, 392, 128);
        for (int k = 0; k < 4; ++k) p.knob(noteAt(k), 36 + 48 * k, 188);
        p.knob(reach, 252, 188);
        p.knob(length, 312, 188);
        p.knob(repeats, 372, 188);
        for (int k = 0; k < 8; ++k) p.knob(cardAt(k), 36 + 48 * k, 252);
        p.input(clock, 84, 307);
        p.input(reset, 144, 307);
        p.input(root, 204, 307);
        p.input(select, 264, 307);
        p.input(hold, 324, 307);
        p.output(pitch, 36, 354);
        p.output(gate, 92, 354);
        p.output(velocity, 148, 354);
        p.output(theme, 204, 354);
        p.output(position, 260, 354);
        p.output(phrase, 316, 354);
        p.output(start, 372, 354);
    }
    void cardName(Canvas& g, int mode, int x) {
        if (mode == 0) g.fillText("Theme", x, 48);
        if (mode == 1) g.fillText("Echo", x, 48);
        if (mode == 2) g.fillText("Lift", x, 48);
        if (mode == 3) g.fillText("Back", x, 48);
        if (mode == 4) g.fillText("Mirror", x, 48);
        if (mode == 5) g.fillText("Fall", x, 48);
        if (mode == 6) g.fillText("Space", x, 48);
        if (mode == 7) g.fillText("Home", x, 48);
        if (mode == 8) g.fillText("Rest", x, 48);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 392, 128, 5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(10);
        int extent = 22;
        for (int k = 0; k < 8; ++k) {
            int mode = cardAt(k).index();
            for (int j = 0; j < 4; ++j) {
                int sourceNote = noteAt(sourceFor(mode, j)).index();
                int amount = transform(mode, sourceNote, one.index(), reach.index());
                if (strength(mode, j) > 0.0) extent = max(extent, abs(amount));
            }
        }
        for (int k = 0; k < 8; ++k) {
            int x = 12 + k * 48;
            int mode = cardAt(k).index();
            bool playing = current.get() > 0 && (current.get() - 1) / 4 == k;
            g.globalAlpha(k < length.index() ? 1.0 : 0.32);
            g.fillStyle(playing ? Theme::accent : Theme::raised);
            g.fillRoundRect(x + 1, 37, 46, 22, 4);
            g.fillStyle(playing ? Theme::ground : Theme::text);
            cardName(g, mode, x + 24);
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(x + 2, 108, x + 46, 108);
            for (int j = 0; j < 4; ++j) {
                int sourceNote = noteAt(sourceFor(mode, j)).index();
                int amount = transform(mode, sourceNote, one.index(), reach.index());
                double y = 108 - 44.0 * amount / extent;
                double force = strength(mode, j);
                double cx = x + 6 + 12 * j;
                bool active = current.get() == 4 * k + j + 1;
                g.fillStyle(active ? Theme::accent : Theme::modulation);
                if (force > 0.0)
                    g.fillCircle(cx, y, 2.0 + force * 2.0);
                else
                    g.fillRect(cx - 2, 151, 4, 2);
            }
        }
        g.globalAlpha(1);
    }
    void pointer(const Pointer& p) {
        if (!p.over(12, 32, 384, 128)) return;
        int k = floorToInt((p.x() - 12) / 48.0);
        const auto& selected = cardAt(k);
        if (p.action() == PointerAction::Press) {
            if (p.doubleClick())
                selected.reset();
            else
                selected.edit(wrap(selected.index() + (p.shift() ? -1 : 1), 9));
        }
        if (p.action() == PointerAction::Wheel)
            selected.edit(wrap(selected.index() + roundToInt(p.wheel()), 9));
    }
    void factoryPatches(Patches& p) {
        p.add("The long way home")
            .set(one, -5)
            .set(two, 2)
            .set(three, 7)
            .set(four, 4)
            .set(repeats, 2)
            .set(card_6, "fall")
            .set(card_7, "echo");
        p.add("Broken reply")
            .set(one, 0)
            .set(two, 3)
            .set(three, 7)
            .set(four, 10)
            .set(length, 4)
            .set(card_2, "space")
            .set(card_3, "back")
            .set(card_4, "rest");
        p.add("Turning glass")
            .set(length, 6)
            .set(card_1, "mirror")
            .set(card_2, "back")
            .set(card_4, "mirror")
            .set(card_6, "home");
    }
};

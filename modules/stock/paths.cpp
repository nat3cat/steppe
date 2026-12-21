// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Paths : Module {
    static constexpr ModuleInfo info = {
        .name = "Painted Paths",
        .id = "com.suppleaudio.rack.paths",
        .vendor = "Supple Audio",
        .description =
            "Paint notes, velocity and an independent CV loop, then play them from any step.",
        .tags = {"sequencer", "steps", "melody", "cv"}};

    Param length =
        integer("Length", 1, 16, 16)
            .in("Note loop")
            .help("Number of note and velocity steps, starting at First and wrapping at 16.");
    Param first =
        integer("First", 1, 16, 1)
            .in("Note loop")
            .help("First note in the loop. Click a step number above the notes to move it.");
    Param transpose = integer("Shift", -24, 24, 0)
                          .in("Note loop")
                          .help("Transpose by this many semitones on each clock.");
    Param cvLength = integer("CV steps", 1, 16, 7)
                         .in("CV loop")
                         .help("Number of steps in the independent tint loop, including rests.");
    Param cvFirst = integer("CV first", 1, 16, 1)
                        .in("CV loop")
                        .help("First tint step. Shift-click a step number to move it.");
    Param glide =
        milliseconds("CV glide", 0, 2000, 0)
            .in("CV loop")
            .help("Time for a straight slide to the new tint in milliseconds. Zero jumps.");

    Param note_1 =
        integer("Note 1", -12, 12, 0)
            .in("Notes")
            .help("Semitones from Root before Shift. Drag across the top lane to paint a line.");
    Param note_2 = note_1.repeat("Note 2", "note_2", "Notes", 7);
    Param note_3 = note_1.repeat("Note 3", "note_3", "Notes", 3);
    Param note_4 = note_1.repeat("Note 4", "note_4", "Notes", 10);
    Param note_5 = note_1.repeat("Note 5", "note_5", "Notes", 7);
    Param note_6 = note_1.repeat("Note 6", "note_6", "Notes", 0);
    Param note_7 = note_1.repeat("Note 7", "note_7", "Notes", -2);
    Param note_8 = note_1.repeat("Note 8", "note_8", "Notes", -5);
    Param note_9 = note_1.repeat("Note 9", "note_9", "Notes", 0);
    Param note_10 = note_1.repeat("Note 10", "note_10", "Notes", 3);
    Param note_11 = note_1.repeat("Note 11", "note_11", "Notes", 7);
    Param note_12 = note_1.repeat("Note 12", "note_12", "Notes", 12);
    Param note_13 = note_1.repeat("Note 13", "note_13", "Notes", 10);
    Param note_14 = note_1.repeat("Note 14", "note_14", "Notes", 7);
    Param note_15 = note_1.repeat("Note 15", "note_15", "Notes", 3);
    Param note_16 = note_1.repeat("Note 16", "note_16", "Notes", -2);
    const Param& noteAt(int k) {
        if (k == 0) return note_1;
        if (k == 1) return note_2;
        if (k == 2) return note_3;
        if (k == 3) return note_4;
        if (k == 4) return note_5;
        if (k == 5) return note_6;
        if (k == 6) return note_7;
        if (k == 7) return note_8;
        if (k == 8) return note_9;
        if (k == 9) return note_10;
        if (k == 10) return note_11;
        if (k == 11) return note_12;
        if (k == 12) return note_13;
        if (k == 13) return note_14;
        if (k == 14) return note_15;
        return note_16;
    }

    Param hit_1 = integer("Hit 1", 0, 127, 112)
                      .in("Velocity")
                      .help(
                          "MIDI velocity, with zero for a rest. Paint the middle lane or drag "
                          "along its floor to erase.");
    Param hit_2 = hit_1.repeat("Hit 2", "hit_2", "Velocity", 59);
    Param hit_3 = hit_1.repeat("Hit 3", "hit_3", "Velocity", 0);
    Param hit_4 = hit_1.repeat("Hit 4", "hit_4", "Velocity", 87);
    Param hit_5 = hit_1.repeat("Hit 5", "hit_5", "Velocity", 76);
    Param hit_6 = hit_1.repeat("Hit 6", "hit_6", "Velocity", 0);
    Param hit_7 = hit_1.repeat("Hit 7", "hit_7", "Velocity", 70);
    Param hit_8 = hit_1.repeat("Hit 8", "hit_8", "Velocity", 53);
    Param hit_9 = hit_1.repeat("Hit 9", "hit_9", "Velocity", 103);
    Param hit_10 = hit_1.repeat("Hit 10", "hit_10", "Velocity", 0);
    Param hit_11 = hit_1.repeat("Hit 11", "hit_11", "Velocity", 60);
    Param hit_12 = hit_1.repeat("Hit 12", "hit_12", "Velocity", 96);
    Param hit_13 = hit_1.repeat("Hit 13", "hit_13", "Velocity", 0);
    Param hit_14 = hit_1.repeat("Hit 14", "hit_14", "Velocity", 66);
    Param hit_15 = hit_1.repeat("Hit 15", "hit_15", "Velocity", 73);
    Param hit_16 = hit_1.repeat("Hit 16", "hit_16", "Velocity", 40);
    const Param& hitAt(int k) {
        if (k == 0) return hit_1;
        if (k == 1) return hit_2;
        if (k == 2) return hit_3;
        if (k == 3) return hit_4;
        if (k == 4) return hit_5;
        if (k == 5) return hit_6;
        if (k == 6) return hit_7;
        if (k == 7) return hit_8;
        if (k == 8) return hit_9;
        if (k == 9) return hit_10;
        if (k == 10) return hit_11;
        if (k == 11) return hit_12;
        if (k == 12) return hit_13;
        if (k == 13) return hit_14;
        if (k == 14) return hit_15;
        return hit_16;
    }

    Param tint_1 =
        continuous("Tint 1", -1, 1, -0.5)
            .in("Tint")
            .help("CV from -1 to 1, independent of the notes. Paint the bottom lane to set it.");
    Param tint_2 = tint_1.repeat("Tint 2", "tint_2", "Tint", -0.25);
    Param tint_3 = tint_1.repeat("Tint 3", "tint_3", "Tint", 0.5);
    Param tint_4 = tint_1.repeat("Tint 4", "tint_4", "Tint", 0.8);
    Param tint_5 = tint_1.repeat("Tint 5", "tint_5", "Tint", 0.25);
    Param tint_6 = tint_1.repeat("Tint 6", "tint_6", "Tint", 0);
    Param tint_7 = tint_1.repeat("Tint 7", "tint_7", "Tint", -0.35);
    Param tint_8 = tint_1.repeat("Tint 8", "tint_8", "Tint", -0.75);
    Param tint_9 = tint_1.repeat("Tint 9", "tint_9", "Tint", 0.5);
    Param tint_10 = tint_1.repeat("Tint 10", "tint_10", "Tint", 0.1);
    Param tint_11 = tint_1.repeat("Tint 11", "tint_11", "Tint", 0.6);
    Param tint_12 = tint_1.repeat("Tint 12", "tint_12", "Tint", -0.5);
    Param tint_13 = tint_1.repeat("Tint 13", "tint_13", "Tint", 0.75);
    Param tint_14 = tint_1.repeat("Tint 14", "tint_14", "Tint", -0.25);
    Param tint_15 = tint_1.repeat("Tint 15", "tint_15", "Tint", 0.25);
    Param tint_16 = tint_1.repeat("Tint 16", "tint_16", "Tint", 0);
    const Param& tintAt(int k) {
        if (k == 0) return tint_1;
        if (k == 1) return tint_2;
        if (k == 2) return tint_3;
        if (k == 3) return tint_4;
        if (k == 4) return tint_5;
        if (k == 5) return tint_6;
        if (k == 6) return tint_7;
        if (k == 7) return tint_8;
        if (k == 8) return tint_9;
        if (k == 9) return tint_10;
        if (k == 10) return tint_11;
        if (k == 11) return tint_12;
        if (k == 12) return tint_13;
        if (k == 13) return tint_14;
        if (k == 14) return tint_15;
        return tint_16;
    }

    Input clock = gateIn("Clock").help(
        "Advances both loops on each rise. Gate follows the high time. Unpatched plays song "
        "eighths.");
    Input reset = gateIn("Reset").help(
        "Return both loops to their first step on the next clock, including a simultaneous one.");
    Input root =
        pitchIn("Root").help("Base pitch in octaves, sampled with each step. Defaults to C4.");
    Input reverse =
        gateIn("Back").help("While high, move backwards in both loops after the first step.");
    Input address = unipolarIn("Pick").help(
        "At each clock select a note from first to last with 0 to 1. Tint keeps moving.");
    Output pitch = pitchOut("Pitch").help("Current note in octaves from C4, held through rests.");
    Output gate = gateOut("Gate").help("Clock high for a note and low for a rest.");
    Output velocity = unipolarOut("Vel").help("Hit divided by 127, zero on rests.");
    Output cv = cvOut("Tint").help("The independent tint loop from -1 to 1, with optional glide.");
    Output start =
        gateOut("Start").help("A 1 ms pulse on the first step of the note loop, even on a rest.");
    Output position = unipolarOut("Step").help(
        "Note position from 0 at First to 1 at the last step, or 0 for a single step.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger back;
        Pulse home;
        int slot = -1;
        int shade = -1;
        double note = 0.0;
        double force = 0.0;
        double value = 0.0;
        double target = 0.0;
        double distance = 0.0;
        int remaining = 0;
        double place = 0.0;
    };
    Array<Voice, 16> voices;
    Shared<int> current;
    Shared<int> colour;

    void advance(Voice& v, int i, int c) {
        int n = roundToInt(length.at(i, c));
        int m = roundToInt(cvLength.at(i, c));
        int dir = v.back.high() ? -1 : 1;
        v.slot = v.slot < 0 ? 0 : wrap(v.slot + dir, n);
        if (address.connected()) v.slot = roundToInt(clamp(address[c][i], 0.0, 1.0) * (n - 1));
        v.place = v.slot / (1.0 * max(1, n - 1));
        if (v.slot == 0) v.home.fire();
        int k = (v.slot + roundToInt(first.at(i, c)) - 1) % 16;
        v.force = roundToInt(hitAt(k).at(i, c)) / 127.0;
        if (v.force > 0.0)
            v.note = root[c][i] +
                     (roundToInt(noteAt(k).at(i, c)) + roundToInt(transpose.at(i, c))) / 12.0;

        bool initial = v.shade < 0;
        v.shade = initial ? 0 : wrap(v.shade + dir, m);
        int j = (v.shade + roundToInt(cvFirst.at(i, c)) - 1) % 16;
        v.target = tintAt(j).at(i, c);
        v.remaining = initial ? 0 : roundToInt(glide.at(i, c) * sampleRate() * 0.001);
        if (v.remaining == 0)
            v.value = v.target;
        else
            v.distance = (v.target - v.value) / v.remaining;
        if (c == 0) {
            current.set(k + 1);
            colour.set(j + 1);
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
                    v.slot = -1;
                    v.shade = -1;
                    v.force = 0.0;
                    v.home.clear();
                    if (c == 0) {
                        current.set(0);
                        colour.set(0);
                    }
                }
                v.back.rose(reverse[c][i]);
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
                if (v.edge.rose(clockLevel)) advance(v, i, c);
                if (v.remaining > 0) {
                    --v.remaining;
                    v.value = v.remaining == 0 ? v.target : v.value + v.distance;
                }
                pitch[c][i] = v.note;
                gate[c][i] = v.edge.high() && v.force > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                cv[c][i] = v.value;
                start[c][i] = v.home.next();
                position[c][i] = v.place;
            }
        }
    }

    void panel(Panel& p) {
        p.size(784, 524);
        p.display(8, 32, 768, 230);
        for (int k = 0; k < 16; ++k) {
            int x = 32 + 48 * k;
            p.knob(noteAt(k), x, 286, 28);
            p.knob(hitAt(k), x, 350, 28);
            p.knob(tintAt(k), x, 414, 28);
        }
        p.knob(length, 34, 477);
        p.knob(first, 86, 477);
        p.knob(transpose, 138, 477);
        p.knob(cvLength, 199, 477);
        p.knob(cvFirst, 252, 477);
        p.knob(glide, 305, 477);
        p.input(clock, 356, 478);
        p.input(reset, 394, 478);
        p.input(root, 432, 478);
        p.input(reverse, 470, 478);
        p.input(address, 508, 478);
        p.output(pitch, 562, 478);
        p.output(gate, 602, 478);
        p.output(velocity, 642, 478);
        p.output(cv, 682, 478);
        p.output(start, 722, 478);
        p.output(position, 762, 478);
    }

    // Show the written pitches before any incoming Root transposition.
    void noteLabel(Canvas& g, int midi, int x, int y) {
        int key = midi % 12;
        int octave = midi / 12 - 1;
        if (key == 0) g.fillText(format("C%d", octave), x, y);
        if (key == 1) g.fillText(format("C#%d", octave), x, y);
        if (key == 2) g.fillText(format("D%d", octave), x, y);
        if (key == 3) g.fillText(format("D#%d", octave), x, y);
        if (key == 4) g.fillText(format("E%d", octave), x, y);
        if (key == 5) g.fillText(format("F%d", octave), x, y);
        if (key == 6) g.fillText(format("F#%d", octave), x, y);
        if (key == 7) g.fillText(format("G%d", octave), x, y);
        if (key == 8) g.fillText(format("G#%d", octave), x, y);
        if (key == 9) g.fillText(format("A%d", octave), x, y);
        if (key == 10) g.fillText(format("A#%d", octave), x, y);
        if (key == 11) g.fillText(format("B%d", octave), x, y);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 768, 230, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        for (int k = 0; k < 16; ++k) {
            int x = 32 + k * 48;
            bool live = current.get() == k + 1;
            bool active = wrap(k + 1 - first.index(), 16) < length.index();
            bool tinted = wrap(k + 1 - cvFirst.index(), 16) < cvLength.index();
            g.fillStyle(k / 4 % 2 == 0 ? Theme::raised : Theme::surface);
            g.fillRoundRect(x - 23, 55, 46, 109, 3);
            g.fillRoundRect(x - 23, 167, 46, 39, 3);
            g.fillRoundRect(x - 23, 209, 46, 49, 3);
            if (live) {
                g.fillStyle(Theme::accent);
                g.fillRoundRect(x - 21, 35, 42, 16, 5);
            }
            g.fillStyle(live ? Theme::ground : active ? Theme::text : Theme::textFaint);
            g.fillText(format("%d", k + 1), x, 43);
            if (k + 1 == first.index()) g.fillCircle(x - 14, 43, 2.5);
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(x - 21, 109, x + 21, 109);
            g.strokeLine(x - 21, 233, x + 21, 233);
            g.globalAlpha(active ? 1.0 : 0.36);
            int h = hitAt(k).index();
            int y = 109 - noteAt(k).index() * 4;
            g.fillStyle(live ? Theme::accent : Theme::accent2);
            if (h != 0) {
                g.fillRoundRect(x - 18, y - 4, 36, 8, 3);
                double height = 34.0 * h / 127.0;
                g.fillRoundRect(x - 18, 203 - height, 36, height, 2);
                g.fillStyle(height > 14.0 ? Theme::ground : Theme::text);
                g.fillText(format("%d", h), x, height > 14.0 ? 195 : 179);
            } else {
                g.setStroke(Theme::textFaint, 1.5);
                g.strokeRoundRect(x - 18, y - 4, 36, 8, 3);
                g.fillStyle(Theme::textMuted);
                g.fillText("rest", x, 187);
            }
            g.fillStyle(h == 0 ? Theme::textFaint : Theme::text);
            noteLabel(g, 60 + noteAt(k).index() + transpose.index(), x, y < 131 ? 151 : 67);
            g.globalAlpha(tinted ? 1.0 : 0.36);
            double amount = tintAt(k).value() * 21.0;
            g.fillStyle(colour.get() == k + 1 ? Theme::accent : Theme::modulation);
            g.fillRoundRect(x - 18, 233 - max(0.0, amount), 36, max(1.5, abs(amount)), 2);
            if (k + 1 == cvFirst.index()) g.fillCircle(x - 19, 215, 2);
            g.globalAlpha(1);
        }
    }

    // One continuous stroke writes skipped columns too, even on a fast drag.
    int lane = 0;
    double lastX = 0, lastY = 0;
    void paintStep(int k, double y) {
        if (lane == 1) noteAt(k).edit(clamp(roundToInt((109.0 - y) / 4.0), -12, 12));
        if (lane == 2) hitAt(k).edit(clamp(roundToInt((203.0 - y) * 127.0 / 34.0), 0, 127));
        if (lane == 3) tintAt(k).edit(clamp((233.0 - y) / 21.0, -1.0, 1.0));
    }
    void pointer(const Pointer& p) {
        int k = clamp(floorToInt((p.x() - 8) / 48.0), 0, 15);
        const double x = clamp((p.x() - 32.0) / 48.0, 0.0, 15.0);
        int row = p.y() < 54 ? 0 : p.y() < 166 ? 1 : p.y() < 208 ? 2 : 3;
        if (p.action() == PointerAction::Release) lane = 0;
        if (p.action() == PointerAction::Press && p.over(8, 32, 768, 230)) {
            lane = 0;
            if (row == 0) {
                if (p.shift())
                    cvFirst.edit(k + 1);
                else
                    first.edit(k + 1);
            } else if (p.doubleClick()) {
                if (row == 1) noteAt(k).reset();
                if (row == 2) hitAt(k).reset();
                if (row == 3) tintAt(k).reset();
            } else {
                lastX = x;
                lastY = p.y();
                lane = row;
                paintStep(k, lastY);
            }
        }
        if (p.action() == PointerAction::Drag && lane != 0) {
            if (x == lastX || roundToInt(lastX) == k) {
                paintStep(k, p.y());
            } else {
                for (int j = 0; j < 16; ++j) {
                    const double t = (j - lastX) / (x - lastX);
                    if (t > 0.0 && t <= 1.0)
                        paintStep(j, lerp(lastY, p.y(), t));
                    else if (j == k)
                        paintStep(k, p.y());
                }
            }
            lastX = x;
            lastY = p.y();
        }
        if (p.action() == PointerAction::Wheel && p.over(8, 54, 768, 208)) {
            if (row == 1) noteAt(k).edit(noteAt(k).index() + p.wheel());
            if (row == 2) hitAt(k).edit(hitAt(k).index() + p.wheel() * (p.shift() ? 1 : 8));
            if (row == 3) tintAt(k).edit(tintAt(k).value() + p.wheel() * (p.shift() ? 0.01 : 0.1));
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Five past seven")
            .set(length, 7)
            .set(cvLength, 5)
            .set(glide, 130)
            .set(note_4, 5)
            .set(note_7, 2)
            .set(hit_3, 86);
        p.add("Low lanterns")
            .set(transpose, -12)
            .set(length, 8)
            .set(note_2, 0)
            .set(note_4, 7)
            .set(note_5, -5)
            .set(hit_7, 0)
            .set(cvLength, 16);
        p.add("Coming home")
            .set(first, 12)
            .set(length, 9)
            .set(cvFirst, 4)
            .set(cvLength, 9)
            .set(glide, 600);
    }
};

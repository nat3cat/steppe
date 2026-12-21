// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Remember the matching pads on each attack. A bend during a held
// note must neither move that hit to another drum nor leave it stuck.
struct Keysplit : Module {
    static constexpr ModuleInfo info = {
        .name = "Drum Map",
        .id = "com.suppleaudio.rack.keysplit",
        .vendor = "Supple Audio",
        .description =
            "Split keyboard notes into six velocity-sensitive triggers and a spare melody.",
        .tags = {"routing", "notes", "drums", "midi"}};
    Param keyA =
        integer("A", 0, 127, 36)
            .in("Keys")
            .help("Note for the first pad. Click a pad display to assign the last note played.");
    Param keyB = integer("B", 0, 127, 38).in("Keys").help("Note for the second pad, initially D2.");
    Param keyC = integer("C", 0, 127, 42).in("Keys").help("Note for the third pad, initially F#2.");
    Param keyD =
        integer("D", 0, 127, 46).in("Keys").help("Note for the fourth pad, initially A#2.");
    Param keyE = integer("E", 0, 127, 41).in("Keys").help("Note for the fifth pad, initially F2.");
    Param keyF = integer("F", 0, 127, 49).in("Keys").help("Note for the sixth pad, initially C#3.");
    Param sustain = toggle("Gates", false)
                        .help("Follow the held keys. Off sends one millisecond on each new note.");
    Input pitch = pitchIn("Pitch").help(
        "Polyphonic pitch, rounded to semitones at the attack. Zero is key 60.");
    Input gate =
        gateIn("Gate").help("One gate per note. Each rising edge strikes every matching pad.");
    Input velocity = unipolarIn("Vel").normal(0.8).help(
        "Strength of the strike, normally 0.8. Simultaneous hits take the strongest.");
    Outputs<6> hit = gateOut("Hit").help(
        "Mono trigger or gate. Another attack inserts one low sample before opening again.");
    Outputs<6> level = unipolarOut("Vel").help("Last velocity held through the tail.");
    Output spare = gateOut("Rest").help(
        "Original poly gates for keys assigned to no pad. Pair with the incoming Pitch and Vel.");
    Array<Trigger, 16> played;
    Array<int, 16> pads;
    Array<Pulse, 6> tick;
    Array<double, 6> touch;
    Array<bool, 6> high;
    SharedArray<double, 6> lamp;
    Shared<int> last;
    Shared<bool> learned;
    int previousWidth = 0;
    void process(int frames) {
        const int n = max(1, max(gate.channels(), pitch.channels()));
        spare.setChannels(n);
        for (int c = n; c < previousWidth; ++c) {
            played[c].clear();
            pads[c] = 0;
        }
        previousWidth = n;
        const double fade = 7.0 / sampleRate();
        for (int k = 0; k < 6; ++k) {
            hit[k].setChannels(1);
            level[k].setChannels(1);
        }
        for (int i = 0; i < frames; ++i) {
            int active = 0, attacks = 0;
            for (int c = 0; c < n; ++c) {
                if (played[c].rose(gate[c][i])) {
                    const int key = clamp(roundToInt(60 + 12 * pitch[c][i]), 0, 127);
                    last.set(key);
                    learned.set(true);
                    const int mask = (key == roundToInt(keyA.at(i, 0)) ? 1 : 0) +
                                     (key == roundToInt(keyB.at(i, 0)) ? 2 : 0) +
                                     (key == roundToInt(keyC.at(i, 0)) ? 4 : 0) +
                                     (key == roundToInt(keyD.at(i, 0)) ? 8 : 0) +
                                     (key == roundToInt(keyE.at(i, 0)) ? 16 : 0) +
                                     (key == roundToInt(keyF.at(i, 0)) ? 32 : 0);
                    for (int k = 0; k < 6; ++k) {
                        if (bit(mask, k) == 0) continue;
                        const double v = clamp(velocity[c][i], 0.0, 1.0);
                        touch[k] = bit(attacks, k) == 0 ? v : max(touch[k], v);
                    }
                    pads[c] = mask;
                    attacks = attacks | mask;
                }
                if (!played[c].high()) pads[c] = 0;
                active = active | pads[c];
                spare[c][i] = pads[c] == 0 && played[c].high() ? 1.0 : 0.0;
            }
            for (int k = 0; k < 6; ++k) {
                const bool start = bit(attacks, k) != 0;
                const bool gap = start && high[k];
                if (start) tick[k].fire();
                const bool pulse = !gap && tick[k].next() > 0.5;
                high[k] = !gap && (sustain.on() ? bit(active, k) != 0 : pulse);
                hit[k][0][i] = high[k] ? 1.0 : 0.0;
                level[k][0][i] = touch[k];
                lamp[k] = start ? 1.0 : max(0.0, lamp[k] - fade);
            }
        }
    }
    void panel(Panel& p) {
        p.size(306, 254);
        p.input(pitch, 28, 45);
        p.input(gate, 78, 45);
        p.input(velocity, 128, 45);
        p.toggle(sustain, 159, 36, 90, 20);
        p.output(spare, 278, 45);
        p.display(5, 134, 296, 23);
        p.knob(keyA, 28, 98);
        p.knob(keyB, 78, 98);
        p.knob(keyC, 128, 98);
        p.knob(keyD, 178, 98);
        p.knob(keyE, 228, 98);
        p.knob(keyF, 278, 98);
        for (int k = 0; k < 6; ++k) {
            p.output(hit[k], 28 + 50 * k, 176);
            p.output(level[k], 28 + 50 * k, 218);
        }
    }
    void draw(Canvas& g) {
        Array<const char*, 12> names;
        names[0] = "C";
        names[1] = "C#";
        names[2] = "D";
        names[3] = "D#";
        names[4] = "E";
        names[5] = "F";
        names[6] = "F#";
        names[7] = "G";
        names[8] = "G#";
        names[9] = "A";
        names[10] = "A#";
        names[11] = "B";
        g.monoFont(10);
        g.textAlign(TextAlign::Center);
        Array<int, 6> keys;
        keys[0] = keyA.index();
        keys[1] = keyB.index();
        keys[2] = keyC.index();
        keys[3] = keyD.index();
        keys[4] = keyE.index();
        keys[5] = keyF.index();
        for (int k = 0; k < 6; ++k) {
            const double x = 28 + 50 * k;
            const int key = keys[k];
            g.fillStyle(lamp[k] > 0.01 ? Theme::accent : Theme::recess);
            g.fillRoundRect(x - 21, 136, 42, 18, 3);
            g.fillStyle(lamp[k] > 0.01 ? Theme::recess : Theme::text);
            g.fillText(names[imod(key, 12)], x - 5, 149);
            g.fillText(format("%d", idiv(key, 12) - 1), x + 8, 149);
        }
    }
    void pointer(const Pointer& p) {
        if (!learned.get() || p.action() != PointerAction::Press || !p.over(5, 134, 296, 23))
            return;
        const int k = roundToInt((p.x() - 28) / 50);
        if (k == 0) keyA.edit(last.get());
        if (k == 1) keyB.edit(last.get());
        if (k == 2) keyC.edit(last.get());
        if (k == 3) keyD.edit(last.get());
        if (k == 4) keyE.edit(last.get());
        if (k == 5) keyF.edit(last.get());
    }
    void factoryPatches(Patches& p) {
        p.add("White keys")
            .set(keyA, 60)
            .set(keyB, 62)
            .set(keyC, 64)
            .set(keyD, 65)
            .set(keyE, 67)
            .set(keyF, 69);
        p.add("Six in a row").set(keyB, 37).set(keyC, 38).set(keyD, 39).set(keyE, 40).set(keyF, 41);
    }
};

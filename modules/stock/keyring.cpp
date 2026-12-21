// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct KeyRing : Module {
    static constexpr ModuleInfo info = {
        .name = "Key Ring",
        .id = "com.suppleaudio.rack.keyring",
        .vendor = "Supple Audio",
        .description = "Build a scale, rotate its modes and share every degree on one pitch cable.",
        .tags = {"pitch", "scale", "quantizer", "modes"}};

    Param root =
        choice("Root", {"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"}, 0)
            .in("Key")
            .help("First note of the scale, above Base. Click a note in the strip to choose it.");
    Param mode = choice("Mode",
                        {"Ionian", "Dorian", "Phrygian", "Lydian", "Mixolydian", "Aeolian",
                         "Locrian", "VIII", "IX", "X", "XI", "XII"},
                        0)
                     .in("Key")
                     .help(
                         "Start on this degree and move it to Root. Names fit the white keys. "
                         "Short scales wrap.");
    Param aim =
        choice("Aim", {"Near", "Down", "Up"}, 0)
            .in("Key")
            .help("Snap to the nearest degree (ties go up), the one below or the one above.");
    Param keyC = toggle("C", true).in("Pattern").help(
        "Include this key before rotation. Clearing every key leaves the root.");
    Param keyDb = keyC.repeat("Db", "key_db", "Pattern", false);
    Param keyD = keyC.repeat("D", "key_d", "Pattern");
    Param keyEb = keyC.repeat("Eb", "key_eb", "Pattern", false);
    Param keyE = keyC.repeat("E", "key_e", "Pattern");
    Param keyF = keyC.repeat("F", "key_f", "Pattern");
    Param keyGb = keyC.repeat("Gb", "key_gb", "Pattern", false);
    Param keyG = keyC.repeat("G", "key_g", "Pattern");
    Param keyAb = keyC.repeat("Ab", "key_ab", "Pattern", false);
    Param keyA = keyC.repeat("A", "key_a", "Pattern");
    Param keyBb = keyC.repeat("Bb", "key_bb", "Pattern", false);
    Param keyB = keyC.repeat("B", "key_b", "Pattern");

    Input in =
        pitchIn("In").help("Notes to quantize, in octaves from C4. A slow wave makes a melody.");
    Input strike =
        gateIn("Strike").help("Sample each note on a rise. Leave open to follow In continuously.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Velocity per note from 0 to 1, normally 0.8.");
    Input base = pitchIn("Base").help(
        "Shift the whole key in octaves, including fine tuning. First channel only.");
    Output pitch =
        pitchOut("Pitch").help("Quantized melody in octaves from C4, one note per input voice.");
    Output gate =
        gateOut("Gate").help("Follows Strike or gives a 1 ms trigger at each new degree.");
    Output velocity = unipolarOut("Vel").help("Touch at the attack, or live when Strike is open.");
    Output scale = pitchOut("Scale").help(
        "One ascending octave of the key, one channel per degree from Root. Uses the first Root "
        "and Mode controls.");

    struct Pattern {
        Array<int, 12> keys;
        int count = 0;

        void read(int mask) {
            count = 0;
            for (int k = 0; k < 12; ++k)
                if (bit(mask, k) != 0) {
                    keys[count] = k;
                    ++count;
                }
            if (count == 0) {
                keys[0] = 0;
                count = 1;
            }
        }
        int offset(int start, int degree) {
            return wrap(keys[imod(start + degree, count)] - keys[start], 12);
        }
    };
    const Param& key(int k) {
        if (k == 0) return keyC;
        if (k == 1) return keyDb;
        if (k == 2) return keyD;
        if (k == 3) return keyEb;
        if (k == 4) return keyE;
        if (k == 5) return keyF;
        if (k == 6) return keyGb;
        if (k == 7) return keyG;
        if (k == 8) return keyAb;
        if (k == 9) return keyA;
        if (k == 10) return keyBb;
        return keyB;
    }
    int pattern() {
        int mask = 0;
        for (int k = 0; k < 12; ++k)
            if (key(k).on()) mask = mask | shl(1, k);
        return mask;
    }

    struct Voice {
        Trigger edge;
        Pulse hit;
        bool ready = false;
        int glow = 0;
        double note = 0.0;
        double level = 0.0;
    };
    Array<Voice, 16> voices;
    int previousWidth = 0;
    Shared<int> sounding;
    Shared<int> rootOffset;
    Shared<int> rotation;

    void process(int frames) {
        if (channels() < previousWidth) {
            Voice released;
            for (int c = channels(); c < previousWidth; ++c) voices[c] = released;
        }
        previousWidth = channels();
        Pattern notes;
        notes.read(pattern());
        scale.setChannels(notes.count);
        const bool played = strike.connected();
        Array<int, 13> steps;
        int last = -1;
        for (int i = 0; i < frames; ++i) {
            const int start = imod(roundToInt(mode.at(i, 0)), notes.count);
            if (last != start) {
                for (int k = 0; k < notes.count; ++k) steps[k] = notes.offset(start, k);
                steps[notes.count] = 12;
                last = start;
            }
            const double origin = base[0][i] + roundToInt(root.at(i, 0)) / 12.0;
            for (int k = 0; k < notes.count; ++k) scale[k][i] = origin + steps[k] / 12.0;
            int lit = 0;
            for (int c = 0; c < channels(); ++c) {
                Voice& v = voices[c];
                const bool attack = v.edge.rose(strike[c][i]);
                // Keep a short trigger visible through a display refresh.
                if (attack)
                    v.glow = roundToInt(sampleRate() * 0.08);
                else if (v.glow > 0)
                    --v.glow;
                if (!played || attack || !v.ready) {
                    const double x = in[c][i] - origin;
                    const double octave = floor(x + 1.0e-10);
                    const double target = (x - octave) * 12.0;
                    int k = 0;
                    while (k + 1 < notes.count && steps[k + 1] <= target + 1.0e-9) ++k;
                    const int how = roundToInt(aim.at(i, c));
                    const bool up =
                        how == 2 ? target > steps[k] + 1.0e-9
                                 : how == 0 && 2.0 * target >= steps[k] + steps[k + 1] - 1.0e-9;
                    const double next = origin + octave + steps[k + (up ? 1 : 0)] / 12.0;
                    if (!played && (!v.ready || abs(next - v.note) > 1.0e-9)) v.hit.fire();
                    v.note = next;
                    v.level = clamp(touch[c][i], 0.0, 1.0);
                    v.ready = true;
                }
                pitch[c][i] = v.note;
                velocity[c][i] = v.level;
                const double trigger = v.hit.next();
                gate[c][i] = played ? (v.edge.high() ? 1.0 : 0.0) : trigger;
                if (i == frames - 1 && (!played || v.edge.high() || v.glow > 0))
                    lit = lit | shl(1, wrap(roundToInt(v.note * 12.0), 12));
            }
            if (i == frames - 1) {
                sounding.set(lit);
                rootOffset.set(wrap(roundToInt(origin * 12.0), 12) - root.index());
                rotation.set(roundToInt(mode.at(i, 0)) - mode.index());
            }
        }
    }

    void panel(Panel& p) {
        p.size(272, 294);
        p.display(8, 32, 256, 54);
        p.choice(root, 10, 94, 56, 24);
        p.choice(mode, 72, 94, 92, 24);
        p.choice(aim, 170, 94, 92, 24);
        p.toggle(keyDb, 29, 128, 32, 22);
        p.toggle(keyEb, 65, 128, 32, 22);
        p.toggle(keyGb, 137, 128, 32, 22);
        p.toggle(keyAb, 173, 128, 32, 22);
        p.toggle(keyBb, 209, 128, 32, 22);
        p.toggle(keyC, 11, 154, 32, 22);
        p.toggle(keyD, 47, 154, 32, 22);
        p.toggle(keyE, 83, 154, 32, 22);
        p.toggle(keyF, 119, 154, 32, 22);
        p.toggle(keyG, 155, 154, 32, 22);
        p.toggle(keyA, 191, 154, 32, 22);
        p.toggle(keyB, 227, 154, 32, 22);
        p.input(in, 43, 203);
        p.input(strike, 105, 203);
        p.input(touch, 167, 203);
        p.input(base, 229, 203);
        p.output(pitch, 43, 255);
        p.output(gate, 105, 255);
        p.output(velocity, 167, 255);
        p.output(scale, 229, 255);
    }
    void draw(Canvas& g) {
        Pattern notes;
        notes.read(pattern());
        const int start = wrap(mode.index() + rotation.get(), notes.count);
        const int first = wrap(root.index() + rootOffset.get(), 12);
        g.shadedWell(8, 32, 256, 54, Theme::ground, Theme::recess);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        for (int k = 0; k < 12; ++k) {
            const double x = 20.5 + 21.0 * k;
            int degree = 0;
            for (int j = 0; j < notes.count; ++j)
                if ((first + notes.offset(start, j)) % 12 == k) degree = j + 1;
            g.fillStyle(degree == 1 ? Theme::accent
                                    : (degree > 0 ? Theme::modulation : Theme::raised));
            g.fillRoundRect(x - 9, 38, 18, 25, 3);
            g.fillStyle(degree > 0 ? Theme::ground : Theme::textMuted);
            g.fillText(key(k).name(), x, 51);
            if (degree > 0) {
                g.fillStyle(Theme::text);
                g.fillText(format("%d", degree), x, 73);
            }
            if (bit(sounding.get(), k) != 0) {
                g.fillStyle(Theme::accent2);
                g.fillRoundRect(x - 7, 59, 14, 3, 1.5);
            }
        }
    }
    void pointer(const Pointer& p) {
        if ((p.action() == PointerAction::Press || p.action() == PointerAction::Drag) &&
            p.over(10, 38, 252, 25))
            root.edit(wrap(floorToInt((p.x() - 10.0) / 21.0) - rootOffset.get(), 12));
    }
    void factoryPatches(Patches& p) {
        p.add("Dorian in D").set(root, 2).set(mode, 1);
        p.add("Major pentatonic").set(keyF, false).set(keyB, false);
        p.add("Harmonic minor").set(keyE, false).set(keyEb, true).set(keyA, false).set(keyAb, true);
        p.add("Whole tone")
            .set(keyF, false)
            .set(keyGb, true)
            .set(keyG, false)
            .set(keyAb, true)
            .set(keyA, false)
            .set(keyBb, true)
            .set(keyB, false);
    }
};

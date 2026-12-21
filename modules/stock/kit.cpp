// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Drum Map performs the opposite conversion. One rhythm per input
// becomes one voice on each of the three note cables.
struct Kit : Module {
    static constexpr ModuleInfo info = {
        .name = "Kit Writer",
        .id = "com.suppleaudio.rack.kit",
        .vendor = "Supple Audio",
        .description =
            "Turn six rhythms into one drum part to capture, play or send to an instrument.",
        .tags = {"rhythm", "drums", "notes", "midi"}};
    Param keyA =
        integer("A", 0, 127, 36)
            .in("Keys")
            .help("MIDI key on this lane at each hit. The default mapping matches Drum Map.");
    Param keyB = keyA.repeat("B", "key_b", "Keys", 38);
    Param keyC = keyA.repeat("C", "key_c", "Keys", 42);
    Param keyD = keyA.repeat("D", "key_d", "Keys", 46);
    Param keyE = keyA.repeat("E", "key_e", "Keys", 41);
    Param keyF = keyA.repeat("F", "key_f", "Keys", 49);
    Params<6> level = percent("Vel", 75)
                          .in("Dynamics")
                          .help(
                              "Strength before the shared accent and variation. Set to zero to "
                              "mute this player.");
    Param time = milliseconds("Length", 0, 2000, 35)
                     .in("Play")
                     .help("Gate length in ms at each hit. At zero, follow the incoming gates.");
    Param vary = percent("Vary", 12)
                     .in("Play")
                     .help(
                         "Random variation around each strength. Every part has its own repeatable "
                         "sequence.");
    Param emphasis =
        percent("Accent", 30, -100, 100)
            .in("Play")
            .help("Add this much velocity for a full Accent input. Each hit saturates at one.");
    Inputs<6> hit = gateIn("Hit").help(
        "One rhythm per drum. The first channel of each jack fires its key on a rise.");
    Input accent =
        cvIn("Accent").help("Signed accent amount, either shared or a separate accent per drum.");
    Input reset = gateIn("Reset").help(
        "Release notes and restart each random sequence before playing simultaneous hits.");
    Output pitch = pitchOut("Pitch").help(
        "MIDI key as a pitch relative to C4, latched at each hit. One channel per position through "
        "the last connected Hit.");
    Output gate = gateOut("Gate").help(
        "Note gates with a single low sample before repeated attacks. Send to Note Out or "
        "Capture.");
    Output velocity = unipolarOut("Vel").help("Attack strength per voice, held through release.");
    Output any = gateOut("Any").help("One mono trigger for a hit on any active lane.");
    Output together = unipolarOut("Stack").help(
        "Number of simultaneous hits divided by the number of lanes, held to the next strike.");

    struct Lane {
        Trigger edge;
        Random rng;
        int remaining = 0;
        bool high = false;
        double note = 0.0, strength = 0.0;
    };
    Array<Lane, 6> players;
    Trigger restart;
    Pulse tick;
    double amount = 0.0;
    SharedArray<double, 6> lamp;

    void restartLanes() {
        for (int c = 0; c < 6; ++c) {
            players[c].rng.seed(seed() + 2003 * c);
            players[c].remaining = 0;
        }
        amount = 0.0;
        tick.clear();
    }
    void prepare() { restartLanes(); }
    double key(int c, int i) {
        if (c == 0) return keyA.at(i, 0);
        if (c == 1) return keyB.at(i, 0);
        if (c == 2) return keyC.at(i, 0);
        if (c == 3) return keyD.at(i, 0);
        if (c == 4) return keyE.at(i, 0);
        return keyF.at(i, 0);
    }
    void process(int frames) {
        int n = 1;
        for (int c = 1; c < 6; ++c)
            if (hit[c].connected()) n = c + 1;
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        any.setChannels(1);
        together.setChannels(1);
        const double ms = sampleRate() * 0.001;
        for (int i = 0; i < frames; ++i) {
            if (restart.rose(reset[0][i])) restartLanes();
            int struck = 0;
            for (int c = 0; c < 6; ++c) {
                auto& v = players[c];
                const bool attack = v.edge.rose(hit[c][0][i]);
                if (v.remaining < 0 && !v.edge.high()) v.remaining = 0;
                if (attack) {
                    v.note = (round(key(c, i)) - 60.0) / 12.0;
                    const double base = level[c].at(i, 0);
                    const double weight = base * (1.0 + v.rng.bipolar() * vary.at(i, c)) +
                                          emphasis.at(i, c) * accent[c][i];
                    v.strength = base == 0.0 ? 0.0 : clamp(weight, 0.0, 1.0);
                    const double length = time.at(i, c);
                    v.remaining = v.strength <= 0.0
                                      ? 0
                                      : (length <= 0.0 ? -1 : max(1, roundToInt(length * ms)));
                    if (v.remaining != 0) ++struck;
                }
                v.high = v.remaining != 0 && !(attack && v.high);
                if (v.high && v.remaining > 0) --v.remaining;
                if (c < n) {
                    pitch[c][i] = v.note;
                    gate[c][i] = v.high ? 1.0 : 0.0;
                    velocity[c][i] = v.strength;
                }
                lamp[c] = attack ? v.strength : max(0.0, lamp[c] - 0.005 / ms);
            }
            if (struck > 0) {
                amount = 1.0 * struck / n;
                tick.fire();
            }
            any[0][i] = tick.next();
            together[0][i] = amount;
        }
    }
    void panel(Panel& p) {
        p.size(312, 352);
        for (int c = 0; c < 6; ++c) {
            const int x = 31 + 50 * c;
            p.input(hit[c], x, 46);
            p.knob(level[c], x, 103, 30);
        }
        p.display(8, 139, 296, 12);
        p.knob(keyA, 31, 176, 30);
        p.knob(keyB, 81, 176, 30);
        p.knob(keyC, 131, 176, 30);
        p.knob(keyD, 181, 176, 30);
        p.knob(keyE, 231, 176, 30);
        p.knob(keyF, 281, 176, 30);
        p.knob(time, 35, 239);
        p.knob(vary, 95, 239);
        p.knob(emphasis, 155, 239);
        p.input(accent, 223, 239);
        p.input(reset, 280, 239);
        p.output(pitch, 35, 307);
        p.output(gate, 95, 307);
        p.output(velocity, 155, 307);
        p.output(any, 223, 307);
        p.output(together, 280, 307);
    }
    void draw(Canvas& g) {
        for (int c = 0; c < 6; ++c) {
            const int x = 12 + 50 * c;
            g.fillStyle(Theme::recess);
            g.fillRoundRect(x, 141, 38, 7, 3);
            g.fillStyle(Theme::accent);
            if (lamp[c] > 0) g.fillRoundRect(x, 141, 38 * lamp[c], 7, 3);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Hand drums")
            .set(keyA, 64)
            .set(keyB, 63)
            .set(keyC, 62)
            .set(keyD, 61)
            .set(keyE, 60)
            .set(keyF, 56);
        p.add("Minor pentatonic")
            .set(keyA, 48)
            .set(keyB, 51)
            .set(keyC, 53)
            .set(keyD, 55)
            .set(keyE, 58)
            .set(keyF, 60)
            .set(time, 180);
        p.add("Fixed touch").set(vary, 0).set(emphasis, 0).set(time, 0);
    }
};

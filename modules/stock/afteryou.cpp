// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A variable-order Markov player. Each occurrence of a matching phrase
// casts one vote for the note that followed it. Searching a small circular
// score directly also lets the performer change the pitch tolerance live.
struct AfterYou : Module {
    static constexpr ModuleInfo info = {
        .name = "After You",
        .id = "com.suppleaudio.rack.afteryou",
        .vendor = "Supple Audio",
        .description =
            "Learn which notes follow one another and improvise a reply on a second clock.",
        .tags = {"generative", "markov", "memory", "song"}};

    Param window =
        integer("Memory", 2, 32, 16)
            .in("Listen")
            .help("Use this many recent notes as a loop. Drag the left edge in the display.");
    Param tolerance = continuous("Cents", 0, 1200, 25)
                          .in("Listen")
                          .help(
                              "Treat pitches within this distance as the same when matching. "
                              "Playback keeps the exact tuning.");
    Param order = integer("Order", 0, 3, 1)
                      .in("Reply")
                      .help(
                          "Follow up to three preceding notes. If a phrase is missing, try a "
                          "shorter one. Zero draws freely.");
    Param freedom = percent("Wild", 0).in("Reply").help(
        "Chance of ignoring the preceding notes on one turn and drawing from the whole memory.");
    Param shift = integer("Shift", -36, 36, 0)
                      .in("Reply")
                      .help(
                          "Transpose the reply by semitones after matching. This does not change "
                          "what it learns.");

    Input in = pitchIn("In").help("Melody to learn. For chords, each channel learns its own line.");
    Input write = gateIn("Write").help(
        "Store one pitch and velocity on each rise, before any simultaneous Clock.");
    Input touch = unipolarIn("Touch").normal(0.8).help(
        "Velocity stored with each pitch. Zero learns a rest, normally 0.8.");
    Input freeze = gateIn("Freeze").help("High stops writing. The player can keep answering.");
    Input clear =
        gateIn("Clear").help("Forget all notes and restart before any simultaneous write.");
    Input clock = gateIn("Clock").help("Play on rising edges, or follow song eighths when empty.");
    Input prompt = pitchIn("Prompt").help(
        "Substitute a pitch for the last reply when searching. Try the original melody an octave "
        "away from the reply.");
    Input pick = unipolarIn("Pick").help(
        "Choose among the matching continuations from oldest at 0 to newest at 1. Open draws at "
        "random.");
    Input reset = gateIn("Reset").help(
        "Keep the recording, forget previous replies and rewind the random stream before the next "
        "clock.");

    Output pitch =
        pitchOut("Pitch").help("Next note of the reply in octaves from C4, held between attacks.");
    Output gate =
        gateOut("Gate").help("Follow Clock on notes. Low on rests and before the first Write.");
    Output velocity =
        unipolarOut("Vel").help("Velocity of the chosen performance, held from note to note.");
    Output fork = gateOut("Fork").help(
        "Clock gate when at least two distinct pitches could follow. Invite another player in.");
    Output match =
        unipolarOut("Match").help("Depth actually matched. One third per preceding note.");
    Output place = unipolarOut("Place").help(
        "Where the reply came from in the active memory. Oldest is 0 and newest is 1.");

    struct Voice {
        Trigger record, keep, erase, edge, rewind;
        Random random;
        Array<double, 32> notes, force;
        Array<int, 32> options;
        Array<double, 3> past;
        int count = 0, next = 0, heard = 0, depth = 0;
        double note = 0.0, strength = 0.0, position = 0.0;
        bool split = false;
    };
    Array<Voice, 16> voices;
    SharedArray<double, 32> roll;
    SharedArray<int, 32> candidates;
    Shared<int> stored, head, playing, matched;

    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].random.seed(seed() ^ (1301 * c));
    }

    void answer(Voice& v, int i, int c) {
        const int n = min(v.count, roundToInt(window.at(i, c)));
        if (n == 0) return;
        const int start = v.next + 32 - n;
        const bool lead = prompt.connected();
        const double limit = tolerance.at(i, c) / 1200.0 + 1e-10;
        int depth = min(lead ? max(v.heard, 1) : v.heard, roundToInt(order.at(i, c)));
        if (v.random.next() < freedom.at(i, c)) depth = 0;
        int best = -1, found = 0;
        for (int j = 0; j < n; ++j) {
            int k = 0;
            while (k < depth) {
                const int before = (start + wrap(j - 1 - k, n)) % 32;
                const double target = k == 0 && lead ? prompt[c][i] : v.past[k];
                if (abs(v.notes[before] - target) > limit) break;
                ++k;
            }
            if (k > best) {
                best = k;
                found = 0;
            }
            if (k == best) v.options[found++] = j;
        }
        const int which = pick.connected()
                              ? min(found - 1, floorToInt(clamp(pick[c][i], 0.0, 1.0) * found))
                              : v.random.below(found);
        const int j = v.options[which];
        const int at = (start + j) % 32;
        v.past[2] = v.past[1];
        v.past[1] = v.past[0];
        v.past[0] = v.notes[at];
        v.heard = min(3, v.heard + 1);
        v.note = v.notes[at] + roundToInt(shift.at(i, c)) / 12.0;
        v.strength = v.force[at];
        v.depth = best;
        v.position = j * 1.0 / max(1, n - 1);
        double low = v.notes[at], high = low;
        if (c == 0) {
            playing.set(at + 1);
            matched.set(best);
            for (int q = 0; q < 32; ++q) candidates[q] = 0;
        }
        for (int q = 0; q < found; ++q) {
            const int option = (start + v.options[q]) % 32;
            low = min(low, v.notes[option]);
            high = max(high, v.notes[option]);
            if (c == 0) candidates[option] = 1;
        }
        v.split = high - low > limit;
    }

    void process(int frames) {
        const auto t = gridTransport();
        const bool song = !clock.connected() && t.playing;
        const double perFrame = t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool empty = v.erase.rose(clear[c][i]);
                if (empty) {
                    v.count = 0;
                    v.next = 0;
                    v.note = 0.0;
                    if (c == 0) stored.set(0);
                }
                if (v.rewind.rose(reset[c][i]) || empty) {
                    v.heard = 0;
                    v.depth = 0;
                    v.split = false;
                    v.strength = 0.0;
                    v.position = 0.0;
                    v.random.seed(seed() ^ (1301 * c));
                    if (c == 0) {
                        playing.set(0);
                        matched.set(0);
                    }
                }
                v.keep.rose(freeze[c][i]);
                if (v.record.rose(write[c][i]) && !v.keep.high()) {
                    v.notes[v.next] = in[c][i];
                    v.force[v.next] = clamp(touch[c][i], 0.0, 1.0);
                    if (c == 0) {
                        roll[v.next] = v.notes[v.next];
                        candidates[v.next] = 0;
                        if (playing.get() == v.next + 1) playing.set(0);
                    }
                    v.next = (v.next + 1) % 32;
                    v.count = min(32, v.count + 1);
                    if (c == 0) {
                        stored.set(v.count);
                        head.set(v.next);
                    }
                }
                double tick = clock[c][i];
                if (song) {
                    const double x = (t.beats + (t.offset + i) * perFrame) * 2.0 + 1e-10;
                    const double phase = x - floor(x);
                    tick = phase < 2.0 * perFrame || (v.edge.high() && phase < 0.55) ? 1.0 : 0.0;
                }
                if (v.edge.rose(tick)) answer(v, i, c);
                pitch[c][i] = v.note;
                gate[c][i] = v.edge.high() && v.strength > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.strength;
                fork[c][i] = v.edge.high() && v.split ? 1.0 : 0.0;
                match[c][i] = v.depth / 3.0;
                place[c][i] = v.position;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Answer below").set(order, 2).set(shift, -12).set(freedom, 16);
        p.add("Near quotation").set(order, 3).set(window, 32).set(tolerance, 8);
        p.add("High fragments").set(order, 0).set(window, 6).set(shift, 12);
        p.add("Loose canon").set(order, 1).set(tolerance, 205).set(freedom, 12).set(shift, 7);
    }

    void panel(Panel& p) {
        p.size(356, 392);
        p.display(8, 32, 340, 104);
        p.knob(window, 36, 165);
        p.knob(tolerance, 107, 165);
        p.knob(order, 178, 165);
        p.knob(freedom, 249, 165);
        p.knob(shift, 320, 165);
        p.input(in, 36, 227);
        p.input(write, 107, 227);
        p.input(touch, 178, 227);
        p.input(freeze, 249, 227);
        p.input(clear, 320, 227);
        p.input(clock, 44, 286);
        p.input(prompt, 133, 286);
        p.input(pick, 223, 286);
        p.input(reset, 312, 286);
        p.output(pitch, 32, 349);
        p.output(gate, 90, 349);
        p.output(velocity, 148, 349);
        p.output(fork, 207, 349);
        p.output(match, 265, 349);
        p.output(place, 324, 349);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 340, 104, 4);
        const int count = stored.get();
        const int begin = 32 - window.index();
        g.fillStyle(Theme::raised);
        g.fillRoundRect(18 + 10 * begin, 57, 10 * window.index(), 67, 3);
        g.fillStyle(Theme::textMuted);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillText(format("%d notes", count), 17, 45);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(format("Matched %d", matched.get()), 339, 45);
        double low = 0.0, high = 0.0;
        for (int j = 32 - count; j < 32; ++j) {
            const double v = roll[(head.get() + j) % 32];
            if (j == 32 - count) low = high = v;
            low = min(low, v);
            high = max(high, v);
        }
        const double scale = 50.0 / max(0.5, high - low);
        for (int j = 32 - count; j < 32; ++j) {
            const int slot = (head.get() + j) % 32;
            const double y = 88 - (roll[slot] - 0.5 * (high + low)) * scale;
            g.fillStyle(j < begin ? Theme::lineLit : Theme::textMuted);
            if (playing.get() != 0 && candidates[slot] != 0) g.fillStyle(Theme::modulation);
            if (playing.get() == slot + 1) g.fillStyle(Theme::accent);
            g.fillRoundRect(19 + 10 * j, y - 3, 8, 6, 2);
        }
        if (count == 0) {
            g.fillStyle(Theme::text);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.fillText("Patch a melody to In and Write", 178, 88);
        }
        g.fillStyle(Theme::accent2);
        g.fillRect(18 + 10 * begin, 127, 10 * window.index(), 2);
    }

    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)
            window.edit(p.doubleClick() ? 16 : clamp(roundToInt((338.0 - p.x()) / 10.0), 2, 32));
    }
};

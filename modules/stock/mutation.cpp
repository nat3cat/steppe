// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Mutation : Module {
    static constexpr ModuleInfo info = {
        .name = "Mutation",
        .id = "com.suppleaudio.rack.mutation",
        .vendor = "Supple Audio",
        .description =
            "Cut, reverse or trade pieces of a recorded theme and bring back the original on cue.",
        .tags = {"generative", "sequencer", "variation", "recording"}};

    Param length =
        integer("Length", 1, 16, 8)
            .in("Theme")
            .help("Steps in the theme. Changing Length or Protect restores the original order.");
    Param protect = integer("Protect", 0, 16, 1)
                        .in("Theme")
                        .help(
                            "Keep this many opening steps in place. Click above a column to set "
                            "the protected prefix.");
    Param reprise =
        integer("Reprise", 0, 32, 8)
            .in("Theme")
            .help("Restore after this many passes. Zero keeps developing the phrase until Recall.");
    Param chance = percent("Chance", 76)
                       .in("Editing")
                       .help("Chance of editing the working copy at the start of each new pass.");
    Param cuts = integer("Cuts", 1, 4, 1)
                     .in("Editing")
                     .help("Edits in a pass. Each moves notes and velocities together.");
    Param method = choice("Edit", {"Trade", "Reverse", "Move", "Mix"}, 3)
                       .in("Editing")
                       .help(
                           "Swap two notes, reverse a slice, move the end of a slice to its front "
                           "or mix all three.");
    Input clock =
        gateIn("Clock").in("Play").help("Read a step on every rise. Unpatched plays song eighths.");
    Input reset = gateIn("Reset").in("Play").help(
        "Rewind playback, the writing position and random choices, keeping the theme and current "
        "order.");
    Input freeze = gateIn("Freeze").in("Play").help(
        "High repeats this version, suspending automatic edits and reprises.");
    Input recall = gateIn("Recall").in("Play").help(
        "A rise restores the source order before the next note. Hold high to keep it.");
    Input root = pitchIn("Root").in("Play").help(
        "Transpose both theme and variation in octaves, default 0.");
    Input in = pitchIn("In").in("Write").help(
        "Pitch in octaves from C4 to replace a step of the starting melody.");
    Input write = gateIn("Write").in("Write").help(
        "Write successive theme steps on rises, starting at step one after Reset. Restores the "
        "original order.");
    Input touch = unipolarIn("Touch").normal(0.8).in("Write").help(
        "Velocity to store, 0 to 1. Zero writes a rest. Defaults to 0.8.");
    Output pitch = pitchOut("Pitch").help("Pitch of the current variation, in octaves from C4.");
    Output gate = gateOut("Gate").help("Follow the clock high on sounding notes.");
    Output velocity =
        unipolarOut("Vel").help("Velocity that travelled with this note, from 0 to 1.");
    Output theme = pitchOut("Theme").help(
        "Original pitch at this step, with the same transposition as Pitch.");
    Output source = unipolarOut("Source").help(
        "Step borrowed from the theme, 0 at the first and 1 at the last.");
    Output moved =
        gateOut("Moved").help("High for the entire step if it was moved from another position.");
    Output start = gateOut("Start").help("A 1 ms pulse on the first step of every pass.");
    Output home = gateOut("Home").help(
        "A 1 ms pulse on the first pass after Reset, Recall or an automatic return to the theme.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger lock;
        Trigger restore;
        Trigger record;
        Pulse begins;
        Pulse returns;
        Random random;
        Array<int, 16> order;
        Array<double, 16> notes;
        Array<double, 16> levels;
        int step = -1;
        int writer = -1;
        int passes = 0;
        int lastSize = 0;
        int fixed = 0;
        bool changed = false;
        double note = 0.0;
        double original = 0.0;
        double force = 0.0;
        double index = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<int, 16> links;
    Shared<int> current;
    Shared<int> span;

    void restoreOrder(Voice& v) {
        for (int k = 0; k < 16; ++k) v.order[k] = k;
        v.passes = 0;
    }
    void loadStep(Voice& v, int k, int amount, int strength) {
        v.notes[k] = amount / 12.0;
        v.levels[k] = strength / 127.0;
    }
    void prepare() {
        for (int c = 0; c < 16; ++c) {
            auto& v = voices[c];
            v.random.seed(seed() ^ (14593 * c));
            restoreOrder(v);
            loadStep(v, 0, 0, 108);
            loadStep(v, 1, 7, 62);
            loadStep(v, 2, 5, 0);
            loadStep(v, 3, 3, 94);
            loadStep(v, 4, 10, 86);
            loadStep(v, 5, 7, 55);
            loadStep(v, 6, 2, 72);
            loadStep(v, 7, -2, 51);
            loadStep(v, 8, 0, 110);
            loadStep(v, 9, 12, 81);
            loadStep(v, 10, 7, 65);
            loadStep(v, 11, 5, 0);
            loadStep(v, 12, 2, 96);
            loadStep(v, 13, 3, 70);
            loadStep(v, 14, -5, 53);
            loadStep(v, 15, -2, 69);
        }
    }
    void cut(Voice& v, int n, int startAt, int mode) {
        int count = n - startAt;
        int left = startAt + v.random.below(count);
        int right = startAt + v.random.below(count - 1);
        if (right >= left) ++right;
        int a = min(left, right);
        int b = max(left, right);
        if (mode == 3) mode = v.random.below(3);
        if (mode == 2) {
            int last = v.order[b];
            for (int k = b; k > a; --k) v.order[k] = v.order[k - 1];
            v.order[a] = last;
        } else {
            int pairs = mode == 0 ? 1 : (b - a + 1) / 2;
            for (int j = 0; j < pairs; ++j) {
                int temp = v.order[a + j];
                v.order[a + j] = v.order[b - j];
                v.order[b - j] = temp;
            }
        }
    }
    void play(Voice& v, int n, int i, int c) {
        int pinned = min(n, roundToInt(protect.at(i, c)));
        if (n != v.lastSize || pinned != v.fixed) {
            restoreOrder(v);
            v.lastSize = n;
            v.fixed = pinned;
        }
        v.step = wrap(v.step + 1, n);
        if (v.step == 0) {
            v.begins.fire();
            bool editing = !v.lock.high() && !v.restore.high();
            if (editing) {
                int after = roundToInt(reprise.at(i, c));
                if (after > 0 && v.passes >= after) restoreOrder(v);
                if (v.passes > 0 && n - pinned >= 2 && v.random.next() < chance.at(i, c)) {
                    int times = roundToInt(cuts.at(i, c));
                    int mode = roundToInt(method.at(i, c));
                    for (int k = 0; k < times; ++k) cut(v, n, pinned, mode);
                }
            }
            if (v.passes == 0) v.returns.fire();
            if (editing || v.passes == 0) v.passes = min(32, v.passes + 1);
        }
        int origin = v.order[v.step];
        v.index = origin / (1.0 * max(1, n - 1));
        v.note = v.notes[origin] + root[c][i];
        v.force = v.levels[origin];
        v.original = v.notes[v.step] + root[c][i];
        v.changed = origin != v.step;
        if (c == 0) {
            current.set(v.step + 1);
            span.set(n);
            for (int k = 0; k < n; ++k) links[k] = v.order[k];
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
                    v.writer = -1;
                    v.step = -1;
                    v.passes = 0;
                    v.force = 0.0;
                    v.changed = false;
                    v.random.seed(seed() ^ (14593 * c));
                    v.begins.clear();
                    v.returns.clear();
                }
                v.lock.rose(freeze[c][i]);
                if (v.restore.rose(recall[c][i])) restoreOrder(v);
                int n = roundToInt(length.at(i, c));
                if (v.record.rose(write[c][i])) {
                    v.writer = wrap(v.writer + 1, n);
                    v.notes[v.writer] = in[c][i];
                    v.levels[v.writer] = clamp(touch[c][i], 0.0, 1.0);
                    restoreOrder(v);
                }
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
                if (v.edge.rose(clockLevel)) play(v, n, i, c);
                pitch[c][i] = v.note;
                gate[c][i] = v.edge.high() && v.force > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                theme[c][i] = v.original;
                source[c][i] = v.index;
                moved[c][i] = v.changed ? 1.0 : 0.0;
                start[c][i] = v.begins.next();
                home[c][i] = v.returns.next();
            }
        }
    }

    void panel(Panel& p) {
        p.size(352, 320);
        p.display(8, 32, 336, 92);
        p.knob(length, 35, 154);
        p.knob(protect, 89, 154);
        p.knob(reprise, 143, 154);
        p.knob(chance, 209, 154);
        p.knob(cuts, 263, 154);
        p.knob(method, 317, 154);
        p.input(clock, 26, 226);
        p.input(reset, 68, 226);
        p.input(freeze, 110, 226);
        p.input(recall, 152, 226);
        p.input(root, 194, 226);
        p.input(in, 242, 226);
        p.input(write, 284, 226);
        p.input(touch, 326, 226);
        p.output(pitch, 26, 278);
        p.output(gate, 68, 278);
        p.output(velocity, 110, 278);
        p.output(theme, 152, 278);
        p.output(source, 194, 278);
        p.output(moved, 242, 278);
        p.output(start, 284, 278);
        p.output(home, 326, 278);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 336, 92, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(9);
        for (int k = 0; k < 16; ++k) {
            int x = 26 + 20 * k;
            int from = span.get() == length.index() ? links[k] : k;
            bool active = k < length.index();
            bool playing = active && current.get() == k + 1;
            g.fillStyle(k < protect.index() ? Theme::accent2 : Theme::textMuted);
            g.globalAlpha(active ? 1.0 : 0.32);
            g.fillText(format("%d", k + 1), x, 46);
            if (k < protect.index()) g.fillRect(x - 7, 54, 14, 2);
            if (active) {
                int left = 26 + from * 20;
                int ink = playing ? Theme::accent : from == k ? Theme::lineLit : Theme::modulation;
                g.setStroke(ink, playing ? 3.0 : 1.5);
                g.beginPath();
                g.moveTo(left, 60);
                g.bezierCurveTo(left, 79, x, 79, x, 97);
                g.stroke();
                g.fillStyle(ink);
                g.fillCircle(x, 97, 3);
                g.fillStyle(playing ? Theme::accent : Theme::text);
                g.fillText(format("%d", from + 1), x, 111);
            }
        }
        g.globalAlpha(1);
    }
    void pointer(const Pointer& p) {
        if (p.action() != PointerAction::Press || !p.over(8, 32, 336, 92)) return;
        int k = clamp(floorToInt((p.x() - 16) / 20.0) + 1, 1, 16);
        if (p.y() < 75)
            protect.edit(protect.index() == k ? 0 : k);
        else
            length.edit(k);
    }
    void factoryPatches(Patches& p) {
        p.add("Keep the pickup")
            .set(length, 12)
            .set(protect, 3)
            .set(method, "move")
            .set(chance, 100);
        p.add("Mirror cuts")
            .set(length, 16)
            .set(protect, 0)
            .set(method, "reverse")
            .set(cuts, 2)
            .set(reprise, 4);
        p.add("Slow exchange").set(method, "trade").set(reprise, 16).set(chance, 28);
    }
};

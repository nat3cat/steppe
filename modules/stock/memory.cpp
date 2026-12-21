// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Memory : Module {
    static constexpr ModuleInfo info = {
        .name = "Event Album",
        .id = "com.suppleaudio.rack.memory",
        .vendor = "Supple Audio",
        .description =
            "Reorder the last 32 played notes, keeping their velocities and a CV with each one.",
        .tags = {"sequencer", "memory", "recording"}};

    Param length = integer("Length", 1, 32, 8)
                       .in("Excerpt")
                       .help(
                           "Play up to this many events, working back from the newest. Drag the "
                           "window to select a range.");
    Param skip =
        integer("Skip", 0, 31, 0)
            .in("Excerpt")
            .help("Ignore this many recent events. A completely empty window stays silent.");
    Param order = choice("Order", {"Forward", "Reverse", "Fold", "Deal"}, 0)
                      .in("Excerpt")
                      .help(
                          "Fold takes opposite ends in turn. Deal plays alternate notes, then the "
                          "ones left over.");
    Param spread = percent("Span", 100, -200, 200)
                       .in("Shape")
                       .help(
                           "Scale intervals from the oldest selected pitch. Negative values invert "
                           "them, zero plays a single note.");
    Param transpose = integer("Shift", -24, 24, 0)
                          .in("Shape")
                          .help("Shift all notes in semitones after changing the span.");
    Input in = pitchIn("In").in("Record").help("Pitch to record, in octaves from C4.");
    Input write = gateIn("Write").in("Record").help(
        "Each rise stores one event before any read on this frame.");
    Input touch = unipolarIn("Touch").normal(0.8).in("Record").help(
        "Velocity from 0 to 1. Zero records a rest. Defaults to 0.8.");
    Input mark = cvIn("Mark").in("Record").help(
        "Extra CV from -1 to 1 to store with each note, even through rests.");
    Input freeze =
        gateIn("Freeze").in("Record").help("High protects the recording while playback continues.");
    Input clear = gateIn("Clear").in("Record").help(
        "A rise erases all 32 events before any simultaneous write.");
    Input clock = gateIn("Clock").in("Play").help(
        "Read one event on each rise, or play song eighths without a cable.");
    Input reset = gateIn("Reset").in("Play").help(
        "Rewind the read head without erasing notes. A simultaneous clock plays the first event.");
    Input pick = unipolarIn("Pick").in("Play").help(
        "Instead of Order, select an event at each clock from oldest at 0 to newest at 1.");
    Output pitch = pitchOut("Pitch").help("Transformed event pitch, in octaves from C4.");
    Output gate = gateOut("Gate").help(
        "Follow the clock high for a recorded note. Empty positions and rests stay low.");
    Output velocity = unipolarOut("Vel").help("Original event velocity from 0 to 1.");
    Output tag = cvOut("Tag").help("The event's Mark value, from -1 to 1.");
    Output age = unipolarOut("Age").help(
        "How far back in the album this event lies. Zero is the newest and 1 is 31 events ago.");
    Output start =
        gateOut("Start").help("A 1 ms pulse on the first event of each pass, including rests.");

    struct Event {
        double note = 0.0;
        double force = 0.0;
        double value = 0.0;
    };
    struct Voice {
        Trigger record;
        Trigger lock;
        Trigger erase;
        Trigger edge;
        Trigger rewind;
        Pulse head;
        Array<Event, 32> bank;
        int count = 0;
        int next = 0;
        int step = -1;
        double note = 0.0;
        double force = 0.0;
        double value = 0.0;
        double distance = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<double, 32> levels;
    Shared<int> nextSlot;
    Shared<int> stored;
    Shared<int> readSlot;

    int indexFor(int step, int n, int mode) {
        if (mode == 1) return n - 1 - step;
        if (mode == 2) return step % 2 == 0 ? step / 2 : n - 1 - step / 2;
        if (mode == 3) {
            int half = (n + 1) / 2;
            return step < half ? 2 * step : 2 * (step - half) + 1;
        }
        return step;
    }
    void play(Voice& v, int i, int c) {
        int offset = roundToInt(skip.at(i, c));
        int n = min(v.count - offset, roundToInt(length.at(i, c)));
        if (n < 1) {
            v.step = -1;
            v.force = 0.0;
            if (c == 0) readSlot.set(0);
            return;
        }
        v.step = wrap(v.step + 1, n);
        if (v.step == 0) v.head.fire();
        int j = pick.connected() ? roundToInt(clamp(pick[c][i], 0.0, 1.0) * (n - 1))
                                 : indexFor(v.step, n, roundToInt(order.at(i, c)));
        int first = wrap(v.next - offset - n, 32);
        int at = (first + j) % 32;
        const auto& event = v.bank[at];
        double anchor = v.bank[first].note;
        v.note = anchor + (event.note - anchor) * spread.at(i, c) +
                 roundToInt(transpose.at(i, c)) / 12.0;
        v.force = event.force;
        v.value = event.value;
        v.distance = (offset + n - 1 - j) / 31.0;
        if (c == 0) readSlot.set(at + 1);
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 2.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                bool erase = v.erase.rose(clear[c][i]);
                if (erase) {
                    v.count = 0;
                    v.next = 0;
                    v.note = 0.0;
                    v.value = 0.0;
                    v.distance = 0.0;
                    if (c == 0) stored.set(0);
                }
                if (v.rewind.rose(reset[c][i]) || erase) {
                    v.step = -1;
                    v.force = 0.0;
                    v.head.clear();
                    if (c == 0) readSlot.set(0);
                }
                v.lock.rose(freeze[c][i]);
                if (v.record.rose(write[c][i]) && !v.lock.high()) {
                    auto& event = v.bank[v.next];
                    event.note = in[c][i];
                    event.force = clamp(touch[c][i], 0.0, 1.0);
                    event.value = clamp(mark[c][i], -1.0, 1.0);
                    if (c == 0) levels[v.next] = event.force;
                    v.next = (v.next + 1) % 32;
                    v.count = min(32, v.count + 1);
                    if (c == 0) {
                        stored.set(v.count);
                        nextSlot.set(v.next);
                    }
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
                if (v.edge.rose(clockLevel)) play(v, i, c);
                pitch[c][i] = v.note;
                gate[c][i] = v.edge.high() && v.force > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                tag[c][i] = v.value;
                age[c][i] = v.distance;
                start[c][i] = v.head.next();
            }
        }
    }

    void panel(Panel& p) {
        p.size(376, 306);
        p.display(8, 32, 360, 84);
        p.knob(length, 38, 151);
        p.knob(skip, 97, 151);
        p.knob(order, 187, 151);
        p.knob(spread, 277, 151);
        p.knob(transpose, 336, 151);
        p.input(in, 25, 215);
        p.input(write, 65, 215);
        p.input(touch, 105, 215);
        p.input(mark, 145, 215);
        p.input(freeze, 185, 215);
        p.input(clear, 225, 215);
        p.input(clock, 271, 215);
        p.input(reset, 311, 215);
        p.input(pick, 351, 215);
        p.output(pitch, 47, 267);
        p.output(gate, 102, 267);
        p.output(velocity, 157, 267);
        p.output(tag, 219, 267);
        p.output(age, 274, 267);
        p.output(start, 329, 267);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 360, 84, 5);
        g.fillStyle(Theme::textMuted);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        if (stored.get() == 0)
            g.fillText("Waiting for Write", 15, 46);
        else
            g.fillText(format("%d of 32 events", stored.get()), 15, 46);
        int right = 32 - skip.index();
        int left = max(0, right - length.index());
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText("Newest", 361, 46);
        g.fillStyle(Theme::raised);
        g.fillRoundRect(12 + 11 * left, 57, 11 * (right - left), 50, 4);
        for (int j = 0; j < 32; ++j) {
            int at = (nextSlot.get() + j) % 32;
            bool available = j >= 32 - stored.get();
            double value = available ? levels[at] : 0.0;
            g.fillStyle(available && j >= left && j < right ? Theme::modulation : Theme::lineLit);
            if (available && at + 1 == readSlot.get()) g.fillStyle(Theme::accent);
            g.fillRoundRect(14 + 11 * j, 100 - value * 39, 7, 3 + value * 39, 1.5);
        }
        g.fillStyle(Theme::accent2);
        g.fillRect(13 + 11 * left, 109, 11 * (right - left) - 2, 2);
    }
    int anchorCell = -1;
    void pointer(const Pointer& p) {
        int k = clamp(floorToInt((p.x() - 12) / 11.0), 0, 31);
        if (p.action() == PointerAction::Release) anchorCell = -1;
        if (p.action() == PointerAction::Press && p.over(12, 57, 352, 55)) {
            anchorCell = k;
            if (p.doubleClick()) {
                skip.reset();
                length.reset();
                anchorCell = -1;
            }
        }
        if (anchorCell >= 0 &&
            (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            skip.edit(31 - max(k, anchorCell));
            length.edit(1 + abs(k - anchorCell));
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Inside out").set(order, "fold").set(spread, -100).set(transpose, 12);
        p.add("Yesterday").set(length, 8).set(skip, 8).set(order, "reverse");
        p.add("Loose ends").set(length, 11).set(order, "deal").set(spread, 50);
    }
};

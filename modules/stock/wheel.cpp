// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Rotate whole groups, never individual steps. The bar stays the same
// length, so the order on a distant lap can be found directly. Each
// letter keeps its own outlet as it moves through the metre.
struct Wheel : Module {
    static constexpr ModuleInfo info = {
        .name = "Meter Wheel",
        .id = "com.suppleaudio.rack.wheel",
        .vendor = "Supple Audio",
        .description = "Build an uneven meter from four groups and rotate their order on each bar.",
        .tags = {"rhythm", "meter", "additive", "song"}};

    Param lengthA = integer("A", 1, 12, 3)
                        .in("Groups")
                        .help("Ticks in group A. At least one group always plays.");
    Param lengthB =
        integer("B", 0, 12, 2).in("Groups").help("Ticks in group B. Zero leaves it out.");
    Param lengthC =
        integer("C", 0, 12, 2).in("Groups").help("Ticks in group C. Zero leaves it out.");
    Param lengthD =
        integer("D", 0, 12, 0).in("Groups").help("Ticks in group D. Zero leaves it out.");
    Param turn = integer("Turn", 0, 3, 0)
                     .in("Order")
                     .help(
                         "Start this many active groups later. Click a group in the display to "
                         "bring it to the front.");
    Param advance =
        integer("Advance", -3, 3, 0)
            .in("Order")
            .help("Rotate by whole active groups each bar. Zero repeats the same order.");

    Input clock =
        gateIn("Clock").help("One rising edge per tick. Without a cable, use song sixteenths.");
    Input reset = gateIn("Reset").help(
        "Play the initial order from its first tick on the next or simultaneous clock.");
    Output bar = gateOut("Bar").help("A 1 ms pulse at the start of the whole meter.");
    Output beat = gateOut("Beat").help("A 1 ms pulse on the first tick of each group.");
    Output pickup = gateOut("Pickup").help("A 1 ms pulse on the final tick of each group.");
    Output position = unipolarOut("Place").help(
        "Progress from 0 to 1 in the current group. A single tick gives 0.");
    Output velocity = unipolarOut("Level").help(
        "Held weight of each tick, strongest at the bar, then group starts, then pickups.");
    Output a = gateOut("A").help("A 1 ms pulse when group A begins.");
    Output b = gateOut("B").help("A 1 ms pulse when group B begins.");
    Output cOut = gateOut("C").withKey("c").help("A 1 ms pulse when group C begins.");
    Output d = gateOut("D").help("A 1 ms pulse when group D begins.");

    struct Meter {
        Array<int, 4> sizes;
        Array<int, 4> keys;
        int total = 0;
        int groups = 0;
        void add(int key, int length) {
            if (length == 0) return;
            sizes[groups] = length;
            keys[groups] = key;
            ++groups;
            total += length;
        }
        int locate(int tick, int start) const {
            int pos = 0;
            for (int k = 0; k < groups; ++k) {
                const int j = wrap(k + start, groups);
                pos += sizes[j];
                if (tick < pos) return j;
            }
            return 0;
        }
    };
    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse home;
        Pulse group;
        Pulse last;
        Array<Pulse, 4> letter;
        double count = -1.0;
        double origin = 0.0;
        double cell = 0.0;
        double weight = 0.0;
        double fraction = 0.0;
        bool playing = false;
        bool armed = false;
        void clear() {
            count = -1.0;
            home.clear();
            group.clear();
            last.clear();
            for (int j = 0; j < 4; ++j) letter[j].clear();
            weight = 0.0;
            fraction = 0.0;
        }
    };
    Array<Voice, 16> voices;
    Shared<int> cursor;
    Shared<int> rotation;

    void play(Voice& v, int i, int c) {
        Meter meter;
        meter.add(0, roundToInt(lengthA.at(i, c)));
        meter.add(1, roundToInt(lengthB.at(i, c)));
        meter.add(2, roundToInt(lengthC.at(i, c)));
        meter.add(3, roundToInt(lengthD.at(i, c)));
        const int tick = wrap(toInt(fmod(v.count, meter.total)), meter.total);
        const int cycle = toInt(fmod(floor(v.count / meter.total), meter.groups));
        const int shift = cycle * roundToInt(advance.at(i, c));
        const int start = roundToInt(turn.at(i, c)) + shift;
        if (c == 0) {
            cursor.set(tick + 1);
            rotation.set(shift);
        }
        int local = tick;
        for (int k = 0; k < meter.groups; ++k) {
            const int j = wrap(k + start, meter.groups);
            const int n = meter.sizes[j];
            if (local < n) {
                if (tick == 0) v.home.fire();
                if (local == 0) {
                    v.group.fire();
                    v.letter[meter.keys[j]].fire();
                }
                if (local == n - 1) v.last.fire();
                v.weight = tick == 0 ? 1.0 : (local == 0 ? 0.8 : (local == n - 1 ? 0.58 : 0.38));
                v.fraction = local * 1.0 / max(1, n - 1);
                break;
            }
            local -= n;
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
                        cursor.set(0);
                        rotation.set(0);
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
                    step = v.playing ? cell != v.cell : floor(pos - stepPerFrame + 1e-10) != cell;
                    // Anchor on the actual edge, even if it falls a fraction
                    // of a frame after the mathematical step boundary.
                    if (step && v.armed) {
                        v.origin = cell;
                        v.armed = false;
                    }
                    v.cell = cell;
                    v.count = cell - v.origin;
                } else {
                    v.origin = 0.0;
                }
                v.playing = !cable && !stop;
                if (step) play(v, i, c);
                bar[c][i] = v.home.next();
                beat[c][i] = v.group.next();
                pickup[c][i] = v.last.next();
                velocity[c][i] = v.weight;
                position[c][i] = v.fraction;
                a[c][i] = v.letter[0].next();
                b[c][i] = v.letter[1].next();
                cOut[c][i] = v.letter[2].next();
                d[c][i] = v.letter[3].next();
            }
        }
    }

    void panel(Panel& p) {
        p.size(336, 310);
        p.display(10, 34, 316, 90);
        p.knob(lengthA, 28, 154);
        p.knob(lengthB, 84, 154);
        p.knob(lengthC, 140, 154);
        p.knob(lengthD, 196, 154);
        p.knob(turn, 252, 154);
        p.knob(advance, 308, 154);
        p.input(clock, 28, 223);
        p.input(reset, 84, 223);
        p.output(a, 140, 223);
        p.output(b, 196, 223);
        p.output(cOut, 252, 223);
        p.output(d, 308, 223);
        p.output(bar, 56, 271);
        p.output(beat, 112, 271);
        p.output(pickup, 168, 271);
        p.output(position, 224, 271);
        p.output(velocity, 280, 271);
    }
    void readMeter(Meter& meter) {
        meter.add(0, max(1, lengthA.index()));
        meter.add(1, lengthB.index());
        meter.add(2, lengthC.index());
        meter.add(3, lengthD.index());
    }
    void draw(Canvas& g) {
        Meter meter;
        readMeter(meter);
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 316, 90, 6);
        const double dx = 300.0 / meter.total;
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(10);
        for (int row = 0; row < 3; ++row) {
            const int start = turn.index() + rotation.get() + row * advance.index();
            int offset = 0;
            const double y = 42.0 + row * 26;
            for (int k = 0; k < meter.groups; ++k) {
                const int j = wrap(k + start, meter.groups);
                const int key = meter.keys[j];
                const double x = 18.0 + offset * dx;
                const double w = meter.sizes[j] * dx;
                g.fillStyle(key == 0 ? Theme::accent
                                     : (key == 1 ? Theme::accent2
                                                 : (key == 2 ? Theme::modulation : Theme::text)));
                g.globalAlpha(row == 0 ? 1.0 : (row == 1 ? 0.55 : 0.32));
                g.fillRoundRect(x + 1.0, y, w - 2.0, 21, 3);
                g.globalAlpha(1.0);
                g.fillStyle(row == 2 ? Theme::text : Theme::recess);
                if (w > 14.0)
                    g.fillText(key == 0 ? "A" : (key == 1 ? "B" : (key == 2 ? "C" : "D")),
                               x + 0.5 * w, y + 8.0);
                for (int t = 0; t < meter.sizes[j]; ++t)
                    g.fillRect(x + (t + 0.5) * dx - 1.0, y + 15.0, 2.0, 4.0);
                offset += meter.sizes[j];
            }
        }
        if (cursor.get() > 0 && cursor.get() <= meter.total) {
            g.fillStyle(Theme::text);
            g.fillRect(18.0 + (cursor.get() - 1) * dx, 37, dx, 3);
        }
    }
    void pointer(const Pointer& p) {
        if (p.action() != PointerAction::Press || !p.over(18, 42, 300, 74)) return;
        Meter meter;
        readMeter(meter);
        const int row = clamp(floorToInt((p.y() - 42.0) / 26.0), 0, 2);
        const int tick =
            clamp(floorToInt((p.x() - 18.0) * meter.total / 300.0), 0, meter.total - 1);
        const int start = turn.index() + rotation.get() + row * advance.index();
        turn.edit(wrap(meter.locate(tick, start) - rotation.get(), meter.groups));
    }
    void factoryPatches(Patches& p) {
        p.add("Long beat travels").set(advance, 1);
        p.add("Three three two").set(lengthB, 3).set(lengthC, 2);
        p.add("Eleven in reverse")
            .set(lengthA, 4)
            .set(lengthB, 2)
            .set(lengthC, 3)
            .set(lengthD, 2)
            .set(advance, -1);
    }
};

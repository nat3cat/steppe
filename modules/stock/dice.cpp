// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Dice : Module {
    static constexpr ModuleInfo info = {
        .name = "Ticket Bag",
        .id = "com.suppleaudio.rack.dice",
        .vendor = "Supple Audio",
        .description =
            "Draw one of six values without replacement and decide how often each one can appear.",
        .tags = {"random", "probability", "shuffle", "song"}};

    Params<6> tickets = integer("Count", 0, 8, 2)
                            .in("Bag")
                            .help(
                                "Copies of this number in the next bag. Zero leaves it out. Paint "
                                "the stacks to change the mix.");
    Input clock =
        gateIn("Clock").help("Draw on a rising edge or on song quarters without a cable.");
    Input reset = gateIn("Reset").help(
        "Restart the seeded sequence and empty the bag. A simultaneous clock takes the first "
        "draw.");
    Input refill = gateIn("Refill").help(
        "Discard the remaining tickets and reload the counts before the next draw without "
        "rewinding randomness.");
    Input choose = unipolarIn("Choose").help(
        "Select from the remaining tickets in order with 0 to 1. With no cable the draw is "
        "random.");
    Output value =
        unipolarOut("Value").help("Selected number as a held value, 0, 0.2, 0.4, 0.6, 0.8 or 1.");
    Output odds = unipolarOut("Odds").help(
        "Fraction of tickets belonging to the winner just before the draw.");
    Output left = unipolarOut("Left").help("Fraction of this bag remaining after the draw.");
    Output fresh = gateOut("Fresh").help(
        "A 1 ms pulse on the first draw of a new bag. With no tickets all pulses stop.");
    Outputs<6> pick =
        gateOut("Pick").in("Draws").help("A 1 ms pulse each time this number is drawn.");

    struct Voice {
        Random random;
        Trigger edge;
        Trigger rewind;
        Trigger reload;
        Pulse first;
        Array<Pulse, 6> hits;
        Array<int, 6> stock;
        int available = 0;
        int capacity = 0;
        double amount = 0.0;
        double chance = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<int, 6> remaining;
    Shared<int> last;
    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].random.seed(seed() ^ (701 * c));
    }
    void drawOne(Voice& v, int i, int c) {
        if (v.available == 0) {
            v.capacity = 0;
            for (int k = 0; k < 6; ++k) {
                int count = roundToInt(tickets[k].at(i, c));
                v.stock[k] = count;
                v.capacity += count;
            }
            if (v.capacity == 0) {
                v.chance = 0.0;
                if (c == 0) last.set(0);
                return;
            }
            v.available = v.capacity;
            v.first.fire();
        }
        int choiceIndex =
            choose.connected()
                ? min(v.available - 1, floorToInt(clamp(choose[c][i], 0.0, 1.0) * v.available))
                : v.random.below(v.available);
        for (int k = 0; k < 6; ++k) {
            if (choiceIndex < v.stock[k]) {
                v.amount = k / 5.0;
                v.chance = 1.0 * v.stock[k] / v.available;
                --v.stock[k];
                --v.available;
                v.hits[k].fire();
                if (c == 0) {
                    last.set(k + 1);
                    for (int j = 0; j < 6; ++j) remaining[j] = v.stock[j];
                }
                break;
            }
            choiceIndex -= v.stock[k];
        }
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 1.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                bool restart = v.rewind.rose(reset[c][i]);
                if (restart) {
                    v.random.seed(seed() ^ (701 * c));
                    v.first.clear();
                    for (int k = 0; k < 6; ++k) v.hits[k].clear();
                    v.amount = 0.0;
                    v.chance = 0.0;
                }
                if (v.reload.rose(refill[c][i]) || restart) {
                    v.available = 0;
                    if (c == 0) last.set(0);
                }
                double clockLevel = clock[c][i];
                if (song) {
                    // Round sub-frame residue at exact boundaries. A locate only
                    // starts a step if its first frame crosses the song grid.
                    double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    double ticks = beat * 1.0 + 1.0e-10;
                    double phase = ticks - floor(ticks);
                    clockLevel = phase < stepPerFrame ? 1.0 : 0.0;
                }
                if (v.edge.rose(clockLevel)) drawOne(v, i, c);
                value[c][i] = v.amount;
                odds[c][i] = v.chance;
                left[c][i] = 1.0 * v.available / max(1, v.capacity);
                fresh[c][i] = v.first.next();
                for (int k = 0; k < 6; ++k) pick[k][c][i] = v.hits[k].next();
            }
        }
    }
    void panel(Panel& p) {
        p.size(312, 356);
        p.display(8, 32, 296, 114);
        for (int k = 0; k < 6; ++k) {
            p.knob(tickets[k], 36 + 48 * k, 174);
            p.output(pick[k], 36 + 48 * k, 316);
        }
        p.input(clock, 66, 228);
        p.input(reset, 126, 228);
        p.input(refill, 186, 228);
        p.input(choose, 246, 228);
        p.output(value, 66, 272);
        p.output(odds, 126, 272);
        p.output(left, 186, 272);
        p.output(fresh, 246, 272);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 296, 114, 5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        for (int k = 0; k < 6; ++k) {
            int x = 36 + 48 * k;
            int initial = tickets[k].index();
            int count = last.get() == 0 ? initial : remaining[k];
            bool chosen = last.get() == k + 1;
            for (int j = 0; j < 8; ++j) {
                g.fillStyle(j < initial ? Theme::lineLit : Theme::raised);
                if (j < count) g.fillStyle(chosen ? Theme::accent : Theme::modulation);
                g.fillRoundRect(x - 16, 111 - 10 * j, 32, 7, 2);
            }
            g.fillStyle(chosen ? Theme::accent : Theme::textMuted);
            g.fillText(format("%d", k + 1), x, 133);
            if (chosen) g.fillCircle(x - 11, 133, 2.5);
        }
    }
    bool painting = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) painting = false;
        if (p.action() == PointerAction::Press) painting = p.over(12, 35, 288, 108);
        if (painting && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            int k = clamp(floorToInt((p.x() - 12) / 48.0), 0, 5);
            tickets[k].edit(clamp(roundToInt((124.0 - p.y()) / 10.0), 0, 8));
        }
    }
    void factoryPatches(Patches& p) {
        p.add("All once")
            .set(tickets[0], 1)
            .set(tickets[1], 1)
            .set(tickets[2], 1)
            .set(tickets[3], 1)
            .set(tickets[4], 1)
            .set(tickets[5], 1);
        p.add("One surprise")
            .set(tickets[0], 7)
            .set(tickets[1], 4)
            .set(tickets[2], 2)
            .set(tickets[3], 2)
            .set(tickets[4], 0)
            .set(tickets[5], 1);
        p.add("No middle")
            .set(tickets[0], 4)
            .set(tickets[2], 0)
            .set(tickets[3], 0)
            .set(tickets[5], 4);
    }
};

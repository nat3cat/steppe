// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct RouteBook : Module {
    static constexpr ModuleInfo info = {.name = "Route Book",
                                        .id = "com.suppleaudio.rack.routebook",
                                        .vendor = "Supple Audio",
                                        .description =
                                            "Choose paths between four scenes, then retrace every "
                                            "turn to play the journey backwards.",
                                        .tags = {"generative", "scenes", "arrangement", "song"}};

    Param distance =
        integer("Outward", 1, 16, 8)
            .in("Journey")
            .help(
                "Number of scene changes before retracing the exact route to A. Set at departure.");
    Param dwell =
        integer("Stay", 1, 32, 4)
            .in("Journey")
            .help("Clock ticks per visit, including the turn and the return. Latched on arrival.");
    Param bias = percent("Bias", 0, -100, 100)
                     .in("Journey")
                     .help("Add this many percentage points to every alternate exit's odds.");
    Param mainA = choice("From A", {"A", "B", "C", "D"}, 1)
                      .in("Main")
                      .help("Main exit from A. Click its destination in the diagram to change it.");
    Param mainB = choice("From B", {"A", "B", "C", "D"}, 2).in("Main").help("Main exit from B.");
    Param mainC = choice("From C", {"A", "B", "C", "D"}, 3).in("Main").help("Main exit from C.");
    Param mainD = choice("From D", {"A", "B", "C", "D"}, 0).in("Main").help("Main exit from D.");
    Param altA =
        choice("Alt A", {"A", "B", "C", "D"}, 2).in("Alternate").help("Alternate exit from A.");
    Param altB =
        choice("Alt B", {"A", "B", "C", "D"}, 0).in("Alternate").help("Alternate exit from B.");
    Param altC =
        choice("Alt C", {"A", "B", "C", "D"}, 1).in("Alternate").help("Alternate exit from C.");
    Param altD =
        choice("Alt D", {"A", "B", "C", "D"}, 2).in("Alternate").help("Alternate exit from D.");
    Params<4> chance = percent("Odds", 35)
                           .in("Alternate")
                           .help(
                               "Chance of taking the alternate exit from A, B, C or D, in order. "
                               "Sampled on arrival.");

    Input clock =
        gateIn("Clock").help("Count one tick per rise, or use song bars in the current metre.");
    Input reset = gateIn("Reset").help(
        "Clear the route and restart randomness before the next clock, including a simultaneous "
        "one.");
    Input back = gateIn("Back").help(
        "A rise away from home begins retracing at once. The next clock takes the first step "
        "back.");
    Input hold =
        gateIn("Hold").help("Stay at the current count while high, including during the return.");
    Input fork = gateIn("Fork").help(
        "Choose on arrival. High takes the alternate exit, low the main exit. With no cable use "
        "the odds.");
    Output scene = unipolarOut("Scene").help(
        "A, B, C and D as 0, one third, two thirds and 1. Cable to Select on Scenes.");
    Output next = unipolarOut("Preview").help(
        "Next scene in the same range, planned at the start of each visit.");
    Output change = gateOut("Change").help(
        "A 1 ms pulse on each visit, even if two visits use the same scene.");
    Output home =
        gateOut("Home").help("A 1 ms pulse at the start and at the end of every round trip.");
    Output returning =
        gateOut("Back").help("High from the turning point until the journey reaches home.");
    Output depth = unipolarOut("Depth").help(
        "Distance travelled from 0 at home to 1 at the planned turning point.");
    Output side = gateOut("Alt").help("High when the next forward move takes the alternate exit.");
    Output last = gateOut("Last").help("High for the final clock count in the current visit.");

    const Param& road(int k, bool alt) {
        if (alt) {
            if (k == 0) return altA;
            if (k == 1) return altB;
            if (k == 2) return altC;
            return altD;
        }
        if (k == 0) return mainA;
        if (k == 1) return mainB;
        if (k == 2) return mainC;
        return mainD;
    }
    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger turn;
        Trigger wait;
        Trigger choiceGate;
        Pulse entered;
        Pulse start;
        Random random;
        Array<int, 17> route;
        int limit = 1;
        int place = -1;
        int visit = 0;
        int future = 0;
        int count = 0;
        bool reverse = false;
        bool alternate = false;
        bool playing = false;
    };
    Array<Voice, 16> voices;
    SharedArray<int, 17> trail;
    Shared<int> travelled;
    Shared<int> cursor;
    Shared<int> planned;
    Shared<int> active;
    Shared<bool> onReturn;
    Shared<bool> alternate;

    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].random.seed(seed() ^ (c * 17107));
    }
    void turnBack(Voice& v) {
        v.reverse = true;
        v.future = v.route[v.place - 1];
        v.alternate = false;
    }
    void visitScene(Voice& v, int i, int c) {
        if (v.reverse)
            --v.place;
        else
            ++v.place;
        if (v.place == 0) {
            v.reverse = false;
            v.limit = roundToInt(distance.at(i, c));
            v.route[0] = 0;
            v.start.fire();
            if (c == 0) travelled.set(1);
        } else if (!v.reverse) {
            v.route[v.place] = v.future;
            if (c == 0) travelled.set(v.place + 1);
        }
        v.visit = v.route[v.place];
        v.entered.fire();
        v.count = roundToInt(dwell.at(i, c));
        if (v.reverse || v.place == v.limit)
            turnBack(v);
        else {
            double weight = clamp(chance[v.visit].at(i, c) + bias.at(i, c), 0.0, 1.0);
            bool take = fork.connected() ? v.choiceGate.high() : v.random.next() < weight;
            v.alternate = take;
            v.future = roundToInt(road(v.visit, take).at(i, c));
        }
        if (c == 0) trail[v.place] = v.visit;
    }
    void process(int frames) {
        const Transport t = gridTransport();
        double bar = 4.0 * max(1, t.timeSigNumerator) / max(1, t.timeSigDenominator);
        bool external = clock.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                double bars = (beat - t.barStart) / bar;
                bool tick = v.edge.rose(external ? clock[c][i]
                                        : t.playing && bars - floor(bars + 1.0e-10) < 0.5 ? 1.0
                                                                                          : 0.0);
                if (!external && t.playing && !v.playing && v.place < 0) tick = true;
                v.playing = t.playing;
                v.choiceGate.rose(fork[c][i]);
                v.wait.rose(hold[c][i]);
                if (v.turn.rose(back[c][i]) && v.place > 0 && !v.reverse) {
                    turnBack(v);
                    v.count = 1;
                }
                if (v.rewind.rose(reset[c][i])) {
                    v.place = -1;
                    v.reverse = false;
                    v.alternate = false;
                    v.visit = 0;
                    v.future = 0;
                    v.count = 0;
                    v.entered.clear();
                    v.start.clear();
                    v.random.seed(seed() ^ (c * 17107));
                    if (c == 0) travelled.set(0);
                }
                if (tick && (v.place < 0 || !v.wait.high())) {
                    if (v.count > 0) --v.count;
                    if (v.count == 0) visitScene(v, i, c);
                }
                scene[c][i] = v.visit / 3.0;
                next[c][i] = v.future / 3.0;
                change[c][i] = v.entered.next();
                home[c][i] = v.start.next();
                returning[c][i] = v.reverse ? 1.0 : 0.0;
                depth[c][i] = 1.0 * max(0, v.place) / v.limit;
                side[c][i] = v.alternate ? 1.0 : 0.0;
                last[c][i] = v.count == 1 && (external || t.playing) ? 1.0 : 0.0;
                if (c == 0 && i == frames - 1) {
                    cursor.set(v.place + 1);
                    planned.set(v.limit);
                    active.set(v.visit);
                    onReturn.set(v.reverse);
                    alternate.set(v.alternate);
                }
            }
        }
    }
    void panel(Panel& p) {
        p.size(420, 406);
        p.display(8, 32, 194, 248);
        for (int k = 0; k < 4; ++k) {
            p.knob(road(k, false), 233 + 52 * k, 56);
            p.knob(road(k, true), 233 + 52 * k, 120);
            p.knob(chance[k], 233 + 52 * k, 184);
        }
        p.knob(distance, 246, 248);
        p.knob(dwell, 310, 248);
        p.knob(bias, 374, 248);
        p.input(clock, 78, 308);
        p.input(reset, 144, 308);
        p.input(back, 210, 308);
        p.input(hold, 276, 308);
        p.input(fork, 342, 308);
        p.output(scene, 28, 365);
        p.output(next, 80, 365);
        p.output(change, 132, 365);
        p.output(home, 184, 365);
        p.output(returning, 236, 365);
        p.output(depth, 288, 365);
        p.output(side, 340, 365);
        p.output(last, 392, 365);
    }
    void letter(Canvas& g, int k, int x, int y) {
        if (k == 0) g.fillText("A", x, y);
        if (k == 1) g.fillText("B", x, y);
        if (k == 2) g.fillText("C", x, y);
        if (k == 3) g.fillText("D", x, y);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 194, 248, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.font(10);
        g.fillStyle(Theme::textMuted);
        g.fillText("Scene", 39, 47);
        g.fillText("Main", 111, 47);
        g.fillText("Alt", 166, 47);
        for (int k = 0; k < 4; ++k) {
            int y = 73 + 38 * k;
            bool here = cursor.get() > 0 && k == active.get();
            g.boldFont(12);
            g.fillStyle(here ? Theme::accent : Theme::text);
            letter(g, k, 39, y);
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(54, y, 89, y);
            for (int j = 0; j < 2; ++j) {
                int x = 111 + 55 * j;
                bool lit = here && !onReturn.get() && alternate.get() == (j == 1);
                g.fillStyle(lit ? Theme::modulation : Theme::raised);
                g.fillRoundRect(x - 21, y - 14, 42, 28, 4);
                g.fillStyle(lit ? Theme::ground : Theme::text);
                letter(g, road(k, j == 1).index(), x, y);
            }
        }
        int n = cursor.get() == 0 ? distance.index() : planned.get();
        int count = travelled.get();
        for (int j = 0; j <= n; ++j) {
            double x = 22 + 166.0 * j / n;
            g.fillStyle(Theme::lineLit);
            g.fillRect(x - 1, 218, 2, 43);
            if (j < count) {
                g.fillStyle(j + 1 == cursor.get() ? Theme::accent : Theme::modulation);
                g.fillCircle(x, 256 - 11 * trail[j], j + 1 == cursor.get() ? 4.5 : 3.0);
            }
        }
    }
    void pointer(const Pointer& p) {
        if (p.action() != PointerAction::Press || !p.over(84, 54, 110, 152)) return;
        int k = floorToInt((p.y() - 54) / 38.0);
        const auto& exit = road(k, p.x() >= 139);
        if (p.doubleClick())
            exit.reset();
        else
            exit.edit(wrap(exit.index() + (p.shift() ? -1 : 1), 4));
    }
    void factoryPatches(Patches& p) {
        p.add("Four rooms").set(distance, 3).set(dwell, 8).set(bias, -100);
        p.add("Long way back")
            .set(distance, 16)
            .set(dwell, 4)
            .set(mainD, "c")
            .set(altC, "a")
            .set(chance[0], 70)
            .set(chance[1], 65);
        p.add("A winding trail")
            .set(distance, 11)
            .set(dwell, 1)
            .set(altA, "d")
            .set(altD, "b")
            .set(bias, 15);
    }
};

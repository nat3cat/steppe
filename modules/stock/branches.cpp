// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Branches : Module {
    static constexpr ModuleInfo info = {
        .name = "Gate Branches",
        .id = "com.suppleaudio.rack.branches",
        .vendor = "Supple Audio",
        .description =
            "Split gates three ways by weight, encourage streaks or cap how long a run can last.",
        .tags = {"random", "probability", "routing"}};

    Param weightA = percent("A", 50).in("Weights").help(
        "Relative chance of A. If all weights are zero, A receives every gate.");
    Param weightB = percent("B", 50).in("Weights").help(
        "Relative chance of B. Set C to zero for a two-way split.");
    Param weightC =
        percent("C", 0).in("Weights").help("Relative chance of C. Zero excludes this destination.");
    Param repeat = percent("Repeat", 0, -100, 100)
                       .in("Runs")
                       .help(
                           "Positive adds a chance to stay put. Negative reduces the previous "
                           "weight. At -100 avoid repeats when possible.");
    Param limit = integer("Max run", 0, 32, 0)
                      .in("Runs")
                      .help(
                          "Maximum gates in a row to one destination when another has weight. Zero "
                          "means unlimited.");
    Input gate = gateIn("Gate").help(
        "Route each gate from rise until fall. Changes to the odds never split a held note.");
    Input reset = gateIn("Reset").help(
        "Forget the run and rewind random draws before the next rise, without interrupting a held "
        "gate.");
    Input drawIn = unipolarIn("Draw").withKey("draw").help(
        "Supply a roll from 0 to 1. Low selects the first available route, high the last. "
        "Unpatched rolls at random.");
    Output a = gateOut("A").help("Input gate while destination A is selected.");
    Output b = gateOut("B").help("Input gate while destination B is selected.");
    Output c = gateOut("C").help("Input gate while destination C is selected.");
    Output route = unipolarOut("Route").help("Latched choice. A is 0, B is 0.5 and C is 1.");
    Output roll = unipolarOut("Roll").help("Actual draw on this rise, held from 0 to 1.");
    Output odds =
        unipolarOut("Odds").help("Selected route's probability after run length and repeat bias.");
    Output change = gateOut("Change").help(
        "A 1 ms pulse on the first decision and when the chosen route changes.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Pulse switched;
        Random random;
        int last = 0;
        int count = 0;
        double choiceValue = 0.0;
        double confidence = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<double, 3> chances;
    Shared<double> tossed;
    Shared<int> winner;
    void prepare() {
        for (int k = 0; k < 16; ++k) voices[k].random.seed(seed() ^ (k * 15649));
    }
    void choose(Voice& v, int i, int ch) {
        Array<double, 3> weights;
        weights[0] = weightA.at(i, ch);
        weights[1] = weightB.at(i, ch);
        weights[2] = weightC.at(i, ch);
        double total = weights[0] + weights[1] + weights[2];
        if (total <= 0.0) {
            weights[0] = 1.0;
            total = 1.0;
        }
        // Work in probability mass so the repeat knob is independent of overall weight.
        if (v.count > 0 && weights[v.last] > 0.0 && weights[v.last] < total) {
            int cap = roundToInt(limit.at(i, ch));
            double bias = cap > 0 && v.count >= cap ? -1.0 : repeat.at(i, ch);
            if (bias > 0.0) {
                for (int k = 0; k < 3; ++k) weights[k] *= 1.0 - bias;
                weights[v.last] += total * bias;
            } else {
                weights[v.last] *= 1.0 + bias;
            }
            total = weights[0] + weights[1] + weights[2];
        }
        double choiceValue = drawIn.connected() ? clamp(drawIn[ch][i], 0.0, 1.0) : v.random.next();
        v.choiceValue = choiceValue;
        double point = choiceValue * total;
        double edge = 0.0;
        int selected = 0;
        for (int k = 0; k < 3; ++k) {
            if (weights[k] <= 0.0) continue;
            selected = k;
            edge += weights[k];
            if (point < edge) break;
        }
        v.confidence = weights[selected] / total;
        if (v.count == 0 || selected != v.last) {
            v.switched.fire();
            v.count = 0;
        }
        v.count = min(32, v.count + 1);
        v.last = selected;
        if (ch == 0) {
            winner.set(selected + 1);
            tossed.set(choiceValue);
            for (int k = 0; k < 3; ++k) chances[k] = weights[k] / total;
        }
    }
    void process(int frames) {
        for (int ch = 0; ch < channels(); ++ch) {
            auto& v = voices[ch];
            for (int i = 0; i < frames; ++i) {
                if (v.rewind.rose(reset[ch][i])) {
                    v.random.seed(seed() ^ (ch * 15649));
                    v.count = 0;
                    v.switched.clear();
                    if (ch == 0) winner.set(0);
                }
                if (v.edge.rose(gate[ch][i])) choose(v, i, ch);
                a[ch][i] = v.edge.high() && v.last == 0 ? 1.0 : 0.0;
                b[ch][i] = v.edge.high() && v.last == 1 ? 1.0 : 0.0;
                c[ch][i] = v.edge.high() && v.last == 2 ? 1.0 : 0.0;
                route[ch][i] = v.last * 0.5;
                roll[ch][i] = v.choiceValue;
                odds[ch][i] = v.confidence;
                change[ch][i] = v.switched.next();
            }
        }
    }
    const Param& weight(int k) {
        if (k == 0) return weightA;
        if (k == 1) return weightB;
        return weightC;
    }
    void panel(Panel& p) {
        p.size(284, 327);
        p.display(8, 32, 268, 108);
        for (int k = 0; k < 3; ++k) p.knob(weight(k), 36 + 53 * k, 170);
        p.knob(repeat, 195, 170);
        p.knob(limit, 248, 170);
        p.input(gate, 82, 231);
        p.input(reset, 142, 231);
        p.input(drawIn, 202, 231);
        p.output(a, 25, 284);
        p.output(b, 64, 284);
        p.output(c, 103, 284);
        p.output(route, 142, 284);
        p.output(roll, 181, 284);
        p.output(odds, 220, 284);
        p.output(change, 259, 284);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 268, 108, 5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        double total = weightA.value() + weightB.value() + weightC.value();
        double left = 16.0;
        for (int k = 0; k < 3; ++k) {
            int x = 58 + k * 84;
            int ink = k == 0 ? Theme::accent : k == 1 ? Theme::modulation : Theme::accent2;
            double amount = weight(k).value();
            g.fillStyle(Theme::raised);
            g.fillRoundRect(x - 39, 40, 78, 54, 4);
            g.fillStyle(ink);
            g.fillRoundRect(x - 33, 88 - amount * 24, 66, max(1.0, amount * 24), 2);
            if (winner.get() == k + 1) {
                g.setStroke(ink, 1.5);
                g.strokeRoundRect(x - 39, 40, 78, 54, 4);
            }
            double chance = total > 0.0 ? amount / total : k == 0 ? 1.0 : 0.0;
            if (winner.get() != 0) chance = chances[k];
            if (k == 0) g.fillText(format("A %.0f%%", 100 * chance), x, 52);
            if (k == 1) g.fillText(format("B %.0f%%", 100 * chance), x, 52);
            if (k == 2) g.fillText(format("C %.0f%%", 100 * chance), x, 52);
            if (chance > 0.0) g.fillRect(left, 107, 252 * chance, 13);
            left += 252 * chance;
        }
        if (winner.get() != 0) {
            double marker = 16 + 252 * tossed.get();
            g.setStroke(Theme::ground, 2);
            g.strokeLine(marker, 107, marker, 120);
            g.fillStyle(Theme::text);
            g.fillCircle(marker, 127, 3);
        }
    }
    int brush = -1;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) brush = -1;
        if (p.action() == PointerAction::Press && p.over(16, 40, 252, 54)) {
            brush = floorToInt((p.x() - 16) / 84.0);
            if (p.doubleClick()) {
                weight(brush).reset();
                brush = -1;
            }
        }
        if (brush >= 0 && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            weight(brush).editNormalized(clamp((88.0 - p.y()) / 24.0, 0.0, 1.0));
    }
    void factoryPatches(Patches& p) {
        p.add("Pass it on").set(weightC, 50).set(repeat, -100);
        p.add("Two at a time").set(repeat, 100).set(limit, 2);
        p.add("An occasional guest")
            .set(weightA, 95)
            .set(weightB, 60)
            .set(weightC, 5)
            .set(limit, 4);
    }
};

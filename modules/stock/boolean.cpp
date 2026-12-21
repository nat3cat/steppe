// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A, B and C are the 1, 2 and 4 bits of a truth-table address.
// Painting eight results gives all 256 Boolean functions of three gates.
struct Boolean : Module {
    static constexpr ModuleInfo info = {
        .name = "Truth Table",
        .id = "com.suppleaudio.rack.boolean",
        .vendor = "Supple Audio",
        .description =
            "Patch AND, OR, XOR and NOT together or paint a custom rule for three gates.",
        .tags = {"logic", "gate", "boolean", "utility"}};

    Param rule = integer("Rule", 0, 255, 232)
                     .help(
                         "Click or drag the table to choose which combinations open Rule. A is bit "
                         "1, B bit 2 and C bit 4.");
    Input a = gateIn("A").help("First gate. Its inverse is always available on Not.");
    Input b = gateIn("B").help("Second gate, low when empty.");
    Input cIn = gateIn("C").withKey("c").help(
        "Optional third gate. Unpatched C is ignored by AND and counts as low for the table.");
    Output both =
        gateOut("And").help("High while all the gates are high. Without C, A and B alone.");
    Output either = gateOut("Or").help("High while any input gate is high.");
    Output parity = gateOut("Xor").help("High for an odd count of high gates.");
    Output inverse = gateOut("Not").help("Inverse of A.");
    Output result = gateOut("Rule").help(
        "Result for the current combination. The starting rule is two or more high.");
    Output change =
        gateOut("Edge").help("A 1 ms trigger whenever the result changes, in either direction.");

    struct State {
        Trigger x, y, z;
        bool previous = false;
        Pulse edge;
    };
    Array<State, 16> states;
    Shared<int> current;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = states[c];
            for (int i = 0; i < frames; ++i) {
                s.x.rose(a[c][i]);
                s.y.rose(b[c][i]);
                s.z.rose(cIn[c][i]);
                const int address =
                    (s.x.high() ? 1 : 0) + (s.y.high() ? 2 : 0) + (s.z.high() ? 4 : 0);
                const bool value = bit(roundToInt(rule.at(i, c)), address) != 0;
                if (s.previous != value) s.edge.fire();
                s.previous = value;
                both[c][i] = address == (cIn.connected() ? 7 : 3) ? 1.0 : 0.0;
                either[c][i] = address == 0 ? 0.0 : 1.0;
                parity[c][i] = imod(popcount(address), 2);
                inverse[c][i] = s.x.high() ? 0.0 : 1.0;
                result[c][i] = value ? 1.0 : 0.0;
                change[c][i] = s.edge.next();
                if (c == 0) current.set(address);
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Exactly one").set(rule, 22);
        p.add("Only A without B").set(rule, 34);
        p.add("Neither A nor B").set(rule, 17);
        p.add("C selects A or B").set(rule, 202);
    }
    void panel(Panel& p) {
        p.size(212, 272);
        p.display(8, 32, 196, 84);
        p.knob(rule, 34, 146);
        p.input(a, 92, 146);
        p.input(b, 136, 146);
        p.input(cIn, 180, 146);
        p.output(both, 41, 197);
        p.output(either, 106, 197);
        p.output(parity, 171, 197);
        p.output(inverse, 41, 239);
        p.output(result, 106, 239);
        p.output(change, 171, 239);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 196, 84, 5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(9);
        g.fillStyle(Theme::textMuted);
        g.fillText("A", 20, 45);
        g.fillText("B", 20, 59);
        g.fillText("C", 20, 73);
        g.fillText("=", 20, 96);
        for (int k = 0; k < 8; ++k) {
            const double x = 39 + 21.5 * k;
            for (int j = 0; j < 3; ++j) {
                g.fillStyle(bit(k, j) != 0 ? Theme::text : Theme::lineLit);
                g.fillCircle(x, 45 + 14 * j, 3.1);
            }
            g.fillStyle(bit(rule.index(), k) != 0 ? Theme::accent : Theme::raised);
            g.fillRoundRect(x - 8.5, 86, 17, 19, 3);
            if (current.get() == k) {
                g.setStroke(Theme::accent2, 1.5);
                g.strokeRoundRect(x - 9.5, 37, 19, 72, 4);
            }
        }
    }
    bool painting = false, ink = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) painting = false;
        if (!p.over(28, 35, 172, 76)) return;
        const int k = clamp(floorToInt((p.x() - 28.0) / 21.5), 0, 7);
        const int mask = shl(1, k);
        if (p.action() == PointerAction::Press) {
            painting = true;
            ink = bit(rule.index(), k) == 0;
        }
        if (painting && (p.action() == PointerAction::Drag || p.action() == PointerAction::Press))
            rule.edit(ink ? rule.index() | mask : rule.index() & ~mask);
    }
};

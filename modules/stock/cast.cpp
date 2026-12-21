// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A row recalls the players for a whole section. Each part keeps its
// own cable width. Changes are evaluated before incoming attacks.
struct Cast : Module {
    static constexpr ModuleInfo info = {
        .name = "Cast",
        .id = "com.suppleaudio.rack.cast",
        .vendor = "Supple Audio",
        .description =
            "Paint who plays in each scene and let held notes finish across a scene change.",
        .tags = {"controller", "arrangement", "gate", "performance"}};
    Param scene = choice("Scene", {"A", "B", "C", "D"}, 0)
                      .help("Select a row by hand or patch Scene from Cue Sheet to Select.");
    Param rowA = integer("A", 0, 15, 1)
                     .in("Players")
                     .help(
                         "Click the squares to invite players in A. The four columns are worth 1, "
                         "2, 4 and 8.");
    Param rowB = rowA.repeat("B", "row_b", "Players", 3);
    Param rowC = rowA.repeat("C", "row_c", "Players", 15);
    Param rowD = rowA.repeat("D", "row_d", "Players", 7);
    Param finish = toggle("Finish", true)
                       .help(
                           "Only admit new notes on their attack and let them finish. Off cuts or "
                           "joins held gates immediately.");
    Input select = unipolarIn("Select").help(
        "Recall A, B, C or D with 0, one third, two thirds or 1. Overrides Scene.");
    Input clock = gateIn("Clock").help(
        "Latch the row only on rising edges. Leave unpatched for instant scene changes.");
    Input all =
        gateIn("All").help("Temporarily invite all four players while high, even between clocks.");
    Inputs<4> part = gateIn("Part").help(
        "Independent note gates. A missing part outputs its enable state for use as a switch.");
    Outputs<4> play = gateOut("Play").help(
        "The part's own poly gates when invited. Without an input, one gate for the duration of "
        "the invitation.");
    Output count = unipolarOut("Count").help(
        "Fraction of players invited by this row. Patch to a shared change in intensity.");
    Output change =
        gateOut("Change").help("A 1 ms pulse when the group of invited players changes.");

    struct Part {
        Array<Trigger, 16> edge;
        Array<bool, 16> let;
        int before = 0;
    };
    Array<Part, 4> players;
    Trigger beat, tutti;
    Pulse pulse;
    int current = 0, last = -1;
    Shared<int> live;
    Shared<int> active;

    int mask(int n, int i) {
        if (n == 0) return roundToInt(rowA.at(i, 0));
        if (n == 1) return roundToInt(rowB.at(i, 0));
        if (n == 2) return roundToInt(rowC.at(i, 0));
        return roundToInt(rowD.at(i, 0));
    }
    void process(int frames) {
        count.setChannels(1);
        change.setChannels(1);
        for (int k = 0; k < 4; ++k) {
            auto& state = players[k];
            const int n = part[k].channels();
            for (int c = n; c < state.before; ++c) {
                state.edge[c].clear();
                state.let[c] = false;
            }
            state.before = n;
            play[k].setChannels(max(1, n));
        }
        for (int i = 0; i < frames; ++i) {
            const bool step = beat.rose(clock[0][i]);
            if (step || !clock.connected() || last < 0)
                current = select.connected() ? roundToInt(3 * clamp(select[0][i], 0.0, 1.0))
                                             : roundToInt(scene.at(i, 0));
            tutti.rose(all[0][i]);
            const int group = tutti.high() ? 15 : mask(current, i);
            if (last != group) pulse.fire();
            last = group;
            count[0][i] = 0.25 * popcount(group);
            change[0][i] = pulse.next();
            for (int k = 0; k < 4; ++k) {
                auto& state = players[k];
                const bool pass = bit(group, k) != 0;
                if (state.before == 0) play[k][0][i] = pass ? 1.0 : 0.0;
                for (int c = 0; c < state.before; ++c) {
                    const bool rise = state.edge[c].rose(part[k][c][i]);
                    if (rise || !finish.on()) state.let[c] = pass;
                    play[k][c][i] = state.let[c] && state.edge[c].high() ? 1.0 : 0.0;
                }
            }
        }
        live.set(current + 1);
        active.set(last);
    }
    void panel(Panel& p) {
        p.size(290, 328);
        p.display(8, 32, 188, 124);
        p.knob(scene, 243, 58);
        p.toggle(finish, 211, 99, 64, 21);
        p.input(select, 222, 143);
        p.input(clock, 266, 143);
        p.knob(rowA, 35, 186, 28);
        p.knob(rowB, 85, 186, 28);
        p.knob(rowC, 135, 186, 28);
        p.knob(rowD, 185, 186, 28);
        p.input(all, 244, 191);
        for (int k = 0; k < 4; ++k) {
            p.input(part[k], 35 + 50 * k, 240);
            p.output(play[k], 35 + 50 * k, 286);
        }
        p.output(count, 244, 240);
        p.output(change, 244, 286);
    }
    int row(int n) {
        if (n == 0) return rowA.index();
        if (n == 1) return rowB.index();
        if (n == 2) return rowC.index();
        return rowD.index();
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 188, 124, 4);
        const int playing = live.get() > 0 ? live.get() - 1 : scene.index();
        Array<const char*, 4> titles;
        titles[0] = "A";
        titles[1] = "B";
        titles[2] = "C";
        titles[3] = "D";
        g.monoFont(10);
        g.textAlign(TextAlign::Center);
        for (int n = 0; n < 4; ++n) {
            g.fillStyle(playing == n ? Theme::accent : Theme::text);
            g.fillText(titles[n], 21, 67 + 24 * n);
            for (int k = 0; k < 4; ++k) {
                const double x = 33 + k * 40;
                const bool on = bit(row(n), k) != 0;
                g.fillStyle(!on ? Theme::line : (playing == n ? Theme::accent : Theme::modulation));
                g.fillRoundRect(x, 54 + n * 24, 36, 18, 4);
                if (n == 0) {
                    g.fillStyle(bit(active.get(), k) != 0 ? Theme::accent : Theme::text);
                    g.fillText(format("%d", k + 1), x + 18, 47);
                }
            }
        }
    }
    bool writing = false, value = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) writing = false;
        if (p.action() != PointerAction::Press && p.action() != PointerAction::Drag) return;
        if (!p.over(10, 51, 181, 96)) return;
        const int n = clamp(floorToInt((p.y() - 51) / 24), 0, 3);
        if (p.x() < 31) {
            if (p.action() == PointerAction::Press) scene.edit(n);
            return;
        }
        const int k = clamp(floorToInt((p.x() - 31) / 40), 0, 3);
        const int old = row(n);
        if (p.action() == PointerAction::Press) {
            writing = true;
            value = bit(old, k) == 0;
        }
        if (!writing) return;
        const int word = value ? old | shl(1, k) : old & ~shl(1, k);
        if (n == 0) rowA.edit(word);
        if (n == 1) rowB.edit(word);
        if (n == 2) rowC.edit(word);
        if (n == 3) rowD.edit(word);
    }
    void factoryPatches(Patches& p) {
        p.add("Soloists").set(rowA, 1).set(rowB, 2).set(rowC, 4).set(rowD, 8);
        p.add("Trade duets").set(rowA, 3).set(rowB, 12).set(rowC, 5).set(rowD, 10);
        p.add("Drop out").set(rowA, 15).set(rowB, 14).set(rowC, 12).set(rowD, 0).set(finish, 0);
    }
};

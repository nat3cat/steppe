// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void cheatsheet(Canvas& g) const {
    panelFill(g, 20, 74, 446, 458, 13, well);
    const Array<const char*, 3> title = {"DRAW A PATH", "STEER THE SWEEP", "SET A VALUE"};
    const Array<const char*, 15> keys = {"Drag empty space",
                                         "Drag a knot",
                                         "Ctrl / Shift",
                                         "Tab / Arrows",
                                         "X / R",
                                         "Paint a lane",
                                         "Ctrl-drag lane",
                                         "Alt-drag lane",
                                         "P",
                                         "I",
                                         "Click, type",
                                         "Shift",
                                         "Enter / Esc",
                                         "Double-click",
                                         "H"};
    const Array<const char*, 15> hints = {"Draw a new closed stroke",
                                          "Left across, right up and down",
                                          "Slow down or lock one axis",
                                          "Next knot or nudge it",
                                          "Swap lanes or reverse time",
                                          "Move one side independently",
                                          "Write both lanes together",
                                          "Park and scrub the cycle",
                                          "Park or return to Free",
                                          "Invert the wet sound",
                                          "Add k for thousands",
                                          "Finer drags and wheel steps",
                                          "Apply or cancel typed values",
                                          "Reset a field or knot",
                                          "Close this guide"};
    for (int i = 0; i < 3; ++i) {
        const double top = 96 + 148 * i;
        caption(g, title[i], 40, top, 12, inkFor(i), TextAlign::Left);
        line(g, 199, top, 444, top, 1., hair);
        for (int j = 0; j < 5; ++j) {
            const double y = top + 24 + 22 * j;
            digits(g, keys[5 * i + j], 40, y, 11.65, inkFor(i), TextAlign::Left);
            g.align(TextAlign::Left, TextBaseline::Middle);
            g.font(12.4);
            g.fillStyle(light);
            g.fillText(hints[5 * i + j], 198, y);
        }
    }
}
void hint(Canvas& g) const {
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.monoFont(11.75);
    g.fillStyle(pale);

    if (guide) {
        g.fillText("Close the guide to edit the stereo path. The waveform lanes stay live.", 25,
                   634);
        return;
    }
    if (menu >= 0) {
        g.fillText(
            "Select a cycle with the arrows and Enter. Park follows Start. T is triplet, D is "
            "dotted.",
            25, 634);
        return;
    }
    if (value.field > 0) {
        g.fillText(
            "Enter to apply   ·   Esc to cancel   ·   Backspace to erase   ·   K for thousands", 25,
            634);
        return;
    }
    if (hover == 1) {
        g.fillText(
            "Chorus spreads voices   ·   Flange sweeps a comb   ·   Phase moves notches   ·   "
            "Pulse shapes level",
            25, 634);
        return;
    }
    if (hover == 2) {
        g.fillText(
            "Free uses Rate. Note values follow tempo. Park stops at Start and lets a signal "
            "take over.",
            25, 634);
        return;
    }
    if (hover == 4 || held == 54) {
        g.fillText(
            "Drag along the degree scale or enter a start angle. Shift snaps the scale to "
            "knots.",
            25, 634);
        return;
    }
    if (hover == 5) {
        g.fillText("At 0% both sides follow Left. At 100% each follows its own curve.", 25, 634);
        return;
    }
    if (hover == 6) {
        g.fillText(
            "Drift changes speed gently from cycle to cycle. Set it to zero for an exact beat "
            "repeat.",
            25, 634);
        return;
    }
    if (hover == 7 || hover == 8 || hover == 9) {
        g.fillText(
            "Input or the external Key moves the sweep. Push sets the angle, Settle the return "
            "time.",
            25, 634);
        return;
    }
    if (hover == 12 || hover == 13) {
        g.fillText("Fan spreads the delays between voices. Try one voice and 100% Mix for vibrato.",
                   25, 634);
        return;
    }
    if (hover == 14 || hover == 15 || hover == 16) {
        g.fillText("Through adds 8 ms of latency in every mode. Use it for negative flange delays.",
                   25, 634);
        return;
    }
    if (hover == 19 || hover == 20) {
        g.fillText(
            "Each notch uses two all-pass sections. Spacing spreads their frequencies in "
            "octaves.",
            25, 634);
        return;
    }
    if (hover == 23 || hover == 24 || hover == 25) {
        g.fillText(
            "Turn rotates each repeat in stereo. Damping softens the top of the feedback loop.", 25,
            634);
        return;
    }
    if (hover == 26) {
        g.fillText("Remove bass from the wet signal. Minimum keeps the full range.", 25, 634);
        return;
    }
    if (hover == 40) {
        g.fillText(
            "Power blends dry and moving voices at equal power. Turn it off for a linear blend.",
            25, 634);
        return;
    }
    if (hover == 27 || hover == 28) {
        g.fillText("Invert and 50% Mix cancel matching signals. Set 100% Mix on a send.", 25, 634);
        return;
    }
    if (hover >= 31 && hover <= 36) {
        g.fillText(
            "Replace both lanes. Click a knot and use Tab to reach points that share a "
            "position.",
            25, 634);
        return;
    }
    if (held == 51) {
        g.fillText(
            "Release to close the path and place twelve points along its length. Esc cancels.", 25,
            634);
        return;
    }
    if (pointerX >= waveX - 9 && pointerX <= waveX + waveW + 9 && pointerY >= 79 &&
        pointerY < 225) {
        g.fillText(
            "Drag to draw   ·   Ctrl writes both lanes   ·   Alt parks and scrubs   ·   Wheel "
            "moves Start",
            25, 634);
        return;
    }
    if (nearby >= 0 || selected >= 0) {
        g.fillText(
            "Shift locks an axis   ·   Ctrl slows dragging   ·   Tab selects the next knot   ·  "
            " Arrows nudge",
            25, 634);
        return;
    }
    if (numeric(focus)) {
        g.fillText(
            "Type a value   ·   Enter applies   ·   Esc cancels   ·   Shift slows drags and "
            "wheel changes",
            25, 634);
        return;
    }
    {
        g.fillText(
            "Drag a knot   ·   Sketch a new loop in the empty space   ·   Paint either lane to "
            "move "
            "one side",
            25, 634);
        return;
    }
}

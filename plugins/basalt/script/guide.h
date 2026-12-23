// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void guideLine(Canvas& g, double x, double y, const char* key, const char* label) const {
    digits(g, key, x, y, 12., aqua, TextAlign::Left);
    caption(g, label, x + 140, y, 13.1, paper, TextAlign::Left);
}
void helpPanel(Canvas& g) const {
    slab(g, 20, 224, 1095, 414, 6, well);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(cream);
    g.serifItalicFont(29.);
    g.fillText("Place the microphones", 42, 260);
    g.fillText("Hear the difference", 588, 260);
    line(g, 564, 246, 564, 613, 1, coat);
    for (int j = 0; j < 2; ++j) line(g, 42 + 546 * j, 290, 538 + 546 * j, 290, 1, coat);
    guideLine(g, 42, 319, "Click a space", "Place A above the axis or B below.");
    guideLine(g, 42, 355, "Drag the cap", "Move across the cone or towards the grille.");
    guideLine(g, 42, 391, "Drag the tail", "Turn the mic. Positive points inwards.");
    guideLine(g, 42, 427, "Ctrl · Shift", "Lock one axis or make fine movements.");
    guideLine(g, 42, 463, "A · B · Tab", "Solo a mic, or select its partner with Tab.");
    guideLine(g, 42, 499, "Arrows", "Move a selected mic. Alt adjusts angle.");
    guideLine(g, 42, 535, "Wheel", "Tilt a mic or nudge a control.");
    guideLine(g, 42, 571, "Click · type", "Enter sets the value. Use cm for distance.");
    guideLine(g, 42, 607, "Double-click", "Restore a control or a whole mic position.");

    guideLine(g, 588, 319, "L    Align", "Delay the earlier average arrival.");
    guideLine(g, 588, 355, "I    Flip B", "Check what cancels when B is inverted.");
    guideLine(g, 588, 391, "P    Pin", "Keep the current mono curve for comparison.");
    guideLine(g, 588, 427, "D    Dry", "Hear the input at unity. Repeat to hear Pair.");
    guideLine(g, 588, 463, "Head", "Listen before the air and microphones.");
    guideLine(g, 588, 499, "Line", "Connect the input straight to the cabinet.");
    guideLine(g, 588, 535, "Cabinet", "Curves start after the amp, before trim.");
    guideLine(g, 588, 571, "A · B", "The two mic signals and their correlation.");
    guideLine(g, 588, 607, "1×", "Project rate. 2× and up add latency.");
}

void notes(Canvas& g) const {
    line(g, 20, 650, 1115, 650, 1., coat);
    const char* text =
        guide ? "Escape or click to return to the cabinet"
        : hover == 29
            ? "1× runs the head at the project rate. Higher rates reduce aliasing and add latency."
        : hover == 23
            ? "Align matches average arrival times. Off keeps the full difference in distance."
        : hover == 24 ? "Invert microphone B. Use equal blend to find what cancels."
        : hover == 25 ? "A at the left, B at the right. The midpoint gives them equal level."
        : hover == 26 ? "Spread the mics across the stereo field. Negative puts B on the left."
        : hover == 32 || hover == 30
            ? "Click to pin the mono sum. The plot measures the cabinet only."
        : hover == 36 ? "Two mic signals from the left cabinet and their short-term correlation."
        : hover == 12 ? "Raise Brake for a tighter bass resonance."
        : hover == 13 ? "Turn up the bending modes of the paper cone and cap."
        : hover == 14 ? "Raise the upper limit of the voice coil and paper cone."
        : hover == 31 || hover >= 37
            ? "Drag a cap to move, the body to aim. Ctrl locks an axis. Shift makes small moves."
        : number.field > 0
            ? "Enter to set this value. Escape cancels. Distances are in centimetres."
        : chosen >= 0
            ? "Arrows move the selected mic. Alt and arrows tilt. Tab selects the other mic."
            : "Drag a microphone by its cap. Turn the body to aim. Click the response to pin it.";
    caption(g, text, 22, 670, 12.5, mute, TextAlign::Left);
    digits(g, format("PDC   %.0f smp", 1. * delay.get()), 939, 670, 12., mute, TextAlign::Right);
    digits(g, guide ? "H   Close" : "H   Guide", 1113, 670, 12.2, hover == 33 ? paper : straw,
           TextAlign::Right);
}

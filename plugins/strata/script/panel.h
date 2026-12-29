// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int hover = -1;
int dragging = -1;
int keyboard = -1;
int selector = -1;
int pressedKey = -1;
int pointedCourse = 0;
int pointedFret = 0;
double dragValue = 0.0;

void editor(Editor& e) {
    e.size(960, 568);
    e.keyInput();
}

// The order on the panel is also the order of keyboard traversal.
const Param& control(int id) const {
    if (id == 0) return mute;
    if (id == 1) return frets;
    if (id == 2) return freshness;
    if (id == 3) return release;
    if (id == 4) return pickup;
    if (id == 5) return tone;
    if (id == 6) return drive;
    if (id == 7) return output;
    if (id == 8) return home;
    if (id == 9) return variation;
    if (id == 10) return slideTime;
    if (id == 11) return bendRange;
    if (id == 12) return amp;
    if (id == 13) return split;
    if (id == 14) return pluck;
    if (id == 15) return stroke;
    return fingering;
}

bool enabled(int id) const {
    if (id == 6) return amp > 0.0;
    if (id == 10) return fingering.index() == 1 || fingering.index() == 3;
    return true;
}

int focused() const { return dragging >= 0 ? dragging : (hover >= 0 ? hover : keyboard); }

bool lit(int id) const { return focused() == id; }

double dialX(int id) const { return 81.0 + 112.0 * id + (id >= 4 ? 14.0 : 0.0); }

double slideX(int id) const {
    if (id < 12) return dialX(id - 8) - 43.0;
    return dialX(4 + (id - 12) * 2) - 43.0;
}

double slideWidth(int id) const { return id < 12 ? 86.0 : 198.0; }

double choiceX(int id) const { return id == 15 ? 209.0 : 480.0; }
int positions(int id) const { return id == 15 ? 3 : 4; }
double stepWidth(int id) const { return 243. / positions(id); }

double pickEnd() const { return saddleX - handPoint(stroke.index(), 0.0) * scaleLength; }

void logo(Canvas& g) const {
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 4; ++i) {
        double y = 33.0 + 7.5 * i;
        g.beginPath();
        g.moveTo(24.0, y);
        g.bezierCurveTo(36.0, y - 3.0, 36.0, y - 15.0, 47.0, y - 10.5);
        g.quadraticCurveTo(57.0, y - 7.0, 65.0, y - 18.0);
        g.setStroke(i < 2 ? 0xf7c05c : 0xe37b42, 3.65);
        g.stroke();
    }
    g.lineCap(LineCap::Butt);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifItalicFont(37.0);
    g.fillStyle(0xffefd1);
    g.fillText("Strata", 75.0, 32.0);
    g.boldFont(9.6);
    g.fillStyle(0xd9bd8c);
    g.fillText("E L E C T R I C   B A S S", 78.0, 60.0);
}

void switches(Canvas& g, int id) const {
    double x = choiceX(id);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(10.0);
    g.fillStyle(lit(id) ? 0xffc961 : 0xb1c5b8);
    g.fillText(id == 15 ? "S T R O K E" : "F I N G E R I N G", x + 1.0, 18.0);
    g.fillStyle(0x091719);
    g.fillRoundRect(x - 3.0, 29.0, 249.0, 39.0, 7.0);
    g.align(TextAlign::Center, TextBaseline::Middle);
    const double step = stepWidth(id);
    for (int i = 0; i < positions(id); ++i) {
        bool down = control(id).index() == i;
        bool hot = lit(id) && (i == selector || keyboard == id);
        double a = x + i * step;
        if (down)
            g.linearGradient(a, 31.0, a, 65.0, 0xffcf7a, 0xe69841);
        else
            g.linearGradient(a, 31.0, a, 65.0, hot ? 0x526967 : 0x395250, 0x233c3c);
        g.fillRoundRect(a, 32.0, step - 1.2, 32.0, 4.0);
        g.setStroke(down ? 0xffedaa : (hot ? 0x9db8a6 : 0x53706b), 1.15);
        g.strokeLine(a + 4.0, 32.7, a + step - 6.0, 32.7);
        g.boldFont(13.0);
        g.fillStyle(down ? 0x382113 : 0xf4efdd);
        if (id == 15)
            g.fillText(i == 0 ? "Finger" : (i == 1 ? "Thumb" : "Pick"), a + 40.0, 47.5);
        else
            g.fillText(i == 0 ? "Line" : (i == 1 ? "Slide" : (i == 2 ? "Chords" : "Fall")),
                       a + step * .5, 47.5);
    }
}

void meterBar(Canvas& g, double db, double y, const char* name) const {
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.boldFont(10.2);
    g.fillStyle(0xc2d4bf);
    g.fillText(name, 797.0, y);
    g.fillStyle(0x0d1a1a);
    g.fillRoundRect(806.0, y - 6.0, 131.0, 12.0, 3.0);
    for (int i = 0; i < 21; ++i) {
        double from = i < 10 ? -56.0 + 4.0 * i : -16.0 + (i - 10) * 2.0;
        int light = i < 14 ? 0x98e8c4 : (i < 18 ? 0xffbc52 : 0xf9784e);
        g.fillStyle(db > from ? light : 0x29423f);
        g.fillRect(809.0 + i * 6.0, y - 3.7, 4.7, 7.4);
    }
}

void pickWidget(Canvas& g) const {
    double b = pickEnd();
    double a = b - pluckTravel;
    double x = b - pluckTravel * pluck.value();
    bool focus = lit(14);
    g.globalAlpha(focus ? 0.87 : 0.66);
    g.setStroke(0x271914, focus ? 4.5 : 3.5);
    g.strokeLine(x, 121.0, x, 258.0);
    g.setStroke(0xffcf51, focus ? 3.0 : 2.0);
    g.strokeLine(x, 121.0, x, 258.0);
    g.globalAlpha(1.0);
    g.fillStyle(0x132524);
    g.fillRoundRect(a - 12.0, 89.0, pluckTravel + 24.0, 29.0, 7.0);
    g.setStroke(0xb98a55, 1.0);
    g.strokeRoundRect(a - 12.0, 89.0, pluckTravel + 24.0, 29.0, 7.0);
    g.fillStyle(0xeed8b1);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(10.4);
    g.fillText("PLUCK POINT", a + 1.0, 99.6);
    g.monoFont(11.0);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.fillStyle(0xffc75f);
    g.fillText(pluck.text(), b, 99.2);
    g.setStroke(0x646154, 2.4);
    g.strokeLine(a, 110.0, b, 110.0);
    g.setStroke(0xec9f4d, 2.4);
    g.strokeLine(x, 110.0, b, 110.0);
    g.beginPath();
    g.moveTo(x - 7.5, 107.5);
    g.lineTo(x + 7.5, 107.5);
    g.quadraticCurveTo(x + 10.0, 116.0, x, 126.0);
    g.quadraticCurveTo(x - 10.0, 116.0, x - 7.5, 107.5);
    g.closePath();
    g.fillStyle(focus ? 0xffe99d : 0xffbd48);
    g.fill();
    g.setStroke(0x533119, 1.4);
    g.stroke();
    g.fillStyle(0x824218);
    g.fillCircle(x, 112.9, 2.1);
}

void fingerboard(Canvas& g) const {
    g.save();
    g.clip(0.0, 81.0, 960.0, 221.0);
    g.radialGradient(269.0, 173.0, 71.0, 410.0, 0x35534f, 0x102524);
    g.fillRect(0.0, 81.0, 960.0, 221.0);
    g.globalAlpha(0.10);
    g.setStroke(0x94b4a4, 0.7);
    for (int i = 0; i < 86; ++i) {
        double x = 8.0 * i;
        g.strokeLine(x, 78.0, x - 139.0, 307.0);
    }
    g.globalAlpha(1.0);
    body(g);
    fretwood(g);
    for (int c = 0; c < 4; ++c) {
        double level = energy[c];
        winding(g, c, fretboard[c], level);
        if (level > 0.015) {
            double fret = clamp(fretboard[c], 0.0, 21.0);
            double x = stopX(fret);
            double y = stringY(x, c);
            g.fillStyle(0x3e2718);
            g.fillCircle(x, y, 8.5);
            g.fillStyle(0xffc25a);
            g.fillCircle(x, y, 5.6 + level * 1.3);
            if (fretboard[c] < 0.0 || fretboard[c] > 21.0) {
                g.fillStyle(0x392714);
                g.boldFont(12.0);
                g.fillText(fretboard[c] < 0.0 ? "<" : ">", x, y);
            } else {
                g.fillStyle(0xffefb2);
                g.fillCircle(x - 1.5, y - 1.5, 2.1);
            }
            double hit = saddleX - scaleLength * struck[c];
            g.fillStyle(0x392714);
            g.fillCircle(hit, stringY(hit, c), 4.8);
            g.fillStyle(0xffcd53);
            g.fillCircle(hit, stringY(hit, c), 3.3);
        }
    }
    if (lit(17)) {
        double x = stopX(pointedFret);
        double y = stringY(x, pointedCourse);
        g.setStroke(0xfff4c5, 1.8);
        g.strokeCircle(x, y, 9.4);
    }
    pickWidget(g);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(11.4);
    g.fillStyle(0xb6cdc1);
    if (lit(17)) {
        g.fillText("NOTE", 26.0, 109.0);
        g.monoFont(16.0);
        g.fillStyle(0xffd172);
        fillNote(g, openNote(pointedCourse) + pointedFret, 68.0, 109.0);
        g.monoFont(12.0);
        g.fillStyle(0xd9e3d3);
        g.fillText(format("FRET %02d", pointedFret), 119.0, 109.0);
    } else if (active.value() > 0.0) {
        g.fillText("SOUNDING", 26.0, 109.0);
        g.monoFont(15.0);
        g.fillStyle(0xffd172);
        double x = 101.0;
        for (int c = 0; c < 4; ++c) {
            if (energy[c] <= 0.0) continue;
            fillNote(g, openNote(c) + roundToInt(fretboard[c]), x, 109.0);
            x += 44.0;
        }
    } else {
        g.fillText("PLAY THE STRINGS", 26.0, 109.0);
        g.font(11.8);
        g.fillText("Drag to connect notes", 149.0, 109.0);
    }
    g.restore();
}

void dial(Canvas& g, int id) const {
    const Param& parameter = control(id);
    double x = dialX(id);
    double y = 387.0;
    double value = parameter.normalized();
    bool red = id == 7;
    bool on = enabled(id);
    bool focus = lit(id);
    int accent = red ? 0xff8659 : 0xedb768;
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(13.5);
    g.fillStyle(!on ? 0x83938b : (focus ? accent : 0xece9d6));
    g.fillText(parameter.name(), x, 326.0);
    if (!on) g.globalAlpha(0.52);
    g.radialGradient(x, y + 3.8, 23.0, 40.0, 0x0a1616, 0x1d3231);
    g.fillCircle(x, y + 4.0, 40.0);
    g.lineCap(LineCap::Round);
    for (int j = 0; j <= 20; ++j) {
        double a = pi * (0.75 + j * 0.075);
        double r = j % 5 == 0 ? 45.0 : 42.0;
        g.setStroke(j * 0.05 <= value && on ? accent : 0x76827a, j % 5 == 0 ? 1.7 : 1.1);
        g.strokeLine(x + 39.5 * cos(a), y + 39.5 * sin(a), x + r * cos(a), y + r * sin(a));
    }
    g.setStroke(0x415956, 2.1);
    g.dialArc(x, y, 36.0, 1.0, 0.0);
    g.setStroke(focus ? 0xffb557 : accent, focus ? 4.0 : 3.1);
    double a = g.dialArc(x, y, 36.0, value, id == 4 ? 0.5 : 0.0);
    g.fillStyle(red ? 0x411611 : 0x111f1f);
    g.fillCircle(x, y + 1.7, 31.7);
    g.linearGradient(x, y - 33.0, x, y + 28.0, red ? 0xbe5633 : 0x617971,
                     red ? 0x722417 : 0x1b2726);
    g.fillCircle(x, y - 0.7, 31.3);
    for (int i = 0; i < 42; ++i) {
        double t = i * twoPi / 42.0;
        g.setStroke(red ? 0x571f19 : 0x152321, 1.75);
        g.strokeLine(x + 26.0 * cos(t), y - 0.7 + 26.0 * sin(t), x + 30.6 * cos(t),
                     y - 0.7 + 30.6 * sin(t));
    }
    g.linearGradient(x, y - 30.0, x, y + 26.0, red ? 0xf19862 : 0x98aba0,
                     red ? 0x51190e : 0x1c2620);
    g.fillCircle(x, y - 1.8, 27.2);
    g.radialGradient(x - 7.0, y - 19.0, 2.1, 43.0, red ? 0xc45530 : 0x4b6860,
                     red ? 0x7a251a : 0x182927);
    g.fillCircle(x, y - 1.8, 25.6);
    g.setStroke(red ? 0x671e0f : 0x10201e, 5.6);
    g.strokeLine(x + 11.0 * cos(a), y - 1.8 + 11.0 * sin(a), x + 26.5 * cos(a),
                 y - 1.8 + 26.5 * sin(a));
    g.setStroke(focus ? 0xffda72 : 0xffebc2, 3.7);
    g.strokeLine(x + 11.2 * cos(a), y - 2.0 + 11.2 * sin(a), x + 26.8 * cos(a),
                 y - 2.0 + 26.8 * sin(a));
    g.lineCap(LineCap::Butt);
    g.fillStyle(focus ? 0xffb450 : 0xd4e0d3);
    g.monoFont(12.6);
    g.fillText(parameter.text(), x, 437.0);
    g.globalAlpha(1.0);
}

void slider(Canvas& g, int id) const {
    const Param& parameter = control(id);
    double a = slideX(id);
    double w = slideWidth(id);
    double x = a + w * parameter.normalized();
    bool on = enabled(id);
    bool focus = lit(id);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(12.0);
    g.fillStyle(!on ? 0x83938b : (focus ? 0xffb450 : 0xe0e5d7));
    g.fillText(parameter.name(), a - 4.0, 470.0);
    if (!on) g.globalAlpha(0.5);
    g.fillStyle(0xb3c9bf);
    g.monoFont(11.8);
    if (id < 12) {
        g.fillText(parameter.text(), a - 4.0, 487.0);
    } else {
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(parameter.text(), a + w + 3.0, 470.0);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.monoFont(10.2);
        g.fillText(id == 12 ? "DI" : "MONO", a - 3.0, 488.0);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(id == 12 ? "STACK" : "DUAL", a + w + 3.0, 488.0);
    }
    g.fillStyle(0x4a6159);
    g.fillRoundRect(a - 4.0, 502.5, w + 8.0, 8.5, 4.2);
    g.fillStyle(0x111b1a);
    g.fillRoundRect(a - 4.0, 501.0, w + 8.0, 8.5, 4.2);
    g.fillStyle(0x405c57);
    g.fillRoundRect(a - 3.0, 503.0, w + 6.0, 6.0, 3.0);
    g.fillStyle(focus ? 0xfcc86c : 0xc28a43);
    g.fillRoundRect(a - 3.0, 503.0, x - a + 5.0, 5.4, 2.6);
    g.fillStyle(0x10211e);
    g.fillRoundRect(x - 6.4, 496.9, 12.8, 17.7, 3.1);
    g.linearGradient(x, 497.0, x, 512.0, 0x90a99c, 0x314a45);
    g.fillRoundRect(x - 5.6, 497.9, 11.2, 14.6, 2.6);
    g.setStroke(0x90aa9f, .85);
    g.strokeRoundRect(x - 5.6, 497.9, 11.2, 14.6, 2.6);
    g.fillStyle(0xffdf94);
    g.fillRect(x - 0.9, 499.6, 1.8, 10.1);
    g.globalAlpha(1.0);
}

void legend(Canvas& g) const {
    int id = focused();
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(12.2);
    g.fillStyle(0xe2dfcb);
    const char* cue =
        "Overlap nearby notes to hammer on and pull off. Use Slide to move along a string.";
    if (fingering.index() == 1)
        cue =
            "Overlap notes to slide. A harder landing scrapes the winding. Lift to pluck "
            "again.";
    if (fingering.index() == 2)
        cue = "Each string holds one pitch. Set Home Fret to move your chord up the neck.";
    if (fingering.index() == 3)
        cue = "Lift the last finger to fall back toward the nut. Slide Time sets the speed.";
    if (id == 0) cue = "Rest your palm at the bridge. Turn fully up for dead strokes.";
    if (id == 1)
        cue = "Bring the string closer to the frets for more clank, scrape and finger noise.";
    if (id == 2) cue = "New strings keep more of the upper harmonics ringing.";
    if (id == 3) cue = "Set how long the note rings after the key comes up.";
    if (id == 4)
        cue = "Turn left for the neck pickup, right for the bridge. The centre blends both.";
    if (id == 5)
        cue = "Roll off the top for a rounder sound, or open up the full pickup bandwidth.";
    if (id == 6)
        cue = enabled(6) ? "Drive the bridge cabinet and soften the peaks on the neck channel."
                         : "Turn Amp up to hear the drive circuit.";
    if (id == 7) cue = "Trim the whole bass. Fully left mutes the output.";
    if (id == 8) cue = "At zero, Slide starts near fret five and Fall near fret twelve.";
    if (id == 9) cue = "Alternate fingers and vary the touch. Turn down for repeatable attacks.";
    if (id == 10)
        cue = enabled(10) ? "Set the travel time for a slide of six frets."
                          : "Choose Slide or Fall to set the travel time between notes.";
    if (id == 11) cue = "Set the pitch wheel range in either direction.";
    if (id == 12) cue = "Blend the direct pickups with the two amp channels.";
    if (id == 13)
        cue =
            "Spread the neck to the left and bridge to the right. Fully right isolates the two "
            "paths.";
    if (id == 14)
        cue =
            "Drag the marker toward the bridge for a brighter stroke. A dot shows where you "
            "struck.";
    if (id == 15)
        cue = "Pull with two fingers, let the string roll off your thumb or strike with a pick.";
    if (id == 16)
        cue =
            "Line hammers on. Slide glides. Chords frees the strings. Fall slides down on release.";
    if (id == 17)
        cue =
            "Click to play. Hold Shift for a softer stroke. Drag between frets to connect "
            "notes.";
    g.fillText(cue, 25.0, 547.5);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.monoFont(11.7);
    g.fillStyle(0xf7c578);
    if (id >= 0 && id < 17)
        g.fillText(control(id).text(), 934.0, 547.5);
    else
        g.fillText(format("%d / 4 STRINGS", active.value()), 934.0, 547.5);
}

void draw(Canvas& g) {
    g.linearGradient(0.0, 0.0, 0.0, 78.0, 0x24413e, 0x132b2b);
    g.fillRect(0, 0, 960, 81);
    logo(g);
    switches(g, 15);
    switches(g, 16);
    meterBar(g, neckLevel, 30.0, "NECK");
    meterBar(g, bridgeLevel, 53.0, "BRIDGE");
    g.setStroke(0x47605b, 1.0);
    g.strokeLine(194.0, 16.0, 194.0, 65.0);
    g.strokeLine(736.0, 16.0, 736.0, 65.0);
    g.strokeLine(0.0, 80.5, 960.0, 80.5);
    fingerboard(g);
    g.linearGradient(0, 302, 0, 528, 0x243b3a, 0x172a2a);
    g.fillRect(0, 302, 960, 226);
    g.setStroke(0x425955, 1.0);
    g.strokeLine(24, 452, 456, 452);
    g.strokeLine(504, 452, 936, 452);
    g.strokeLine(480, 318, 480, 512);
    g.setStroke(0x12201f, 1.0);
    g.strokeLine(481, 318, 481, 512);
    g.strokeLine(0, 303, 960, 303);
    g.setStroke(0x50615b, 1.0);
    g.strokeLine(0, 304, 960, 304);
    for (int i = 0; i < 8; ++i) dial(g, i);
    for (int i = 8; i < 14; ++i) slider(g, i);
    g.fillStyle(0x172f2e);
    g.fillRect(0, 528, 960, 40);
    legend(g);
}

int hitTest(const Pointer& p) const {
    for (int i = 0; i < 8; ++i)
        if (p.over(dialX(i) - 52.0, 311.0, 104.0, 139.0)) return i;
    for (int i = 8; i < 14; ++i)
        if (p.over(slideX(i) - 11.0, 458.0, slideWidth(i) + 22.0, 66.0)) return i;
    if (p.over(choiceX(15), 29.0, 243.0, 39.0)) return 15;
    if (p.over(choiceX(16), 29.0, 243.0, 39.0)) return 16;
    if (p.over(pickEnd() - pluckTravel - 12.0, 87.0, pluckTravel + 24.0, 37.0) ||
        (p.over(pickEnd() - pluckTravel - 6.0, 116.0, pluckTravel + 12.0, 149.0) &&
         (p.x() > 635.0 || abs(p.x() - pickEnd() + pluckTravel * pluck.value()) < 6.0)))
        return 14;
    if (p.x() <= 635.0 && abs(p.y() - centreY) < 2.0 * spacingAt(p.x()) + 4.0) return 17;
    return -1;
}

void audition(const Pointer& p, bool play) {
    pointedCourse = clamp(roundToInt(1.5 + (centreY - p.y()) / spacingAt(p.x())), 0, 3);
    pointedFret = 0;
    while (pointedFret < 21 && p.x() > crownX(pointedFret)) ++pointedFret;
    int key = openNote(pointedCourse) + pointedFret;
    if (!play || key == pressedKey) return;
    double y = stringY(p.x(), pointedCourse);
    double speed = 0.90 - 0.041 * abs(p.y() - y);
    // Send the new note first so the overlap reaches the left hand.
    playNote(key, p.shift() ? 0.35 : clamp(speed, 0.48, 0.95), true);
    if (pressedKey >= 0) playNote(pressedKey, 0.0, false);
    pressedKey = key;
}

void nudge(int id, double by, bool fine) const {
    if (id < 0 || id >= 17 || !enabled(id)) return;
    const Param& parameter = control(id);
    if (id == 8 || id >= 15)
        parameter.edit(parameter.index() + by);
    else
        parameter.editNormalized(parameter.normalized() + by * (fine ? 0.003 : 0.025));
}

void keyPress(const Pointer& p) {
    if (p.key("Tab")) {
        int id = keyboard < 0 ? (p.shift() ? 0 : -1) : keyboard;
        do {
            id = (id + (p.shift() ? 16 : 1)) % 17;
        } while (!enabled(id));
        hover = -1;
        keyboard = id;
        return;
    }
    hover = -1;
    if (p.key("Escape")) keyboard = -1;
    if (keyboard < 0 || !enabled(keyboard)) return;
    if (p.key("Right") || p.key("Up")) nudge(keyboard, 1.0, p.shift());
    if (p.key("Left") || p.key("Down")) nudge(keyboard, -1.0, p.shift());
    if (p.key("Home")) control(keyboard).reset();
}

void pointer(const Pointer& p) {
    if (p.action() == PointerAction::Key) {
        keyPress(p);
        return;
    }
    if (p.action() == PointerAction::Blur || p.action() == PointerAction::Leave) {
        hover = -1;
        keyboard = -1;
        return;
    }
    bool press = p.action() == PointerAction::Press;
    bool drag = p.action() == PointerAction::Drag;
    hover = hitTest(p);
    if (p.action() == PointerAction::Release) {
        if (pressedKey >= 0) playNote(pressedKey, 0.0, false);
        pressedKey = -1;
        dragging = -1;
    }
    int id = drag ? dragging : hover;
    if (press) keyboard = id >= 0 && id < 17 ? id : -1;
    if (id < 0 || !enabled(id)) return;
    if (press) dragging = id;
    if (id == 17) {
        audition(p, press || drag);
        return;
    }
    if (id >= 15)
        selector = clamp(floorToInt((p.x() - choiceX(id)) / stepWidth(id)), 0, positions(id) - 1);
    if (p.action() == PointerAction::Wheel) nudge(id, p.wheel(), p.shift());
    if (!press && !drag) return;
    const Param& parameter = control(id);
    if (press && p.doubleClick()) {
        parameter.reset();
        dragging = -1;
        return;
    }
    if (id >= 15) {
        parameter.edit(selector);
        return;
    }
    if (press) dragValue = parameter.normalized();
    if (id < 8) {
        if (drag) dragValue -= p.dy() * (p.shift() ? 0.00075 : 0.006);
    } else if (p.shift()) {
        if (drag) dragValue += (id == 14 ? -1.0 : 1.0) * p.dx() * 0.001;
    } else if (id == 14) {
        dragValue = (pickEnd() - p.x()) / pluckTravel;
    } else {
        dragValue = (p.x() - slideX(id)) / slideWidth(id);
    }
    dragValue = clamp(dragValue, 0.0, 1.0);
    parameter.editNormalized(dragValue);
}

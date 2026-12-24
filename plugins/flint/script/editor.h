// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int hover = -1, dragging = -1, aimed = -1, held = -1, target = -1;
double force = 0.0, hitX = 0.0, hitY = 0.0;
bool repeat = false;
Array<int, 5> pedals = {38, 43, 48, 53, 58};

void editor(Editor& e) { e.size(944, 606); }

const Param& control(int i) {
    if (i == 0) return hardness;
    if (i == 1) return position;
    if (i == 2) return ring;
    if (i == 3) return damping;
    if (i == 4) return hall;
    if (i == 5) return width;
    if (i == 6) return rollRate;
    if (i == 7) return rise;
    if (i == 8) return variation;
    if (i == 9) return strength;
    if (i == 10) return tuning;
    if (i == 11) return volume;
    if (i < 18) return instrument;
    if (i < 21) return stroke;
    if (i == 24) return tension;
    if (i == 25) return squeeze;
    return notation;
}

bool transposing() { return instrument.index() == 1 || instrument.index() == 2; }

double slotX(int id) { return id == 24 ? 319.0 : 539.0; }

int findControl(const Pointer& p) {
    if (instrument.index() == 5) {
        if (p.over(236, 364, 238, 26)) return 24;
        if (p.over(487, 364, 209, 26)) return 25;
    }
    for (int i = 0; i < 6; ++i) {
        if (p.over(188.5 + 122 * i, 12, 120, 56)) return 12 + i;
        if (p.over(dialX(i) - 42, 428, 84, 116)) return i;
        if (p.over(trackX(i) - 2, trackY(i) - 16, i < 3 || i == 5 ? 212 : 192, 32)) return 6 + i;
    }
    for (int i = 0; i < 3; ++i)
        if (p.over(23 + i * 69, 434, 68, 28)) return 18 + i;
    if (transposing() && p.over(762, 364, 158, 26)) return p.x() < 841 ? 21 : 22;
    return -1;
}

void aim(const Pointer& p) {
    const int desk = instrument.index();
    aimed = -1;
    target = -1;
    if (!p.over(34.5, 84, 875, 270)) return;
    PlayingSurface b;
    if (desk < 4) {
        int whites = 0;
        for (int k = lowNote(desk); k <= highNote(desk); ++k) {
            if (desk == 3)
                b.tube(k);
            else
                b.bar(desk, k, whites);
            if (!accidental(k)) ++whites;
            if (!b.hit(p)) continue;
            target = k;
            break;
        }
    } else if (desk == 4) {
        for (int i = 0; i < 5; ++i) {
            b.skin(i);
            if (!b.overSkin(p)) continue;
            target = pedals[i];
            break;
        }
        if (target < 0) {
            for (int k = 36; k <= 60; ++k) {
                b.pedal(k);
                if (!b.hit(p)) continue;
                target = k;
                break;
            }
        }
    } else {
        for (int i = 0; i < kPieces; ++i) {
            b.pad(i);
            if (!b.hit(p)) continue;
            target = sectionKey(i);
            break;
        }
    }
    if (target < 0) return;
    hitX = p.x();
    hitY = p.y();
    force = b.velocity(hitY);
    repeat = p.shift() && desk == 4;
    aimed = target - shiftFor(desk, notation.index() == 0) + (repeat ? 36 : 0);
}

void pointer(const Pointer& p) {
    const auto action = p.action();
    if (action == PointerAction::Leave || action == PointerAction::Blur) {
        hover = -1;
        aimed = -1;
        target = -1;
        if (action == PointerAction::Blur) {
            dragging = -1;
            held = -1;
        }
        return;
    }
    hover = findControl(p);
    if (dragging < 0 || dragging == 23) aim(p);
    if (action == PointerAction::Release) {
        if (held >= 0) playNote(held, 0.0, false);
        dragging = -1;
        held = -1;
        return;
    }
    if (action == PointerAction::Wheel && hover >= 0 && (hover != 7 || stroke.index() == 2)) {
        const Param& a = control(hover);
        if (hover < 12 || hover >= 24)
            a.editNormalized(a.normalized() + p.wheel() * (p.shift() ? 0.002 : 0.025));
        else
            a.edit(a.index() + (p.wheel() > 0 ? 1 : -1));
        return;
    }
    if (action == PointerAction::Press) {
        dragging = aimed >= 0 ? 23 : -1;
        if (hover >= 24) {
            const Param& a = control(hover);
            if (p.doubleClick()) {
                a.reset();
                return;
            }
            dragging = hover;
            const double x = p.x() - slotX(hover);
            if (!p.shift() && x >= -4 && x <= 98 && abs(x - 94.0 * a.normalized()) > 5)
                a.editNormalized(x / 94.0);
        } else if (hover >= 12) {
            if (hover < 18)
                instrument.edit(hover - 12);
            else if (hover < 21)
                stroke.edit(hover - 18);
            else
                notation.edit(hover - 21);
        } else if (hover >= 0 && (hover != 7 || stroke.index() == 2)) {
            if (p.doubleClick()) {
                control(hover).reset();
                return;
            }
            dragging = hover;
            if (hover >= 6) {
                const int i = hover - 6;
                const double x = p.x() - trackStart(i);
                const double w = trackLength(i);
                if (x >= -4 && x <= w + 4 && abs(x - w * control(hover).normalized()) > 6)
                    control(hover).editNormalized(x / w);
            }
        }
    }
    if (action == PointerAction::Drag && dragging >= 24) {
        const Param& a = control(dragging);
        a.editNormalized(a.normalized() + p.dx() * (p.shift() ? 0.00106 : 1.0 / 94.0));
    }
    if (action == PointerAction::Drag && dragging >= 0 && dragging < 12) {
        const Param& a = control(dragging);
        const double delta =
            dragging < 6 ? (p.dx() - p.dy()) / 163.0 : p.dx() / trackLength(dragging - 6);
        a.editNormalized(a.normalized() + delta * (p.shift() ? 0.1 : 1.0));
    }
    if (dragging == 23 && (action == PointerAction::Press || action == PointerAction::Drag)) {
        if (aimed == held) return;
        if (held >= 0) playNote(held, 0.0, false);
        held = aimed;
        if (held < 0) return;
        if (instrument.index() == 4) pedals[(target - 36) / 5] = target;
        playNote(held, force, true);
    }
}

void hint(Canvas& g, int i, int desk, double x) {
    if (i == 0)
        g.fillText("Softer felt to a hard, bright strike", x, 377.5);
    else if (i == 1)
        g.fillText("Move from the centre towards the edge", x, 377.5);
    else if (i == 2)
        g.fillText("Set the natural decay from the next stroke", x, 377.5);
    else if (i == 3)
        g.fillText("How firmly to mute the note on release", x, 377.5);
    else if (i == 4)
        g.fillText("Room reflections and late reverberation", x, 377.5);
    else if (i == 5)
        g.fillText("Microphone spread from mono to wide", x, 377.5);
    else if (i == 6)
        g.fillText("Strokes per second for both hands together", x, 377.5);
    else if (i == 7 && stroke.index() != 2)
        g.fillText("Choose Swell to set the crescendo time", x, 377.5);
    else if (i == 7)
        g.fillText("Time to reach the played velocity", x, 377.5);
    else if (i == 8)
        g.fillText("Differences of force, aim and timing between hands", x, 377.5);
    else if (i == 9)
        g.fillText("Adjust the force of the next stroke as you play", x, 377.5);
    else if (i == 10)
        g.fillText("Tune all ringing notes in cents", x, 377.5);
    else if (i == 11)
        g.fillText("Set the level of both microphones", x, 377.5);
    else if (i == 19)
        g.fillText("Alternate hands while the key is held", x, 377.5);
    else if (i == 20)
        g.fillText("Roll from soft to the played strength", x, 377.5);
    else if (i == 21 || i == 22)
        g.fillText(desk == 1 ? "Written keys sound one octave higher"
                             : "Written keys sound two octaves higher",
                   x, 377.5);
    else if (desk == 4)
        g.fillText("Set each drum on the keys below it    ·    Shift plays a roll", x, 377.5);
    else if (desk == 5)
        g.fillText("Hold striped pads for rolls    ·    Strike lower for more force", x, 377.5);
    else if (desk == 3)
        g.fillText("Drag across the bells    ·    Strike lower for more force", x, 377.5);
    else
        g.fillText("Drag across the bars    ·    Strike lower for more force", x, 377.5);
}

void wireRail(Canvas& g, int id, int focus) {
    const Param& a = control(id);
    const double x = slotX(id);
    const double at = a.normalized();
    const double pin = x + 94.0 * at;
    const bool active = focus == id;
    g.fillStyle(active ? 0xffdfa5 : kShell);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.boldFont(11.5);
    g.fillText(a.name(), x - 13.0, 377.5);
    g.fillStyle(active ? 0xffdfa5 : kGold);
    g.monoFont(11.25);
    g.fillText(a.text(), x + 149.0, 377.5);
    // The three parallel strands share a clamp. Press shows the
    // rebound heights of successive taps on the way back down.
    g.fillStyle(0x071713);
    g.fillRoundRect(x - 6, 369.0, 106, 16, 4);
    if (id == 24) {
        for (int j = 0; j < 3; ++j) {
            const double y = 373.0 + 4.0 * j;
            g.setStroke(0x5a6c61, 1.0);
            g.strokeLine(x, y, x + 94.0, y);
            g.setStroke(0xf3b960, 1.0);
            g.strokeLine(x, y, pin, y);
        }
    } else {
        for (int j = 0; j < 20; ++j) {
            const double mark = x + j * 94.0 / 19.0;
            const double size = 1.45 + 4.0 * square(1.0 - (j % 5) * 0.197);
            g.setStroke(mark <= pin ? 0xf3b960 : 0x59685b, 1.74);
            g.strokeLine(mark, 377.0 - size, mark, 377.0 + size);
        }
    }
    g.fillStyle(0x07130d);
    g.fillRoundRect(pin - 4.8, 366.0, 9.6, 22.0, 3.0);
    g.linearGradient(pin - 3.0, 368, pin + 3.0, 386, active ? 0xffe2b2 : 0xf5cf91, 0xb47b3a);
    g.fillRoundRect(pin - 3.9, 367.4, 7.8, 19.2, 2.0);
    g.setStroke(0x5f391a, 1.1);
    g.strokeLine(pin, 372, pin, 382);
}

void status(Canvas& g, int desk, int playing, bool rolling, int focus) {
    const int key = target >= 0 ? target : playing;
    const int trans = shiftFor(desk, notation.index() == 0);
    const bool live = playing >= 0 || held >= 0;
    const bool special = target >= 0 ? (repeat || (desk == 5 && rollKey(key))) : rolling;
    const bool showRate = special || stroke.index() != 0;
    g.fillStyle(0x060f0d);
    g.fillCircle(25, 377, 5.9);
    if (live) glow(g, 25, 377, 14, kGold, 0.58, 7);
    g.fillStyle(live ? 0xffd071 : 0x4a6756);
    g.fillCircle(25, 377, 3.6);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kShell);
    g.monoFont(12.3);
    if (key < 0) {
        if (desk == 5) {
            g.boldFont(12);
            g.fillText("36 percussion keys", 43, 377.5);
        } else {
            fillNote(g, lowNote(desk) - trans, 43, 377.5);
            g.setStroke(0x8a967e, 1);
            g.strokeLine(70, 377, 83, 377);
            fillNote(g, highNote(desk) - trans, 92, 377.5);
            g.fillStyle(0xcab995);
            g.font(12);
            if (trans != 0)
                g.fillText("written", 129, 377.5);
            else if (desk == 4)
                g.fillText("C5 – C7 roll", 129, 377.5);
            else
                g.fillText(format("%d notes", highNote(desk) - lowNote(desk) + 1), 129, 377.5);
        }
    } else {
        fillNote(g, target >= 0 ? aimed : key - trans, 43, 377.5);
        g.fillStyle(kGold);
        g.boldFont(12.0);
        if (desk == 5) {
            Array<const char*, kPieces> names;
            sectionNames(names);
            for (int i = 0; i < kPieces; ++i)
                if (sectionKey(i) == key) g.fillText(names[i], 81, 377.5);
        } else if (trans > 0 || (desk == 4 && target >= 0 && repeat)) {
            g.fillText(trans > 0 ? "sounds" : "rolls", 81, 377.5);
            g.monoFont(12.3);
            fillNote(g, key, 133, 377.5);
        } else if (special && stroke.index() == 0) {
            g.fillText("Roll", 81, 377.5);
        } else {
            g.monoFont(11.7);
            g.fillText(format("MIDI %d", key), 81, 377.5);
        }
        if (target >= 0) {
            g.monoFont(11.7);
            g.fillStyle(kShell);
            g.fillText(format("vel %d", roundToInt(127 * force)), 168, 377.5);
        }
    }
    g.fillStyle(0xd1d2be);
    g.font(12.2);
    if (desk == 5 && (focus < 0 || focus >= 23 || focus == 17)) {
        wireRail(g, 24, focus);
        wireRail(g, 25, focus);
        g.font(11.5);
        g.fillStyle(0xd9ccb1);
        g.align(TextAlign::Right, TextBaseline::Middle);
        if (focus == 24)
            g.fillText("Loose rattle to a short snap", 921, 377.5);
        else if (focus == 25)
            g.fillText("Open roll to a tight buzz", 921, 377.5);
        else if (showRate)
            g.fillText(format("%.1f strokes/s", rollRate.value()), 921, 377.5);
        else
            g.fillText("Hold striped pads for rolls", 921, 377.5);
        return;
    }
    hint(g, focus, desk, 252);
    if (transposing()) {
        rocker(g, 763, 364.5, 78, 25, "Written", notation.index() == 0, hover == 21);
        rocker(g, 842, 364.5, 78, 25, "Concert", notation.index() == 1, hover == 22);
    } else {
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(0xeac994);
        if (focus >= 0 && focus < 12)
            g.fillText("Shift for fine adjustment    ·    Double-click to reset", 921, 377.5);
        else if (!showRate)
            g.fillText("Single strokes", 921, 377.5);
        else {
            g.monoFont(11.9);
            g.fillText(format("%.1f strokes/s", rollRate.value()), 921, 377.5);
        }
    }
}

void stage(Canvas& g, int desk, const Array<double, 128>& lightsOn) {
    frame(g);
    if (desk < 3) {
        int whites = 0;
        for (int pass = 0; pass < 2; ++pass) {
            whites = 0;
            if (pass == 1) {
                rackRail(g, 116.4, 152.9);
                rackRail(g, 171.6, 187.1);
                rackRail(g, 234.2, 229.4);
                rackRail(g, 308.8, 274.6);
            }
            for (int k = lowNote(desk); k <= highNote(desk); ++k) {
                PlayingSurface b;
                b.bar(desk, k, whites);
                if (!accidental(k)) ++whites;
                if (pass == 0) {
                    if (desk != 2) {
                        pipeMouth(g, b);
                        // Closed resonators carry the frame across the
                        // gaps between the groups of two and three.
                        if (k % 12 == 4 || k % 12 == 11) {
                            b.bar(desk, k + 1, whites);
                            b.x -= (b.w + (desk == 0 ? 3.8 : 5.0)) * 0.5;
                            b.y = 149.0 + 21.0 * (b.x - 40.0) / 864.0;
                            b.h = b.w * 1.14;
                            pipeMouth(g, b);
                        }
                    }
                } else
                    barFace(g, b, k, desk, lightsOn[k], target == k);
            }
        }
    } else if (desk == 3) {
        rackRail(g, 98, 98);
        for (int k = 60; k <= 77; ++k) {
            PlayingSurface b;
            b.tube(k);
            chimeFace(g, b, k, lightsOn[k], target == k);
        }
    } else if (desk == 4) {
        for (int i = 0; i < 5; ++i) {
            PlayingSurface bowl;
            bowl.skin(i);
            double strengthNow = 0.0;
            int note = pedals[i];
            for (int j = 0; j < 5; ++j) {
                const int k = 36 + 5 * i + j;
                PlayingSurface b;
                b.pedal(k);
                pedalFace(g, b, k, lightsOn[k], target == k);
                if (lightsOn[k] <= strengthNow) continue;
                strengthNow = lightsOn[k];
                note = k;
            }
            const bool over = target >= 36 && (target - 36) / 5 == i;
            copperBowl(g, bowl, over ? target : note, strengthNow, over);
        }
    } else {
        Array<const char*, kPieces> names;
        sectionNames(names);
        for (int i = 0; i < kPieces; ++i) {
            PlayingSurface b;
            b.pad(i);
            const int key = sectionKey(i);
            padFace(g, b, key, names[i], lightsOn[key], target == key);
        }
    }
    if (desk < 4) {
        g.save();
        g.clip(35, 84, 874, 270);
        if (desk != 3) mallet(g, 832, 339.5, 1.62, desk, hardness);
        if (target < 0) mallet(g, 869, desk == 3 ? 314 : 316.5, 1.439, desk, hardness);
        g.restore();
    }
    if (target >= 0 && desk < 5 && (desk != 4 || hitY < 285.0)) {
        g.save();
        g.clip(35, 84, 874, 269);
        mallet(g, hitX, hitY - (held >= 0 ? 0 : 6), hitX < 472 ? -0.42 : 0.42, desk, hardness);
        g.restore();
    }
}

void draw(Canvas& g) {
    const int desk = instrument.index();
    const int focus = dragging >= 0 ? dragging : hover;
    const Array<const char*, 6> names = {"Marimba",       "Xylophone", "Glockenspiel",
                                         "Tubular Bells", "Timpani",   "Section"};
    cabinet(g);
    for (int i = 0; i < 6; ++i) deskSwitch(g, i, names[i], i == desk, hover == 12 + i);
    Array<double, 128> lightsOn;
    lightsOn.fill(0.0);
    double strongest = 0.018;
    int playing = -1;
    bool rolling = false;
    for (int v = 0; v < kPolyphony; ++v) {
        const int code = keys[v];
        if (code / 512 != desk) continue;
        const int key = code % 256;
        if (key >= 128) continue;
        const double intensity = lights[v];
        lightsOn[key] = max(lightsOn[key], intensity);
        if (intensity > strongest) {
            strongest = intensity;
            playing = key;
            rolling = code % 512 >= 256;
        }
    }
    if (held >= 0 && target >= 0) lightsOn[target] = max(lightsOn[target], 0.37);
    stage(g, desk, lightsOn);
    status(g, desk, playing, rolling, focus);
    g.fillStyle(0x6b6553);
    g.fillRoundRect(21.6, 432.8, 208.8, 30.4, 5.1);
    for (int i = 0; i < 3; ++i)
        rocker(g, 23.0 + i * 69, 434.3, 68.0, 27.4, i == 0 ? "Single" : (i == 1 ? "Roll" : "Swell"),
               i == stroke.index(), hover == 18 + i);
    for (int i = 0; i < 6; ++i) {
        dial(g, i, control(i), i == focus);
        const bool enabled = i != 1 || stroke.index() == 2;
        rail(g, i, control(6 + i), enabled && (i + 6 == focus), enabled);
    }
    peakStrips(g, peakL, peakR);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The editor owns its pointer state. Each sounding desk shares its part,
// key, energy and lead player's bow position with the display.
PianoKeys keys;
int over = 0;
int option = -1;
int hoverKey = -1;
int held = 0;
int selected = 0;
int down = -1;
bool focused = false;
NumberEntry entry;

void editor(Editor& e) {
    e.size(968, 636);
    e.keyInput();
    e.routes(403, 412, 343, 105);
    keys.lay(lowKey, 73, 17, 951, 0.59);
    keys.top = 550;
    keys.bottom = 605;
    keys.blackLength = 33;
}

const Param& pick(int id) {
    if (id == cPart) return instrument;
    if (id == cSize) return players;
    if (id == cStroke) return stroke;
    if (id == cDynamics) return dynamics;
    if (id == cContact) return contact;
    if (id == cAttack) {
        if (stroke.index() == kSpic) return bounce;
        if (stroke.index() == kPizz) return snap;
        return attack;
    }
    if (id == cRelease) {
        if (stroke.index() == kSpic) return damping;
        return release;
    }
    if (id == cRosin) {
        if (stroke.index() == kPizz) return damping;
        return rosin;
    }
    if (id == cRing) return damping;
    if (id == cVelocity) return sensitivity;
    if (id == cLegato) return legato;
    if (id == cShift) return shift;
    if (id == cVibrato) return vibrato;
    if (id == cSpeed) return speed;
    if (id == cBow) {
        if (stroke.index() == kTrem) return tremolo;
        return bowTime;
    }
    if (id == cScatter) return scatter;
    if (id == cRoom) return room;
    if (id == cWidth) return width;
    if (id == cBend) return bend;
    return output;
}

bool available(int id) {
    const int style = stroke.index();
    const bool bowed = style == kArco || style == kTrem;
    if (id == cVibrato || id == cSpeed || id == cBow || id == cLegato) return bowed;
    if (id == cShift) return bowed && legato.on();
    if (id == cRing) return !bowed;
    return true;
}

bool lit(int id) { return held == id || over == id || (focused && selected == id); }

void ringGraph(Canvas& g, int key) {
    // A medium strike gives a steady reference without individual hand
    // motion, key damping or the room.
    Note n;
    n.begin(instrument.index(), players.index(), stroke.index(), key, 0.70, attack, bounce, snap,
            damping);
    const bool pluck = n.style == kPizz;
    const double start = pluck ? n.lift : n.rise;
    const double span = n.part == kBass ? 2.6 : (n.part == kCello ? 1.75 : 1.2);
    g.fillStyle(pitchBlack);
    g.fillRoundRect(18, 438, 262, 71, 4);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(13);
    g.fillStyle(ivory);
    g.fillText("String decay", 20, 424);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.monoFont(11.5);
    g.fillStyle(sage);
    fillNote(g, key, 149, 424);
    g.fillStyle(gold);
    g.fillText(format("-20 dB in %.0f ms", n.decay * 1000.0), 279, 424);
    g.setStroke(0x2E453A, 0.8);
    for (int i = 1; i < 9; ++i) g.strokeLine(28 + 24 * i, 447, 28 + 24 * i, 499);
    g.strokeLine(28, 485, 269, 485);
    g.beginPath();
    for (int i = 0; i <= 120; ++i) {
        const double t = span * i / 120.0;
        const double u = unit(t / start);
        const double touch = pluck ? ease(u) : ease(u * 2.25) * (1.18 - 0.44 * u);
        const double level = touch * exp(-2.302585 * max(t - start, 0.0) / n.decay);
        const double y = 499 - 51 * sqrt(level);
        if (i == 0)
            g.moveTo(28, y);
        else
            g.lineTo(28 + i * 2, y);
    }
    g.setStroke(lit(cRing) ? straw : gold, 1.8);
    g.stroke();
    g.lineTo(268, 499);
    g.lineTo(28, 499);
    g.closePath();
    g.save();
    g.globalAlpha(0.44);
    g.linearGradient(0, 448, 0, 499, 0xC48B45, 0x362E20);
    g.fill();
    g.restore();
    if (start + n.decay < span) {
        g.fillStyle(straw);
        g.fillCircle(28 + 240 * (start + n.decay) / span, pluck ? 483 : 485, 3.2);
    }
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.fillStyle(dim);
    g.monoFont(10.5);
    g.fillText(format("%.2f s", span), 270, 451);
}

void stage(Canvas& g) {
    g.linearGradient(0, 0, 0, 636, 0x1A3029, 0x101F1D);
    g.fillRect(0, 0, 968, 636);
    marque(g);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(sage);
    g.monoFont(10.5);
    g.fillText("OUTPUT", 715, 20);
    g.textAlign(TextAlign::Right);
    g.fillText("0", 871, 20);
    g.fillText("-12", 842, 20);
    g.fillText("-24", 811, 20);
    g.stereoMeter(715, 32, 154, peakL, peakR, pitchBlack, 0x89BE96, gold);
    g.setStroke(edging, 1);
    g.strokeRect(16.5, 77.5, 427, 275);
    g.strokeLine(17, 398.5, 951, 398.5);
    g.strokeLine(457, 351.5, 951, 351.5);
    if (available(cLegato)) g.strokeLine(589.5, 365, 589.5, 385);
    g.strokeLine(390.5, 412, 390.5, 512);
    g.strokeLine(758.5, 412, 758.5, 512);

    double peak = 0.0;
    double pos = 0.0;
    const Array<int, 5> reference = {60, 69, 60, 50, 36};
    int key = reference[instrument.index()];
    int shown = instrument.index();
    for (int i = 0; i < kVoices; ++i) {
        if (strength[i] > peak) {
            peak = strength[i];
            pos = travel[i];
            key = sounding[i] - 1;
            if (instrument.index() == kFullStrings) shown = playingPart[i];
        }
    }
    if (hoverKey >= 0) key = lowKey + hoverKey;
    const bool plucked = stroke.index() == kPizz;
    const bool brief = plucked || stroke.index() == kSpic;
    instrumentFace(g, shown, plucked, contact, dynamics, pos * unit(3 * peak), lit(cFace));
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(13.5);
    g.fillStyle(ivory);
    g.fillText("Players", 33, 375);
    for (int id = cPart; id <= cStroke; ++id)
        tabs(g, id, pick(id).index(), over == id ? option : -1, focused && selected == id);
    if (brief) {
        g.serifItalicFont(15);
        g.fillStyle(sage);
        g.align(TextAlign::Center, TextBaseline::Middle);
        if (plucked)
            g.fillText("Lift a key early to damp the ringing string.", 704, 375);
        else
            g.fillText("The bow bounces once, even on a held key.", 704, 375);
        ringGraph(g, key);
    } else {
        legatoSwitch(g, legato.on(), lit(cLegato), true);
    }
    for (int id = cDynamics; id <= cOutput; ++id) {
        if (brief && (id == cShift || (id >= cVibrato && id <= cBow))) continue;
        if (isDial(id)) knob(g, id, pick(id), lit(id), available(id));
        if (isRail(id)) rail(g, id, pick(id), lit(id), available(id));
    }
}

double division(int key) {
    const int i = key - lowKey;
    return keys.black[i] ? 0.5 * (keys.left[i] + keys.right[i]) : keys.left[i];
}

void registerBand(Canvas& g, int part, double l, double r) {
    const Array<int, 5> colours = {ivory, 0xF1BE75, 0xE39368, 0x8AC8B5, 0x93AFD1};
    g.fillStyle(colours[part]);
    g.fillRect(l + 1, 544, r - l - 2, 2);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.font(11.5);
    partLabel(g, part, 0.5 * (l + r), 534);
}

void keyboard(Canvas& g) {
    g.fillStyle(pitchBlack);
    g.fillRect(0, 522, 968, 89);
    const int part = instrument.index();
    if (part == kFullStrings) {
        registerBand(g, kBass, 17, division(kCelloSplit));
        registerBand(g, kCello, division(kCelloSplit), division(kViolaSplit));
        registerBand(g, kViola, division(kViolaSplit), division(kViolinSplit));
        registerBand(g, kViolin, division(kViolinSplit), 951);
    } else {
        const Array<int, 5> top = {96, 96, 85, 76, 61};
        registerBand(g, part, division(bottomKey(part)),
                     part == kViolin ? 951 : division(top[part] + 1));
    }
    Array<double, 88> energy;
    for (int i = 0; i < kVoices; ++i) {
        const int index = sounding[i] - lowKey - 1;
        if (index >= 0 && index < keys.count) energy[index] = max(energy[index], strength[i]);
    }
    for (int layer = 0; layer < 2; ++layer) {
        const bool black = layer == 1;
        for (int i = 0; i < keys.count; ++i) {
            if (keys.black[i] != black) continue;
            const double l = keys.left[i] + 0.6;
            const double w = keys.right[i] - l - 0.6;
            const double y = keys.top;
            const double h = black ? keys.blackLength : keys.bottom - y;
            const bool hit = energy[i] > 0.015 || i == down;
            if (black) {
                g.fillStyle(0x07100F);
                g.fillRoundRect(l - 1, y, w + 2, h + 1, 1.8);
            }
            if (hit)
                g.linearGradient(0, y, 0, y + h, 0x9D5B2B, gold);
            else if (hoverKey == i)
                g.fillStyle(black ? 0x996342 : 0xb5b590);
            else if (black)
                g.linearGradient(0, y, 0, y + h, 0x09100E, 0x1e2624);
            else
                g.linearGradient(0, y, 0, y + h, 0x495c51, 0x707265);
            g.fillRoundRect(l, y, w, h, 1.6);
            if (black) {
                g.setStroke(hit ? straw : 0x435248, 0.9);
                g.strokeLine(l + 1.3, y + h - 3, l + w - 1.3, y + h - 3);
            } else if (i % 12 == 0) {
                g.align(TextAlign::Center, TextBaseline::Middle);
                g.monoFont(10.5);
                g.fillStyle(hit || hoverKey == i ? 0x101714 : ivory);
                fillNote(g, lowKey + i, l + 0.5 * w, y + h - 9);
            }
        }
    }
}

void statusLine(Canvas& g) {
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(11.5);
    g.fillStyle(sage);
    const int id = held != 0 ? held : (over != 0 ? over : (focused ? selected : 0));
    if (entry.active && entry.style == stroke.index()) {
        entry.show(g, pick(selected));
    } else if (id == cKeys && hoverKey >= 0) {
        g.monoFont(12);
        g.fillStyle(straw);
        fillNote(g, lowKey + hoverKey, 17, 623);
        g.fillStyle(sage);
        g.font(11.5);
        partLabel(g, family(instrument.index(), lowKey + hoverKey), 61, 623);
        g.fillText("Play near the front of a key for a stronger attack.", 138, 623);
    } else if (!available(id)) {
        if (id == cShift && available(cLegato))
            g.fillText("Turn on Legato to glide between overlapping notes.", 17, 623);
        else
            g.fillText("This control is inactive for the selected stroke.", 17, 623);
    } else if (id == cRing) {
        g.fillText(
            "Drag right for a longer ring. The curve estimates string decay before the room.", 17,
            623);
    } else if (id == cPart) {
        g.fillText("Full strings shares the keyboard between four sections, marked above the keys.",
                   17, 623);
    } else if (id == cSize) {
        g.fillText(
            "Solo plays one instrument, Desk a pair and Section three to five independent players.",
            17, 623);
    } else if (id == cStroke || id == cLegato) {
        g.fillText("Use Legato with Arco or Tremolo and overlap notes to keep the bow moving.", 17,
                   623);
    } else if (id == cContact || id == cDynamics || id == cFace) {
        g.fillText(
            "Drag on the strings to move Dynamics and Contact together. Double-click to reset.", 17,
            623);
    } else if (id != 0) {
        g.fillText(
            "Drag or scroll, hold Shift for precision, or type a value and press Enter. "
            "Double-click to reset.",
            17, 623);
    } else {
        g.fillText("Drag across the strings to play louder and down to move towards the bridge.",
                   17, 623);
    }
    g.fillStyle(lit(cBend) ? straw : sage);
    g.textAlign(TextAlign::Right);
    g.fillText("Bend range", 878, 623);
    g.monoFont(11.5);
    g.fillStyle(lit(cBend) ? straw : gold);
    g.fillText(bend.text(), 951, 623);
}

void draw(Canvas& g) {
    stage(g);
    keyboard(g);
    statusLine(g);
}

int hitTest(const Pointer& p) {
    hoverKey = keys.at(p.x(), p.y());
    if (hoverKey >= 0) return cKeys;
    if (p.over(17, 78, 426, 274)) return cFace;
    for (int id = cPart; id <= cStroke; ++id) {
        if (p.over(tabX(id), tabY(id), choiceCount(id) * tabWidth(id), tabHeight(id))) {
            option = floorToInt((p.x() - tabX(id)) / tabWidth(id));
            return id;
        }
    }
    if (available(cLegato)) {
        if (p.over(457, 352, 130, 45)) return cLegato;
        if (p.over(590, 352, 362, 45)) return cShift;
    } else if (p.over(17, 404, 273, 110))
        return cRing;
    if (p.over(457, 142, 495, 51)) return cDynamics;
    if (p.over(457, 193, 495, 51)) return cContact;
    if (p.over(804, 609, 156, 27)) return cBend;
    if (p.over(882, 1, 80, 63)) return cOutput;
    for (int id = cAttack; id <= cWidth; ++id)
        if (isDial(id) && p.over(dialX(id) - 42, dialY(id) - 47, 84, 94)) return id;
    return 0;
}

void playKey(int index, double y) {
    if (down == index) return;
    // A drag slurs by pressing the new key before lifting the old one.
    if (index >= 0) playNote(lowKey + index, keys.velocity(index, y), true);
    if (down >= 0) playNote(lowKey + down, 0.0, false);
    down = index;
}

void nudge(int id, double steps, bool fine) {
    const Param& p = pick(id);
    if (id <= cStroke || id == cLegato)
        p.edit(p.value() + steps);
    else if (id == cBend)
        p.edit(p.value() + steps * (fine ? 0.1 : 1.0));
    else
        p.editNormalized(p.normalized() + steps * (fine ? 0.0025 : 0.025));
}

void shortcut(const Pointer& p) {
    if (entry.style != stroke.index()) entry.active = false;
    if (selected > cStroke && selected != cLegato && available(selected) &&
        entry.read(p, selected, stroke.index(), pick(selected))) {
        focused = true;
        return;
    }
    if (p.key("Escape")) {
        focused = false;
        selected = 0;
        return;
    }
    if (p.key("Tab")) {
        do {
            selected += p.shift() ? -1 : 1;
            if (selected > cOutput) selected = cPart;
            if (selected < cPart) selected = cOutput;
        } while (!available(selected));
        focused = true;
    }
    if (selected == 0 || !available(selected)) return;
    focused = true;
    const Param& target = pick(selected);
    if (p.key("Left") || p.key("Down")) nudge(selected, -1, p.shift());
    if (p.key("Right") || p.key("Up")) nudge(selected, 1, p.shift());
    if (p.key("Home")) target.editNormalized(0);
    if (p.key("End")) target.editNormalized(1);
    if (p.key("Backspace") || p.key("Delete")) target.reset();
    if (selected == cLegato && (p.key("Space") || p.key("Enter"))) legato.edit(legato.on() ? 0 : 1);
    if (selected <= cStroke && p.digit() > 0 && p.digit() <= choiceCount(selected))
        target.edit(p.digit() - 1);
}

void pointer(const Pointer& p) {
    if (p.action() == PointerAction::Key) {
        shortcut(p);
        return;
    }
    if (p.action() == PointerAction::Leave || p.action() == PointerAction::Blur) {
        over = 0;
        hoverKey = -1;
        if (p.action() == PointerAction::Blur) {
            entry.active = false;
            focused = false;
            selected = 0;
            down = -1;
            held = 0;
        }
        return;
    }
    over = hitTest(p);
    if (p.action() == PointerAction::Wheel || p.action() == PointerAction::Press)
        entry.active = false;
    if (p.action() == PointerAction::Release) {
        if (down >= 0) playKey(-1, 0);
        held = 0;
    }
    if (p.action() == PointerAction::Wheel && over != 0 && over != cKeys && available(over))
        nudge(over == cFace ? cContact : over, over == cRing ? -p.wheel() : p.wheel(), p.shift());
    if (p.action() == PointerAction::Press) {
        held = available(over) ? over : 0;
        focused = false;
        selected = held <= cOutput ? held : 0;
        if (held == 0) return;
        if (held == cKeys) {
            playKey(hoverKey, p.y());
        } else if (held == cFace) {
            if (p.doubleClick()) {
                dynamics.reset();
                contact.reset();
            }
        } else if (held <= cStroke)
            pick(held).edit(option);
        else if (held == cLegato)
            legato.edit(legato.on() ? 0 : 1);
        else if (p.doubleClick())
            pick(held).reset();
        else if (isRail(held) && !p.shift() &&
                 p.over(railStart(held) - 7, railY(held) - 14, railSpan(held) + 14, 28))
            pick(held).editNormalized((p.x() - railStart(held)) / railSpan(held));
    }
    if (p.action() != PointerAction::Drag || held == 0 || !available(held)) return;
    const double fine = p.shift() ? 0.1 : 1.0;
    if (held == cKeys)
        playKey(hoverKey, p.y());
    else if (held == cRing)
        damping.editNormalized(damping.normalized() - fine * p.dx() / 190.0);
    else if (held == cFace) {
        dynamics.editNormalized(dynamics.normalized() + fine * p.dx() / 184.0);
        contact.editNormalized(contact.normalized() + fine * p.dy() / 92.0);
    } else if (held <= cStroke) {
        if (held == over) pick(held).edit(option);
    } else if (held != cLegato) {
        const Param& target = pick(held);
        const double delta = isRail(held) ? p.dx() / railSpan(held) : (p.dx() - p.dy()) / 166.0;
        target.editNormalized(target.normalized() + fine * delta);
    }
}

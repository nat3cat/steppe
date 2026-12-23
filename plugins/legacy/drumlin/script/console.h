// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Drumlin's editor: the bar above the kit and the console below it. Included
// inside Drumlin, after drawing.h.

// --- The bar above: the name, the readout and the level ---------------------------------

// Text from x on, and where it ends.
double written(Canvas& g, const char* text, double x, double y) {
    g.fillText(text, x, y);
    return x + g.measureText(text);
}
double pieceTitle(Canvas& g, int o, double x, double y) {
    const Array<const char*, 18> names = {
        "KICK 18×18",   "SNARE 14×5",      "SNARE 14×6",  "FLOOR TOM 14×14",  "LOW TOM 13\"",
        "MID TOM 12\"", "HIGH TOM 10\"",   "HI-HAT 14\"", "BRIGHT RIDE 20\"", "DARK RIDE 20\"",
        "CRASH 18\"",   "CRASH 20\"",      "CRASH 16\"",  "CHINA 20\"",       "CHINA 18\"",
        "SPLASH 8\"",   "ACCENT BELL 6\"", "COWBELL"};
    return written(g, names[o], x, y);
}
double artTitle(Canvas& g, int art, double x, double y) {
    const Array<const char*, 34> names = {"HARD BEATER",
                                          "ROUND BEATER",
                                          "CENTRE",
                                          "GHOST",
                                          "CROSS-STICK",
                                          "WIRES OFF",
                                          "CENTRE",
                                          "GHOST",
                                          "WIRES OFF",
                                          "",
                                          "",
                                          "",
                                          "",
                                          "CLOSED",
                                          "HALF OPEN",
                                          "OPEN",
                                          "FOOT CHICK",
                                          "FOOT SPLASH",
                                          "BOW",
                                          "BELL",
                                          "BOW",
                                          "BELL",
                                          "EDGE CRASH",
                                          "",
                                          "",
                                          "",
                                          "",
                                          "",
                                          "",
                                          "",
                                          "",
                                          "CHOKE",
                                          "CHOKE",
                                          "CHOKE"};
    return written(g, names[art], x, y);
}
bool artNamed(int art) const { return art >= 0 && (art < 9 || (art > 12 && art < 23) || art > 30); }
void groupTitle(Canvas& g, int j, double x, double y) const {
    const Array<const char*, 8> names = {"KICK", "SNARE", "TOMS", "HI-HAT",
                                         "RIDE", "CRASH", "PERC", "MAP"};
    g.fillText(names[j], x, y);
}

void drawHeader(Canvas& g) {
    // Dark walnut, with its grain and a brass line under it.
    g.linearGradient(0, 0, 0, kStageTop, 0x2a1d13, 0x130d08);
    g.fillRect(0, 0, kEdW, kStageTop);
    g.fillStyle(0x000000);
    g.globalAlpha(0.22);
    g.beginPath();
    for (int i = 0; i < 90; ++i) {
        const double len = 60.0 + 340.0 * grainAt(i + 901);
        g.rect(grainAt(i + 911) * (kEdW - len), 2.0 + grainAt(i + 921) * (kStageTop - 5.0), len,
               0.6);
    }
    g.fill();
    g.fillStyle(0xffffff);
    g.globalAlpha(0.08);
    g.fillRect(0, 0, kEdW, 1.0);
    g.fillStyle(0x000000);
    g.globalAlpha(0.7);
    g.fillRect(0, kStageTop - 2.0, kEdW, 2.0);
    g.fillStyle(kBrass);
    g.globalAlpha(0.6);
    g.fillRect(0, kStageTop - 2.6, kEdW, 0.8);
    g.globalAlpha(1.0);
    // The nameplate: engraved brass on two screws.
    const double px = 16.0, py = 8.0, pw = 156.0, ph = 30.0;
    g.fillStyle(0x000000);
    g.globalAlpha(0.5);
    g.fillRoundRect(px + 1.0, py + 2.0, pw, ph, 4.0);
    g.globalAlpha(1.0);
    g.linearGradient(0, py, 0, py + ph, 0xf0d896, 0x9a7630);
    g.fillRoundRect(px, py, pw, ph, 4.0);
    g.fillStyle(0xffffff);
    g.globalAlpha(0.1);
    g.beginPath();
    for (int i = 0; i < 40; ++i) {
        const double len = 20.0 + 70.0 * grainAt(i + 951);
        g.rect(px + 3.0 + grainAt(i + 961) * (pw - len - 6.0),
               py + 2.0 + grainAt(i + 971) * (ph - 4.0), len, 0.5);
    }
    g.fill();
    g.globalAlpha(0.6);
    g.fillRect(px + 4.0, py + 0.7, pw - 8.0, 0.8);
    g.globalAlpha(1.0);
    g.strokeStyle(0x5a3f12);
    g.globalAlpha(0.55);
    g.lineWidth(0.7);
    g.strokeRoundRect(px + 3.0, py + 3.0, pw - 6.0, ph - 6.0, 2.5);
    g.globalAlpha(1.0);
    for (int k = 0; k < 2; ++k) {
        const double sx = k == 0 ? px + 10.0 : px + pw - 10.0;
        g.radialGradient(sx - 0.8, py + ph * 0.5 - 0.8, 0.3, 3.2, 0xfff0c0, 0x6a4c18);
        g.fillCircle(sx, py + ph * 0.5, 2.3);
        g.setStroke(0x3a2608, 0.7);
        g.strokeLine(sx - 1.5, py + ph * 0.5 - 1.0, sx + 1.5, py + ph * 0.5 + 1.0);
    }
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.serifFont(18.0);
    g.fillStyle(0xfff4cc);
    g.globalAlpha(0.7);
    g.fillText("DRUMLIN", px + pw * 0.5, py + ph * 0.5 + 1.4);
    g.globalAlpha(1.0);
    g.fillStyle(0x2c1d08);
    g.fillText("DRUMLIN", px + pw * 0.5, py + ph * 0.5 + 0.5);
    g.textAlign(TextAlign::Left);
    g.boldFont(8.5);
    g.fillStyle(kBrass);
    g.globalAlpha(0.8);
    g.fillText("ACOUSTIC STAVE KIT", px + pw + 14.0, py + ph * 0.5 + 0.5);
    g.globalAlpha(1.0);
    drawReadout(g);
    drawMeter(g);
}

void drawReadout(Canvas& g) {
    const double x0 = 372.0, x1 = 828.0, y0 = 8.0, h = 30.0;
    const double cy = y0 + h * 0.5 + 0.5;
    const double lx = x0 + 16.0, rx = x1 - 16.0;
    // A dark glass window in the walnut.
    g.linearGradient(0, y0, 0, y0 + h, 0x070605, 0x15110d);
    g.fillRoundRect(x0, y0, x1 - x0, h, 5.0);
    g.strokeStyle(kBrass);
    g.globalAlpha(0.4);
    g.lineWidth(0.8);
    g.stroke();
    g.globalAlpha(1.0);
    g.textBaseline(TextBaseline::Middle);
    const int k =
        dragging == 1 || dragging == 5 ? dragCtl : (dragging == 3 ? kHalfOpenCtl : hotCtl);
    const int ms = dragging == 6 ? dragMap : (dragging == 0 ? hotMap : -1);
    const bool held = dragging == 2 || dragging == 4;
    const int o = held ? heldPiece : (dragging == 0 ? hotPiece : -1);
    if (ms >= 0) {
        g.fillStyle(kBrass);
        g.boldFont(9.5);
        g.textAlign(TextAlign::Left);
        if (ms == 35) {
            g.fillText("MIDI Map", lx, cy);
            g.fillStyle(kBrassLit);
            g.monoFont(11.5);
            g.textAlign(TextAlign::Right);
            g.fillText("CLICK TO RESET TO GM", rx, cy);
        } else {
            const int a = mapOrder[ms];
            const int mk = mapKey(a);
            Array<const char*, kArts> arts;
            artNames(arts);
            g.fillText(arts[a], lx, cy);
            if (mapDuplicate(a)) {
                g.fillStyle(kAmber);
                g.boldFont(7.5);
                g.textAlign(TextAlign::Center);
                g.fillText("SHARED NOTE", 0.5 * (x0 + x1) + 46.0, cy);
            }
            g.fillStyle(mk < 0 ? 0x8a7a5c : (mk != artDefault[a] ? kEmerald : kBrassLit));
            g.monoFont(12.5);
            g.textAlign(TextAlign::Right);
            drawNoteLabel(g, mk, rx, cy);
        }
    } else if (k >= 0) {
        g.fillStyle(kBrass);
        g.boldFont(9.5);
        g.textAlign(TextAlign::Left);
        ctlText(g, k, true, lx, cy);
        g.fillStyle(ctlActive(k) ? kBrassLit : 0x8a7a5c);
        g.monoFont(12.5);
        g.textAlign(TextAlign::Right);
        ctlText(g, k, false, rx, cy);
        if (!ctlActive(k)) {
            g.fillStyle(0x8a7a5c);
            g.boldFont(7.5);
            g.textAlign(TextAlign::Center);
            g.fillText(k == 9 ? "WIRES OFF" : "NO ROOM", 0.5 * (x0 + x1) + 40.0, cy);
        }
    } else if (hotPill >= 0 && dragging == 0) {
        const Array<const char*, 5> rooms = {"Studio", "Booth", "Live Room", "Hall", "Dry"};
        g.fillStyle(kBrass);
        g.boldFont(9.5);
        g.textAlign(TextAlign::Left);
        g.fillText("Space", lx, cy);
        g.fillStyle(hotPill == space.index() ? kBrassLit : 0xb89a62);
        g.monoFont(12.5);
        g.textAlign(TextAlign::Right);
        g.fillText(rooms[hotPill], rx, cy);
    } else if (hotTab >= 0 && dragging == 0) {
        g.fillStyle(kBrass);
        g.boldFont(9.5);
        g.textAlign(TextAlign::Left);
        g.fillText("Group", lx, cy);
        g.fillStyle(hotTab == selGroup ? kBrassLit : 0xb89a62);
        g.monoFont(12.5);
        g.textAlign(TextAlign::Right);
        groupTitle(g, hotTab, rx, cy);
    } else if (o >= 0 || lastPiece >= 0) {
        // A piece: the one held or under the pointer and what a click
        // there plays, or the last stroke.
        const bool live = o >= 0;
        const int piece = live ? o : lastPiece;
        const int art = held ? heldArt : (live ? hotArt : lastArt);
        const double vel = held ? heldVel : (live ? hotVel : lastVel);
        g.textAlign(TextAlign::Left);
        g.boldFont(10.0);
        g.fillStyle(live ? kBrassLit : 0xc7ad76);
        double x = pieceTitle(g, piece, lx, cy);
        if (artNamed(art)) {
            g.fillStyle(kBrass);
            g.globalAlpha(0.7);
            x = written(g, "   ·   ", x, cy);
            g.globalAlpha(1.0);
            g.fillStyle(art > 30 ? kAmber : (live ? kCream : 0xb9a988));
            artTitle(g, art, x, cy);
        }
        g.textAlign(TextAlign::Right);
        if (art >= 0 && art < kArts) {
            const int mk = mapKey(art);
            const double noteX = art <= 30 ? rx - 62.0 : rx;
            g.fillStyle(mk < 0 ? 0x8a7a5c : (mk != artDefault[art] ? kEmerald : 0xc9ad74));
            g.monoFont(10.5);
            drawNoteLabel(g, mk, noteX, cy);
        }
        if (art <= 30) {
            g.fillStyle(held ? kBrassLit : (live ? 0xcdb98c : 0x9a8660));
            g.monoFont(12.0);
            g.fillText(format("%d", roundToInt(clamp(vel, 0.0, 1.0) * 127.0)), rx, cy);
            g.fillStyle(0x9a8660);
            g.boldFont(7.5);
            g.fillText("VEL", rx - 30.0, cy + 0.5);
        }
    } else {
        // At rest: the kit as it stands.
        const double third = (rx - lx) / 3.0;
        const Array<const char*, 3> labels = {"ROOM", "WIDTH", "OUTPUT"};
        for (int j = 0; j < 3; ++j) {
            const double sx = lx + third * j + (j == 0 ? 0.0 : 18.0);
            g.fillStyle(0x9a8660);
            g.boldFont(7.5);
            g.textAlign(TextAlign::Left);
            const double vx = written(g, labels[j], sx, cy + 0.5) + 9.0;
            g.fillStyle(0xdcc898);
            g.monoFont(11.0);
            if (j == 0) g.fillText(space.text(), vx, cy);
            if (j == 1) g.fillText(width.text(), vx, cy);
            if (j == 2) g.fillText(output.text(), vx, cy);
        }
    }
    g.textAlign(TextAlign::Left);
}

// The main output's two peaks, -60 to +6 dBFS: green rising through
// amber to red, over a scale.
int meterColour(double db) const {
    if (db < -20.0) return blend(0x2a9457, 0x74cf6c, (db + 60.0) / 40.0);
    if (db < -6.0) return blend(0x74cf6c, 0xf6b93b, (db + 20.0) / 14.0);
    return blend(0xf6b93b, 0xea4630, (db + 6.0) / 7.0);
}
void drawMeter(Canvas& g) {
    const double x0 = 944.0, x1 = 1176.0;
    const int segs = 44;
    const double sw = (x1 - x0) / segs;
    g.fillStyle(0x000000);
    g.globalAlpha(0.55);
    g.fillRoundRect(x0 - 4.0, 5.5, x1 - x0 + 8.0, 22.5, 3.0);
    g.globalAlpha(1.0);
    g.strokeStyle(kBrass);
    g.globalAlpha(0.35);
    g.lineWidth(0.7);
    g.stroke();
    g.globalAlpha(1.0);
    g.textBaseline(TextBaseline::Middle);
    g.textAlign(TextAlign::Right);
    g.boldFont(9.0);
    for (int c = 0; c < 2; ++c) {
        const double y = 8.5 + c * 9.5;
        const double level = clamp((liveOut(c) + 60.0) / 66.0, 0.0, 1.0);
        g.fillStyle(kBrass);
        g.fillText(c == 0 ? "L" : "R", x0 - 11.0, y + 4.0);
        for (int i = 0; i < segs; ++i) {
            const bool lit = level * segs > i + 0.05;
            const int hue = meterColour(-60.0 + 66.0 * (i + 0.5) / segs);
            g.fillStyle(lit ? hue : blend(0x1a1714, hue, 0.1));
            g.fillRect(x0 + i * sw + 0.5, y, sw - 1.0, 7.0);
        }
    }
    // The scale.
    const Array<double, 6> marksAt = {-48.0, -36.0, -24.0, -12.0, -6.0, 0.0};
    g.textAlign(TextAlign::Center);
    g.monoFont(8.5);
    for (int j = 0; j < 6; ++j) {
        const double x = x0 + (x1 - x0) * (marksAt[j] + 60.0) / 66.0;
        g.fillStyle(kBrass);
        g.globalAlpha(0.7);
        g.fillRect(x - 0.4, 28.5, 0.8, 3.0);
        g.globalAlpha(0.85);
        g.fillStyle(marksAt[j] >= 0.0 ? 0xf08a6a : 0xc9ad74);
        g.fillText(format("%d", marksAt[j]), x, 37.6);
    }
    g.globalAlpha(1.0);
    g.textAlign(TextAlign::Left);
}

// --- The console below: the group's controls, and Kit, Space and Bus ------------------

// How loud a group's pieces are now, for its tab's lamp.
double groupEnergy(int j) const {
    double most = 0.0;
    for (int o = 0; o < kObjects; ++o)
        if (pieceGroup[o] == j) most = max(most, liveEnergy(o));
    return clamp(most, 0.0, 1.0);
}

void drawConsole(Canvas& g) {
    const double y = kStageBottom, h = kEdH - kStageBottom;
    // Charcoal slate, finely brushed, in a dark wooden lip.
    g.linearGradient(0, y, 0, y + h, 0x1f1b18, 0x0d0b0a);
    g.fillRect(0, y, kEdW, h);
    g.fillStyle(0xffffff);
    g.globalAlpha(0.022);
    g.beginPath();
    for (int i = 0; i < 180; ++i) {
        const double len = 60.0 + 320.0 * grainAt(i + 1501);
        g.rect(grainAt(i + 1601) * (kEdW - len), y + 6.0 + grainAt(i + 1701) * (h - 10.0), len,
               0.5);
    }
    g.fill();
    g.globalAlpha(1.0);
    g.linearGradient(0, y, 0, y + 5.0, 0x4a2c18, 0x1c100a);
    g.fillRect(0, y, kEdW, 5.0);
    g.fillStyle(0x000000);
    g.globalAlpha(0.6);
    g.fillRect(0, y - 3.0, kEdW, 3.0);
    g.globalAlpha(1.0);
    hairline(g, 0.0, kEdW, y + 0.4, kBrass, 0.55);
    hairline(g, 0.0, kEdW, y + 5.2, kBrass, 0.25);
    // The divide between the group and the kit's own controls, and
    // between Kit, Space and Bus.
    g.fillStyle(0x000000);
    g.globalAlpha(0.5);
    g.fillRect(617.2, y + 14.0, 1.2, h - 26.0);
    g.globalAlpha(1.0);
    g.fillStyle(kBrass);
    g.globalAlpha(0.3);
    g.fillRect(618.4, y + 14.0, 0.7, h - 26.0);
    g.fillRect(780.6, y + 40.0, 0.7, h - 58.0);
    g.fillRect(1030.6, y + 40.0, 0.7, h - 58.0);
    g.globalAlpha(1.0);
    // The three sections' titles between their rules.
    const Array<const char*, 3> titles = {"KIT", "SPACE", "BUS"};
    const Array<double, 3> left = {630.0, 790.0, 1040.0};
    const Array<double, 3> right = {772.0, 1022.0, 1180.0};
    g.boldFont(8.5);
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int j = 0; j < 3; ++j) {
        const double cx = 0.5 * (left[j] + right[j]);
        const double ty = kTabTop + kTabH * 0.5;
        const double half = 0.5 * g.measureText(titles[j]) + 9.0;
        g.fillStyle(kBrass);
        g.fillText(titles[j], cx, ty);
        hairline(g, left[j], cx - half, ty, kBrass, 0.4);
        hairline(g, cx + half, right[j], ty, kBrass, 0.4);
    }
    drawTabs(g);
    drawPills(g);
    if (selGroup == 7) drawMap(g);
    for (int k = 0; k < kCtls; ++k) {
        if (!ctlShown(k) || k == kSpaceCtl) continue;
        if (ctlChoice(k))
            drawOutput(g, k);
        else
            drawKnob(g, k);
    }
}

// The 4x9 MIDI Map grid: 35 remappable articulations plus RESET GM in the
// bottom-right slot. Drag vertically or wheel to change a note; double-click
// resets one entry; click auditions.
void drawMap(Canvas& g) {
    const double cw = mapCellW() - 3.0;
    const double ch = kMapRowH - 2.4;
    g.textBaseline(TextBaseline::Middle);
    for (int slot = 0; slot < 36; ++slot) {
        const double x = mapCellX(slot) + 1.0;
        const double y = mapCellY(slot) + 1.0;
        const bool hot = (slot == hotMap && dragging == 0) || (dragging == 6 && slot == dragMap);
        if (slot == 35) {
            g.linearGradient(0, y, 0, y + ch, hot ? 0x453520 : 0x2a231c, hot ? 0x261d10 : 0x16120e);
            g.fillRoundRect(x, y, cw, ch, 3.0);
            g.setStroke(hot ? kBrassLit : 0x5c4b2e, hot ? 1.0 : 0.75);
            g.stroke();
            g.boldFont(7.5);
            g.textAlign(TextAlign::Center);
            g.fillStyle(hot ? kBrassLit : kBrass);
            g.fillText("RESET GM", x + cw * 0.5, y + ch * 0.5 + 0.5);
            continue;
        }
        const int a = mapOrder[slot];
        const int mk = mapKey(a);
        const bool changed = mk != artDefault[a];
        const bool dup = mapDuplicate(a);
        const bool off = mk < 0;
        g.linearGradient(0, y, 0, y + ch, hot ? 0x342d26 : (changed ? 0x182b22 : 0x211d1a),
                         hot ? 0x1c1814 : (changed ? 0x0f1c16 : 0x13110f));
        g.fillRoundRect(x, y, cw, ch, 3.0);
        g.setStroke(hot ? kBrassLit : (dup ? kAmber : (changed ? 0x3b7a5a : 0x393126)),
                    hot || dup ? 1.0 : 0.7);
        g.stroke();
        g.boldFont(7.5);
        g.textAlign(TextAlign::Left);
        g.fillStyle(off ? 0x766c5e : (hot ? 0xffffff : kCream));
        mapShortName(g, a, x + 5.5, y + ch * 0.5 + 0.5);
        g.monoFont(8.0);
        g.textAlign(TextAlign::Right);
        g.fillStyle(off ? 0x766c5e : (dup ? kAmber : (changed ? 0x8ef0bc : kBrassLit)));
        drawNoteLabel(g, mk, x + cw - 5.0, y + ch * 0.5 + 0.5);
    }
    g.textAlign(TextAlign::Left);
}

// The seven piece groups' tabs plus the MIDI Map tab.
void drawTabs(Canvas& g) {
    const double w = (kInsRight - kInsLeft) / 8.0 - 3.5;
    g.fillStyle(0x000000);
    g.globalAlpha(0.5);
    g.fillRoundRect(kInsLeft - 3.0, kTabTop - 3.0, kInsRight - kInsLeft + 2.0, kTabH + 6.0, 6.0);
    g.globalAlpha(1.0);
    for (int j = 0; j < 8; ++j) {
        const double x = tabX(j) + 1.0, y = kTabTop;
        const bool on = j == selGroup;
        const bool hot = j == hotTab && dragging == 0;
        if (on)
            g.linearGradient(0, y, 0, y + kTabH, 0xf6e0a6, 0xb58a42);
        else
            g.linearGradient(0, y, 0, y + kTabH, hot ? 0x3a322a : 0x2a2420, 0x16130f);
        g.fillRoundRect(x, y, w, kTabH, 4.0);
        g.setStroke(on ? 0x6a4c18 : (hot ? kBrassLit : 0x4a3f2c), hot && !on ? 1.1 : 0.8);
        g.stroke();
        if (on) {
            g.fillStyle(0xffffff);
            g.globalAlpha(0.45);
            g.fillRect(x + 5.0, y + 1.2, w - 10.0, 1.0);
            g.globalAlpha(1.0);
        }
        g.boldFont(8.5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(on ? 0x221606 : (hot ? kBrassLit : 0xc9ad74));
        groupTitle(g, j, x + w * 0.5 + (j < 7 ? 3.5 : 0.0), y + kTabH * 0.5 + 0.5);
        // The piece-activity lamp (groups 0..6 only).
        if (j < 7) {
            const double e = groupEnergy(j);
            g.fillStyle(on ? 0x3a2a0c : 0x0a0908);
            g.fillCircle(x + 8.0, y + kTabH * 0.5, 2.4);
            g.fillStyle(blend(on ? 0x6a4c18 : 0x3a3020, on ? 0xfff6d8 : kAmber, e));
            g.fillCircle(x + 8.0, y + kTabH * 0.5, 1.7);
            if (e > 0.02 && !on) glow(g, x + 8.0, y + kTabH * 0.5, 9.0, kAmber, 0.25 * e, 5);
        }
    }
}

// The Space selector: five rooms.
void drawPills(Canvas& g) {
    const int at = space.index();
    const Array<const char*, 5> names = {"STUDIO", "BOOTH", "LIVE", "HALL", "DRY"};
    g.fillStyle(0x000000);
    g.globalAlpha(0.5);
    g.fillRoundRect(kPillX - 4.0, kPillY - 4.0, 4.0 * kPillStep + kPillW + 8.0, kPillH + 8.0, 7.0);
    g.globalAlpha(1.0);
    for (int j = 0; j < 5; ++j) {
        const double x = kPillX + j * kPillStep, y = kPillY;
        const bool on = j == at;
        const bool hot = j == hotPill && dragging == 0;
        if (on)
            g.linearGradient(0, y, 0, y + kPillH, 0xf6e0a6, 0xb58a42);
        else
            g.linearGradient(0, y, 0, y + kPillH, hot ? 0x3a322a : 0x2a2420, 0x16130f);
        g.fillRoundRect(x, y, kPillW, kPillH, 5.0);
        g.setStroke(on ? 0x6a4c18 : (hot ? kBrassLit : 0x4a3f2c), hot && !on ? 1.1 : 0.8);
        g.stroke();
        g.boldFont(7.5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(on ? 0x221606 : (hot ? kBrassLit : 0xc9ad74));
        g.fillText(names[j], x + kPillW * 0.5, y + kPillH * 0.5 + 0.5);
    }
    g.boldFont(7.5);
    g.fillStyle(kBrass);
    g.globalAlpha(0.75);
    g.fillText("ROOM", kPillX + 2.0 * kPillStep + kPillW * 0.5, kPillY + kPillH + 15.0);
    g.globalAlpha(1.0);
}

// A group's output: its name between two arrows that step it.
void drawOutput(Canvas& g, int k) {
    const double x = ctlX(k), y = ctlY(k);
    const bool compact = ctlRadius(k) < 20.0;
    const double w = compact ? 66.0 : 72.0, h = 22.0;
    const bool hot = (k == hotCtl && dragging == 0) || (dragging == 5 && k == dragCtl);
    const int at = ctlIndex(k);
    g.fillStyle(0x000000);
    g.globalAlpha(0.5);
    g.fillRoundRect(x - w * 0.5 - 3.0, y - h * 0.5 - 3.0, w + 6.0, h + 6.0, 7.0);
    g.globalAlpha(1.0);
    g.linearGradient(0, y - h * 0.5, 0, y + h * 0.5, at > 0 ? 0x23483a : 0x2a2420,
                     at > 0 ? 0x0f2219 : 0x16130f);
    g.fillRoundRect(x - w * 0.5, y - h * 0.5, w, h, 5.0);
    g.setStroke(hot ? kBrassLit : (at > 0 ? 0x3f8a66 : 0x4a3f2c), hot ? 1.1 : 0.8);
    g.stroke();
    // The arrows: dim at the list's ends.
    for (int side = 0; side < 2; ++side) {
        const double ax = side == 0 ? x - w * 0.5 + 8.0 : x + w * 0.5 - 8.0;
        const double way = side == 0 ? -1.0 : 1.0;
        const bool more = side == 0 ? at > 0 : at < 8;
        g.fillStyle(hot ? kBrassLit : kBrass);
        g.globalAlpha(more ? 0.9 : 0.22);
        g.beginPath();
        g.moveTo(ax + way * 2.6, y);
        g.lineTo(ax - way * 2.0, y - 3.6);
        g.lineTo(ax - way * 2.0, y + 3.6);
        g.closePath();
        g.fill();
    }
    g.globalAlpha(1.0);
    g.boldFont(9.0);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(at > 0 ? 0xbff2d6 : (hot ? kBrassLit : kCream));
    ctlText(g, k, false, x, y + 0.5);
    g.boldFont(7.5);
    g.fillStyle(hot ? kBrassLit : kBrass);
    ctlLabel(g, k, x, y + ctlRadius(k) + (compact ? 13.0 : 17.0));
}

// A knob: a dark track with the value's arc (emerald for a group's,
// amber for the kit's own), a knurled metal skirt, a warm dark cap in a
// brass ring and its pointer; the name below and the value under it.
void drawKnob(Canvas& g, int k) {
    const double x = ctlX(k), y = ctlY(k), r = ctlRadius(k);
    const bool compact = r < 20.0;
    const bool hot = (k == hotCtl && dragging == 0) || (dragging == 1 && k == dragCtl) ||
                     (dragging == 3 && k == kHalfOpenCtl);
    const double fade = ctlActive(k) ? 1.0 : 0.3;
    const double start = 0.75 * pi, sweep = 1.5 * pi;
    const double v = clamp(controlParam(k).normalized(), 0.0, 1.0);
    const double ra = r + (compact ? 5.0 : 6.0);
    const int arc = k >= 49 ? kAmber : kEmerald;
    const int arcLit = k >= 49 ? 0xffd590 : 0x9af0c0;
    g.lineCap(LineCap::Round);
    g.globalAlpha(fade);
    g.setStroke(0x070605, compact ? 3.4 : 4.0);
    g.strokeArc(x, y, ra, start, start + sweep);
    g.setStroke(0x2e2924, compact ? 2.2 : 2.8);
    g.strokeArc(x, y, ra, start, start + sweep);
    const double from = ctlBipolar(k) ? start + 0.5 * sweep : start;
    const double to = start + sweep * v;
    if (abs(to - from) > 0.01) {
        g.strokeStyle(hot ? arcLit : arc);
        g.strokeArc(x, y, ra, min(from, to), max(from, to));
    }
    if (ctlBipolar(k)) {
        g.fillStyle(kBrass);
        g.fillCircle(x, y - ra - 4.5, 1.1);
    }
    // Its shadow on the slate.
    g.fillStyle(0x000000);
    g.globalAlpha(0.55 * fade);
    g.fillCircle(x + 1.0, y + 2.6, r + 1.0);
    // The skirt: brushed metal, knurled.
    g.globalAlpha(fade);
    g.radialGradient(x - r * 0.35, y - r * 0.45, 1.0, r * 1.3, 0x9a968e, 0x2a2826);
    g.fillCircle(x, y, r);
    const int teeth = compact ? 32 : 44;
    for (int pass = 0; pass < 2; ++pass) {
        g.strokeStyle(pass == 0 ? 0xffffff : 0x000000);
        g.globalAlpha((pass == 0 ? 0.2 : 0.45) * fade);
        g.lineWidth(0.7);
        g.beginPath();
        for (int j = 0; j < teeth; ++j) {
            const double a = twoPi * (j + (pass == 0 ? 0.0 : 0.5)) / teeth;
            g.moveTo(x + cos(a) * (r - 3.4), y + sin(a) * (r - 3.4));
            g.lineTo(x + cos(a) * (r - 0.6), y + sin(a) * (r - 0.6));
        }
        g.stroke();
    }
    g.strokeStyle(0xffffff);
    g.globalAlpha(0.4 * fade);
    g.lineWidth(0.9);
    g.strokeArc(x, y, r - 0.5, 1.08 * pi, 1.82 * pi);
    // The brass ring and the warm dark cap.
    const double rc = r * 0.68;
    g.globalAlpha(fade);
    g.linearGradient(x - rc, y - rc, x + rc, y + rc, 0xf2dca4, 0x86662a);
    g.fillCircle(x, y, rc + 1.2);
    g.radialGradient(x - rc * 0.3, y - rc * 0.4, 0.5, rc * 1.25, 0x5a4332, 0x1a100a);
    g.fillCircle(x, y, rc - 0.2);
    // The pointer, across cap and skirt.
    const double a = start + sweep * v;
    const double ca = cos(a), sa = sin(a);
    g.strokeStyle(0x000000);
    g.globalAlpha(0.8 * fade);
    g.lineWidth(compact ? 2.8 : 3.4);
    g.strokeLine(x + ca * rc * 0.25, y + sa * rc * 0.25, x + ca * (r - 1.6), y + sa * (r - 1.6));
    g.strokeStyle(hot ? 0xffffff : kCream);
    g.globalAlpha(fade);
    g.lineWidth(compact ? 1.5 : 1.9);
    g.strokeLine(x + ca * rc * 0.28, y + sa * rc * 0.28, x + ca * (r - 2.2), y + sa * (r - 2.2));
    if (hot) {
        g.strokeStyle(kBrassLit);
        g.globalAlpha(0.8 * fade);
        g.lineWidth(1.0);
        g.strokeCircle(x, y, r + 1.6);
        glow(g, x, y, r + 16.0, arc, 0.1 * fade, 8);
    }
    // The name and the value.
    g.globalAlpha(fade);
    g.boldFont(7.5);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(hot ? kBrassLit : kBrass);
    ctlLabel(g, k, x, y + r + (compact ? 13.0 : 17.0));
    g.monoFont(compact ? 8.5 : 9.5);
    g.fillStyle(hot ? 0xffffff : kCream);
    g.globalAlpha(fade * (hot ? 1.0 : 0.82));
    ctlText(g, k, false, x, y + r + (compact ? 24.5 : 30.0));
    g.globalAlpha(1.0);
    g.lineCap(LineCap::Butt);
}

void draw(Canvas& g) {
    g.save();
    g.clip(0, kStageTop, kEdW, kStageBottom - kStageTop);
    drawFloor(g);
    drawRug(g);
    drawLight(g);
    drawKit(g);
    drawVignette(g);
    g.restore();
    drawConsole(g);
    drawHeader(g);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

PianoKeys keys;
int hover = -1, drag = -1, sounding = -1;
double travel = 0.0;

void editor(Editor& e) {
    e.size(960, 664);
    e.routes(494, 527, 443, 120);
    keys.lay(24, 61, 23, 466, 0.615);
    keys.top = 557.0;
    keys.bottom = 642.0;
    keys.blackLength = 52.0;
}

const Param& knob(int id) {
    if (id == 0) return tongue;
    if (id == 1) return buzz;
    if (id == 2) return air;
    if (id == 3 || id == 15) return opening;
    if (id == 4) return touch;
    if (id == 5) return motion;
    if (id == 6) return vibrato;
    if (id == 7) return rate;
    if (id == 8) return flutter;
    if (id == 9) return hall;
    if (id == 10) return level;
    if (id == 11) return breath;
    if (id == 12 && articulation.index() == 3) return length;
    if (id == 12) return release;
    if (id == 13) return glide;
    return swell;
}

double dialX(int id) {
    if (id < 5) return 50.0 + id * 81.0;
    if (id < 9) return 473.0 + (id - 5) * 82.0;
    return 821.0 + (id - 9) * 83.0;
}

void smallControls(Canvas& g) {
    g.linearGradient(0, 378, 0, 496, 0x193239, 0x10262e);
    g.fillRect(0, 378, 960, 118);
    g.setStroke(kLine, 1);
    g.strokeLine(0, 378.5, 960, 378.5);
    g.strokeLine(0, 495.5, 960, 495.5);
    g.strokeLine(423, 393, 423, 480);
    g.strokeLine(770, 393, 770, 480);
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int i = 0; i < 11; ++i) {
        const Param& p = knob(i);
        const int colour = i < 5 ? kGold : (i < 9 ? kLeaf : kBlue);
        const double x = dialX(i);
        const bool hot = i == hover || drag == i || (i == 3 && (hover == 15 || drag == 15));
        g.boldFont(12.3);
        g.fillStyle(hot ? colour : kIvory);
        g.fillText(p.name(), x, 398);
        controlRing(g, x, 437, 21.7, p.normalized(), i == 1 || i == 3 ? 0.5 : 0.0, colour, hot,
                    false);
        g.monoFont(11.7);
        g.fillStyle(colour);
        g.fillText(p.text(), x, 476);
    }
}

double stripStart(int id) { return id == 12 ? 91.0 : 324.0; }

double stripSpan(int id) { return id == 12 ? 88.0 : 82.0; }

void strip(Canvas& g, int id) {
    const Param& p = knob(id);
    const double x = id == 12 ? 23.0 : 250.0;
    const double left = stripStart(id);
    const double span = stripSpan(id);
    const int colour = id == 12 ? kGold : kLeaf;
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kIvory);
    g.boldFont(12.0);
    g.fillText(p.name(), x, 526.0);
    g.setStroke(0x304a50, 4.0);
    g.lineCap(LineCap::Round);
    g.strokeLine(left, 526, left + span, 526);
    const double pos = left + span * p.normalized();
    g.setStroke(colour, 3.0);
    g.strokeLine(left, 526, pos, 526);
    g.fillStyle(hover == id || drag == id ? kIvory : colour);
    g.fillCircle(pos, 526, 5.3);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.fillStyle(colour);
    g.monoFont(11.8);
    g.fillText(p.text(), x + 216.0, 526);
    g.lineCap(LineCap::Butt);
}

void keyboard(Canvas& g) {
    const int kind = instrument.index();
    const int low = toInt(family(kind, 53.0, 33.0, tenor.index() ? 41. : 34., 29.0));
    const int high = toInt(family(kind, 84.0, 77.0, tenor.index() ? 67. : 65., 62.0));
    g.fillStyle(0x050f13);
    g.fillRoundRect(20, 553, 449, 92, 5);
    Array<bool, 61> down;
    for (int i = 0; i < kNotes; ++i) {
        const int k = keyLight[i] - 24;
        if (k >= 0 && k < keys.count && keyForce[i] > 0.002) down[k] = true;
    }
    for (int slot = 0; slot < 2; ++slot) {
        for (int j = 0; j < keys.count; ++j) {
            const bool black = keys.black[j];
            if (black != (slot == 1)) continue;
            const double x = keys.left[j];
            const double w = keys.right[j] - x;
            const bool inRange = j + 24 >= low && j + 24 <= high;
            const double height = black ? keys.blackLength : keys.bottom - keys.top;
            const bool hit = down[j] || sounding == j;
            if (hit) {
                g.linearGradient(x, 553, x, 641, 0xc98034, kGold);
            } else if (hover == 200 + j) {
                g.fillStyle(kLeaf);
            } else if (black) {
                g.linearGradient(x, 553, x + w, 553, 0x061218, 0x1d292c);
            } else if (inRange) {
                g.linearGradient(x, 553, x, 640, 0x495d64, 0x72817c);
            } else {
                g.linearGradient(x, 553, x, 640, 0x2f4348, 0x475a5e);
            }
            g.fillRoundRect(x + 0.48, keys.top, w - 0.96, height, 1.8);
            if (black) {
                g.setStroke(0x041117, 1.1);
                g.stroke();
                g.fillStyle(0x455459);
                g.fillRoundRect(x + 1.6, keys.top + height - 4.3, w - 3.2, 2.6, 1.0);
            } else if (j % 12 == 0) {
                g.align(TextAlign::Center, TextBaseline::Middle);
                g.monoFont(9.0);
                g.fillStyle(hit || hover == 200 + j ? 0x0d2024 : 0xfff3d6);
                g.fillText(format("C%d", 1 + j / 12), x + 0.5 * w, keys.bottom - 10);
            }
        }
    }
    g.fillStyle(kGold);
    g.fillRoundRect(keys.left[low - 24], 553, keys.right[high - 24] - keys.left[low - 24], 2.4,
                    1.1);
}

void rail(Canvas& g, const Param& param, int first, int count, double x, double y, double size,
          int colour) {
    const Array<const char*, 3> groups = {"Solo", "Pair", "Section"};
    const Array<const char*, 4> dampers = {"Open", "Straight", "Wah", "Stopped"};
    const Array<const char*, 2> slides = {"Concert", "Bandstand"};
    const Array<const char*, 7> styles = {"Sustain", "Legato", "Marcato", "Staccato",
                                          "Swell",   "Fall",   "Lyrical"};
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(0x08181f);
    g.fillRoundRect(x - 2, y - 2, size * count + 4, 34, 6);
    for (int i = 0; i < count; ++i) {
        const double px = x + size * i;
        const bool lit = param.index() == i;
        g.fillStyle(lit ? colour : (hover == first + i ? 0x355159 : 0x152c34));
        g.fillRoundRect(px + 0.65, y, size - 1.3, 30.0, 4);
        g.fillStyle(lit ? kInk : kIvory);
        g.boldFont(12.0);
        const char* label = first == 140   ? slides[i]
                            : first == 110 ? groups[i]
                                           : (first == 120 ? dampers[i] : styles[i]);
        g.fillText(label, px + 0.5 * size, y + 15);
    }
}

void heading(Canvas& g, const char* text, double x, double y) {
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kMist);
    g.boldFont(10.4);
    g.fillText(text, x, y);
}

void header(Canvas& g) {
    g.fillStyle(kInk);
    g.fillRect(0, 0, 960, 62);
    mark(g, 24, 31);
    g.fillStyle(kIvory);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(32.5);
    g.fillText("Aurora", 68, 31);
    heading(g, "ORCHESTRAL BRASS", 192, 34);
    heading(g, "PLAYERS", 372, 31);
    rail(g, players, 110, 3, 436, 16, 73, kGold);
    heading(g, "OUT", 726, 31);
    g.fillStyle(0x263d43);
    const double l = clamp((60.0 + peakL) / 60.0, 0.0, 1.0);
    const double r = clamp((60.0 + peakR) / 60.0, 0.0, 1.0);
    for (int i = 0; i < 24; ++i) {
        const double x = 762.0 + 5.0 * i;
        const int colour = i > 21 ? 0xf2a568 : (i > 17 ? kGold : kLeaf);
        g.fillStyle(l * 24.0 > i ? colour : 0x263d43);
        g.fillRoundRect(x, 24, 3.7, 5.7, 0.7);
        g.fillStyle(r * 24.0 > i ? colour : 0x263d43);
        g.fillRoundRect(x, 33, 3.7, 5.7, 0.7);
    }
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.fillStyle(kIvory);
    g.monoFont(11.5);
    const double highest = max(peakL.value(), peakR.value());
    g.fillText(highest > -99.0 ? format("%.1f dB", highest) : "–", 943, 31);
    g.setStroke(kLine, 1);
    g.strokeLine(0, 61.5, 960, 61.5);
}

void hero(Canvas& g) {
    const int kind = instrument.index();
    horizon(g);
    heading(g, "INSTRUMENT", 25, 88);
    const Array<const char*, 4> names = {"Trumpet", "Horn", "Trombone", "Tuba"};
    const Array<const char*, 4> ranges = {"F3 – C6", "A1 – F5", "Bb1 – F4", "F1 – D4"};
    for (int i = 0; i < 4; ++i) {
        const double y = 123.0 + 40.0 * i;
        const bool chose = i == kind;
        if (chose || hover == 100 + i) {
            g.fillStyle(chose ? 0x344642 : 0x254047);
            g.fillRoundRect(15, y - 18.0, 141, 36, 4);
        }
        g.fillStyle(chose ? kGold : 0xd8e6dd);
        g.serifFont(19.0);
        g.fillText(names[i], 25, y);
        if (chose) {
            g.fillStyle(kGold);
            g.beginPath();
            g.moveTo(142, y - 4);
            g.lineTo(147, y);
            g.lineTo(142, y + 4);
            g.lineTo(137, y);
            g.closePath();
            g.fill();
        }
    }
    g.monoFont(11.5);
    g.fillStyle(kMist);
    g.fillText(kind == 2 && tenor.index() ? "F2 – G4" : ranges[kind], 25, 284);
    BellView view;
    view.mute = mute.index();
    view.bandstand = kind == 2 && tenor.index() == 1;
    view.hot = hover == 15 || drag == 15 || hover == 3 || drag == 3;
    view.opening = opening.normalized();
    int key = -1;
    for (int i = 0; i < kNotes; ++i) {
        if (keyLight[i] >= 0 && keyForce[i] > view.pressure) {
            view.pressure = keyForce[i];
            if (!view.hot) view.opening = keyOpening[i];
            key = keyLight[i];
        }
    }
    if (sounding >= 0) key = 24 + sounding;
    int distance = 0;
    if (key >= 0 && (sounding >= 0 || view.pressure > 0.002)) {
        distance = extension(kind, key);
        g.fillStyle(kGold);
        g.align(TextAlign::Right, TextBaseline::Middle);
        fillNote(g, key, 148, 284);
    }
    g.save();
    g.clip(174, 62, 581, 246);
    g.translate(200, 73);
    if (kind == 0) trumpetPicture(g, view, distance);
    if (kind == 1) hornPicture(g, view, distance);
    if (kind == 2) trombonePicture(g, view, distance);
    if (kind == 3) tubaPicture(g, view, distance);
    g.restore();
    if (kind == 2) rail(g, tenor, 140, 2, 164, 270, 89, kGold);
    if (hover == 15 || drag == 15) {
        g.fillStyle(kInk);
        g.fillRoundRect(590, 266, 158, 27, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(kLeaf);
        g.boldFont(12);
        g.fillText(
            drag == 15 ? format("Opening   %.0f%%", 100.0 * view.opening) : "Drag to open the bell",
            669, 280);
    }
    controlRing(g, 858, 176, 55, breath.normalized(), 0.0, kGold, hover == 11 || drag == 11, true);
    if (view.pressure > 0.0001) {
        g.setStroke(kLeaf, 2.0);
        g.dialArc(858, 176, 44, sqrt(min(view.pressure, 1.0)), 0.0);
    }
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(kIvory);
    g.serifFont(26);
    g.fillText(format("%.0f%%", breath.value() * 100.0), 858, 176);
    g.boldFont(13.0);
    g.fillText(breath.name(), 858, 263);
    g.serifItalicFont(15);
    g.fillStyle(kGold);
    g.fillText("pp", 805, 244);
    g.fillText("ff", 911, 244);
}

void draw(Canvas& g) {
    g.fillStyle(0x0e212a);
    g.fillRect(0, 0, 960, 664);
    header(g);
    hero(g);
    heading(g, "MUTE", 23, 323);
    heading(g, "ARTICULATION", 413, 323);
    rail(g, mute, 120, 4, 23, 335, 91, kGold);
    rail(g, articulation, 130, 7, 413, 335, 75, kLeaf);
    smallControls(g);
    heading(g, "MODULATION", 495, 514);
    const int style = articulation.index();
    strip(g, 12);
    if (style == 1 || style == 4 || style == 6) {
        strip(g, style == 1 ? 13 : 14);
    } else {
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(kMist);
        g.serifItalicFont(13.8);
        if (style == 0)
            g.fillText(mute.index() == 0 ? "Play near the front for more force"
                                         : "Drag the bell to move the hand",
                       466, 526);
        if (style == 2) g.fillText("Lean into the start of each note", 466, 526);
        if (style == 3) g.fillText("Lift early to clip the note", 466, 526);
        if (style == 5) g.fillText("Lift a key to start the fall", 466, 526);
    }
    keyboard(g);
}

int hit(const Pointer& p) {
    for (int i = 0; i < 11; ++i)
        if (p.over(dialX(i) - 37, 388, 74, 99)) return i;
    if (p.within(858, 176, 79)) return 11;
    const int kind = instrument.index();
    if (kind == 0 && p.over(581, 88, 168, 141)) return 15;
    if (kind == 1 && p.over(551, 85, 150, 157)) return 15;
    if (kind == 2 && p.over(482, 87, 153, 127)) return 15;
    if (kind == 3 && p.over(336, 70, 170, 99)) return 15;
    if (p.over(16, 510, 224, 33)) return 12;
    if (p.over(245, 510, 230, 33)) {
        if (articulation.index() == 1) return 13;
        if (articulation.index() == 4 || articulation.index() == 6) return 14;
    }
    if (p.over(15, 103, 141, 160)) return 100 + clamp(toInt((p.y() - 103.0) / 40.0), 0, 3);
    if (p.over(436, 16, 219, 30)) return 110 + clamp(toInt((p.x() - 436.0) / 73.0), 0, 2);
    if (p.over(23, 335, 364, 30)) return 120 + clamp(toInt((p.x() - 23.0) / 91.0), 0, 3);
    if (p.over(413, 335, 525, 30)) return 130 + clamp(toInt((p.x() - 413.0) / 75.), 0, 6);
    if (kind == 2 && p.over(164, 270, 178, 30)) return p.x() < 253. ? 140 : 141;
    const int key = keys.at(p.x(), p.y());
    return key >= 0 ? 200 + key : -1;
}

void play(int key, double y) {
    if (key == sounding) return;
    // Start before releasing, so a drag across a legato keyboard slurs.
    if (key >= 0) playNote(24 + key, keys.velocity(key, y), true);
    if (sounding >= 0) playNote(24 + sounding, 0.0, false);
    sounding = key;
}

void pointer(const Pointer& p) {
    const auto action = p.action();
    hover = action == PointerAction::Leave ? -1 : hit(p);
    if (action == PointerAction::Release) {
        play(-1, p.y());
        drag = -1;
        return;
    }
    if (action == PointerAction::Wheel && hover >= 0 && hover <= 15) {
        const Param& param = knob(hover);
        param.editNormalized(param.normalized() + p.wheel() * (p.shift() ? 0.004 : 0.03));
    }
    if (action == PointerAction::Press) {
        drag = hover;
        if (drag < 0) return;
        if (drag >= 200) {
            play(drag - 200, p.y());
        } else if (drag >= 140) {
            tenor.edit(drag - 140);
        } else if (drag >= 130) {
            articulation.edit(drag - 130);
        } else if (drag >= 120) {
            mute.edit(drag - 120);
        } else if (drag >= 110) {
            players.edit(drag - 110);
        } else if (drag >= 100) {
            instrument.edit(drag - 100);
        } else {
            const Param& param = knob(drag);
            if (p.doubleClick())
                param.reset();
            else if (drag >= 12 && drag <= 14 && !p.shift()) {
                const double offset = stripStart(drag);
                const double span = stripSpan(drag);
                if (p.x() >= offset - 5.0 && p.x() <= offset + span + 5.0)
                    param.editNormalized((p.x() - offset) / span);
            }
            travel = param.normalized();
        }
    }
    if (action == PointerAction::Drag && drag >= 0) {
        if (drag >= 200) {
            play(keys.at(p.x(), p.y()), p.y());
        } else if (drag <= 15) {
            const double delta = drag == 15
                                     ? (p.dx() - p.dy()) / 156.0
                                     : (drag >= 12 ? p.dx() / stripSpan(drag) : -p.dy() / 167.0);
            travel = clamp(travel + delta * (p.shift() ? 0.16 : 1.0), 0.0, 1.0);
            knob(drag).editNormalized(travel);
        }
    }
}

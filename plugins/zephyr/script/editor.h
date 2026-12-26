// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

PianoKeys piano;
int hot = -1;
int drag = -1;
int downKey = -1;
int hoverKey = -1;
int selected = -1;
bool relative = false;

void layKeys() {
    if (piano.count > 0) return;
    piano.lay(28, 81, 26.0, 974.0, 0.62);
    piano.top = 588.0;
    piano.bottom = 651.0;
    piano.blackLength = 38.5;
}

void editor(Editor& e) {
    e.size(1000, 666);
    e.routes(489, 451, 485, 111);
    e.keyInput();
    layKeys();
}

const Param& controlAt(int index) const {
    if (index == 0) return pressure;
    if (index == 1) return tongue;
    if (index == 2) return air;
    if (index == 3) return focus;
    if (index == 4) return vibrato;
    if (index == 5) return rate;
    if (index == 6) return delay;
    if (index == 7) return room;
    if (index == 8) return tune;
    if (index == 9) return volume;
    if (index == 10 && playing.index() == 2) return length;
    if (index == 10) return release;
    if (index == 11) return connection;
    if (index == 12) return touch;
    if (index == 13) return keys;
    return motion;
}

void tabs(Canvas& g) {
    const Array<const char*, 5> names = {"Flute", "Piccolo", "Clarinet", "Oboe", "Bassoon"};
    const Array<const char*, 3> modes = {"Poly", "Legato", "Short"};
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int j = 0; j < 5; ++j) {
        const double x = 221.0 + 110.0 * j;
        const bool current = instrument.index() == j;
        if (current) {
            g.linearGradient(0, 17, 0, 51, 0xe6c388, 0xc59b5d);
            g.fillRoundRect(x + 5.0, 16.0, 100.0, 35.0, 6.5);
            g.setStroke(0xFFEDC9, 0.65);
            g.stroke();
        } else if (hot == j + 20) {
            g.fillStyle(0x293634);
            g.fillRoundRect(x + 5.0, 16.0, 100.0, 35.0, 6.5);
        }
        g.fillStyle(current ? 0x19231E : (hot == j + 20 ? kPaper : kCaption));
        g.serifFont(17);
        g.fillText(names[j], x + 55, 33.3);
    }
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kPaper);
    g.font(13.4);
    g.fillText(playing.name(), 27, 267);
    g.fillStyle(0x101917);
    g.fillRoundRect(90, 251, 245, 32, 6.5);
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int j = 0; j < 3; ++j) {
        const double x = 91.0 + j * 81.0;
        const bool current = playing.index() == j;
        if (current || hot == 30 + j) {
            g.fillStyle(current ? 0x364D45 : 0x24332E);
            g.fillRoundRect(x + 1.0, 253.0, 79.0, 28.0, 5.0);
            g.setStroke(current ? 0x5F8376 : 0x34463E, 0.9);
            g.stroke();
        }
        g.fillStyle(current ? kSea : (hot == j + 30 ? kPaper : kCaption));
        g.boldFont(12.4);
        g.fillText(modes[j], x + 40.5, 267);
    }
}

void readout(Canvas& g) {
    const int wind = instrument.index();
    const double flow = airflow.value();
    int note = -1;
    double best = 0.008;
    for (int j = 0; j < kVoices; ++j) {
        if (strength[j] > best) {
            note = fingering[j];
            best = strength[j];
        }
    }
    const int low = bottomKey(wind);
    const int high = topKey(wind);
    const double height = clamp((note - low) * 1.0 / (high - low), 0.0, 1.0);
    backdrop(g, wind, flow, height);
    compass(g, wind);
    airGauge(g, flow);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kCaption);
    g.font(12);
    if (drag == 41 || hot == 41) {
        g.fillText("Slide across to play. Press lower in the picture for more air.", 27, 217.5);
    } else if (hot == 40 || drag == 40) {
        g.fillText("Play near the front of the keys for a firmer attack.", 27, 217.5);
    } else if (hot == 11 && playing.index() != 1) {
        g.fillText("Choose Legato to change the overlap between fingerings.", 27, 217.5);
    } else if ((hot >= 0 && hot < 15) || (drag >= 0 && drag < 15)) {
        g.fillText("Shift for fine adjustment. Double-click to reset.", 27, 217.5);
    } else {
        g.fillText("Play the instrument or the keys below", 27, 217.5);
    }
    const int display = hoverKey >= 0 ? hoverKey : note;
    if (display >= 0) {
        if ((hot == 41 || drag == 41) && display >= low && display <= high) {
            const double width = wind == kPiccolo ? 638.0 : 850.0;
            const double x = 500.0 + width * ((display - low) * 1.0 / (high - low) - 0.5);
            g.fillStyle(kGold);
            g.beginPath();
            g.moveTo(x - 4.8, 99.0);
            g.lineTo(x, 105.0);
            g.lineTo(x + 4.8, 99.0);
            g.closePath();
            g.fill();
        }
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(14.5);
        g.fillStyle(kGold);
        concertName(g, display, 500, 217.5);
    }
}

void keyboard(Canvas& g) {
    const int low = bottomKey(instrument.index());
    const int high = topKey(instrument.index());
    g.fillStyle(0x0D1715);
    g.fillRoundRect(22, 580, 956, 75, 4.0);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.monoFont(10.5);
    for (int layer = 0; layer < 2; ++layer) {
        for (int k = 0; k < piano.count; ++k) {
            const bool black = piano.black[k];
            if (black != (layer == 1)) continue;
            const int key = 28 + k;
            const double x = piano.left[k] + 0.5;
            const double w = piano.right[k] - piano.left[k] - 1.0;
            const double y = piano.top;
            const double h = black ? piano.blackLength : piano.bottom - y;
            const bool native = key >= low && key <= high;
            double power = key == downKey ? 1.0 : 0.0;
            for (int j = 0; j < kVoices; ++j)
                if (fingering[j] == key) power = max(power, strength[j]);
            if (power > 0.015 || hoverKey == key) {
                const int lit = power > 0.015 ? kGold : kSea;
                g.linearGradient(x, y, x, y + h, blend(0x1D3531, lit, 0.38), lit);
            } else if (black) {
                g.linearGradient(x, y, x, y + h, 0x080E0D, native ? 0x212a26 : 0x141b1a);
            } else if (native) {
                g.linearGradient(x, y, x, y + h, 0x53645d, 0x70766a);
            } else {
                g.linearGradient(x, y, x, y + h, 0x374843, 0x495750);
            }
            g.fillRoundRect(x, y - 2, w, h + 2.0, black ? 2.0 : 1.6);
            if (black) {
                g.setStroke(0x0E1513, 1.2);
                g.stroke();
                hairline(g, x + 1.6, x + w - 1.6, y + h - 3.5, kPaper, 0.32);
            } else if (key % 12 == 0) {
                g.fillStyle(power > 0.015 || hoverKey == key ? 0x16221d : kPaper);
                fillNote(g, key, x + w * 0.5, y + h - 11.3);
            }
        }
    }
    g.fillStyle(0x0B1413);
    g.fillRect(24, 580, 951, 8.0);
    g.fillStyle(kSea);
    g.fillRoundRect(piano.left[low - 28], 582.0, piano.right[high - 28] - piano.left[low - 28], 2.6,
                    1.2);
}

void draw(Canvas& g) {
    layKeys();
    g.linearGradient(0, 240, 0, 666, 0x222D2A, 0x151E1C);
    g.fillRect(0, 0, 1000, 666);
    g.fillStyle(0x151F1E);
    g.fillRect(0, 0, 1000, 66);
    plume(g);
    meterPair(g, peakL, peakR);
    readout(g);
    tabs(g);
    g.setStroke(kLine, 1.0);
    g.strokeLine(458, 299, 458, 424);
    g.strokeLine(725, 299, 725, 424);
    hairline(g, 26, 974, 438.5, kLine, 1.0);
    for (int j = 0; j < 15; ++j) {
        Strip s;
        s.place(j);
        const bool hover = drag == j || (drag < 0 && hot == j);
        if (j < 10)
            knob(g, controlAt(j), j, s.x, s.y, hover);
        else
            slider(g, controlAt(j), s, j, hover, j != 11 || playing.index() == 1);
        if (selected == j && (j != 11 || playing.index() == 1)) {
            const double anchor = j < 10 ? s.x : s.end - 21.0;
            hairline(g, anchor - 19.5, anchor + 19.5, j < 10 ? 428 : s.y + 11.0, kPaper, 0.68);
        }
    }
    keyboard(g);
}

int locate(const Pointer& p) const {
    for (int j = 0; j < 5; ++j)
        if (p.over(221 + j * 110, 12, 110, 43)) return 20 + j;
    for (int j = 0; j < 3; ++j)
        if (p.over(91 + j * 81, 250, 81, 34)) return 30 + j;
    for (int j = 0; j < 15; ++j) {
        Strip s;
        s.place(j);
        if (j < 10 && p.over(s.x - 41.0, 292, 82.0, 139.0)) return j;
        if (j == 0 && p.within(s.x, s.y, 51.0)) return j;
        if (j >= 10 && p.over(s.x - 3.0, s.y - 15.0, s.end - s.x + 6.0, 30)) return j;
    }
    if (piano.at(p.x(), p.y()) >= 0) return 40;
    if (p.over(0, 66, 1000, 173)) return 41;
    return -1;
}

int keyAt(const Pointer& p, int area) const {
    if (area == 40) {
        const int k = piano.at(p.x(), p.y());
        if (k >= 0) return 28 + k;
    }
    if (area == 41) {
        const int wind = instrument.index();
        const int low = bottomKey(wind);
        const int high = topKey(wind);
        const double w = wind == kPiccolo ? 638.0 : 850.0;
        return low + roundToInt((high - low) * clamp((p.x() - 500.0) / w + 0.5, 0.0, 1.0));
    }
    return -1;
}

void audition(const Pointer& p, int nextKey) {
    if (nextKey == downKey) return;
    // Make before break so a drag can slur between fingerings.
    if (nextKey >= 0) {
        const double velocity = drag == 40 ? piano.velocity(nextKey - 28, p.y())
                                           : clamp((p.y() - 61.0) / 143.0, 0.2, 1.0);
        playNote(nextKey, velocity, true);
    }
    if (downKey >= 0) playNote(downKey, 0.0, false);
    downKey = nextKey;
}

void pointer(const Pointer& p) {
    layKeys();
    if (p.action() == PointerAction::Leave) {
        hot = -1;
        hoverKey = -1;
        return;
    }
    if (p.action() == PointerAction::Blur) {
        selected = -1;
        return;
    }
    if (p.action() == PointerAction::Key) {
        if (selected < 0 || (selected == 11 && playing.index() != 1)) return;
        const Param& knob = controlAt(selected);
        const double nudge = p.shift() ? 0.001 : 0.01;
        if (p.key("Up") || p.key("Right")) knob.editNormalized(knob.normalized() + nudge);
        if (p.key("Down") || p.key("Left")) knob.editNormalized(knob.normalized() - nudge);
        if (p.key("Home")) knob.editNormalized(0.0);
        if (p.key("End")) knob.editNormalized(1.0);
        if (p.key("Backspace")) knob.reset();
        return;
    }
    hot = locate(p);
    hoverKey = keyAt(p, hot);
    if (p.action() == PointerAction::Release) {
        audition(p, -1);
        drag = -1;
        return;
    }
    if (p.action() == PointerAction::Move) return;
    const bool press = p.action() == PointerAction::Press;
    const bool wheel = p.action() == PointerAction::Wheel;
    if (press) {
        selected = -1;
        drag = hot;
    }
    if ((press || wheel) && hot >= 20 && hot < 40) {
        if (hot < 30)
            instrument.edit(press ? hot - 20 : instrument.value() + p.wheel());
        else
            playing.edit(press ? hot - 30 : playing.value() + p.wheel());
        return;
    }
    if ((press || p.action() == PointerAction::Drag) && drag >= 40) {
        hoverKey = keyAt(p, drag);
        audition(p, hoverKey);
        return;
    }
    const int j = wheel ? hot : drag;
    if (j < 0 || j >= 15 || (j == 11 && playing.index() != 1)) return;
    selected = j;
    const Param& target = controlAt(j);
    const double fine = p.shift() ? 0.1 : 1.0;
    if (wheel) {
        target.editNormalized(target.normalized() + p.wheel() * fine * 0.025);
    } else if (press && p.doubleClick()) {
        target.reset();
        drag = -1;
    } else if (j >= 10) {
        Strip s;
        s.place(j);
        if (press) relative = p.shift() || p.x() < s.railX - 6.0 || p.x() > s.railX + s.span + 6.0;
        if (!relative && !p.shift())
            target.editNormalized((p.x() - s.railX) / s.span);
        else if (!press)
            target.editNormalized(target.normalized() + p.dx() * fine / s.span);
    } else if (!press) {
        target.editNormalized(target.normalized() - p.dy() * fine / 155.0);
    }
}

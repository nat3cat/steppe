// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

PianoKeys keyboard;
int over = -1, down = -1, hover = -1, adjust = -1, heldKey = -1, hoverNote = -1;
bool moved = false, glide = false, picking = false;
double oldValue = 0.0, origin = 0.0;
Array<double, kStops> remembered;

void editor(Editor& view) {
    view.size(kWidth, kHeight);
    view.keyInput();
}

void placeKeys() {
    if (keyboard.count > 0) return;
    keyboard.lay(36, 61, 21.0, 1011.0, .57);
    keyboard.top = 504;
    keyboard.bottom = 606;
    keyboard.blackLength = 62;
}

const Param& slider(int i) const {
    if (i == 0) return swell;
    if (i == 1) return touch;
    if (i == 2) return speech;
    if (i == 3) return bloom;
    if (i == 4) return chiff;
    if (i == 5) return action;
    if (i == 6) return balance;
    if (i == 7) return pitch;
    if (i == 8) return scatter;
    if (i == 9) return trem;
    if (i == 10) return rate;
    if (i == 11) return width;
    if (i == 12) return distance;
    return output;
}

bool loaded(int i) const { return i >= 9 ? route.index() != 0 : route.index() != 3; }

void toggleRank(int i) {
    const auto& param = drawstop(i);
    if (param > 0.0) {
        remembered[i] = param.value();
        param.edit(0);
    } else
        param.edit(remembered[i] > 0.0 ? remembered[i] : 1.0);
}

void combination(bool lower, int which) {
    for (int j = lower ? 9 : 0; j < (lower ? kStops : 9); ++j) {
        const bool quiet = j == kBourdon || j == kFlute || j == kStopped;
        const bool full = !quiet && j != kCeleste;
        const bool active = (which == 0 && quiet) || (which == 1 && full);
        drawstop(j).edit(active ? 1.0 : 0.0);
    }
}

void clearRow(bool pedal) { combination(pedal, 2); }

void keyCommand(const Pointer& p) {
    const int slot = p.digit() - 1;
    if (slot >= 0 && slot < (p.shift() ? 8 : 9)) toggleRank(slot + (p.shift() ? 9 : 0));
    if (p.digit() == 0) clearRow(p.shift());
    if (p.key("f")) combination(p.shift(), 0);
    if (p.key("p")) combination(p.shift(), 1);
}

void pointer(const Pointer& p) {
    placeKeys();
    const bool press = p.action() == PointerAction::Press;
    const bool drag = p.action() == PointerAction::Drag;
    const bool wheel = p.action() == PointerAction::Wheel;
    if (p.action() == PointerAction::Key) {
        keyCommand(p);
        return;
    }
    over = -1;
    hover = -1;
    hoverNote = -1;
    if (p.action() == PointerAction::Leave || p.action() == PointerAction::Blur) return;
    if (p.action() == PointerAction::Release || press) {
        if (down >= 0 && !moved) toggleRank(down);
        down = -1;
        adjust = -1;
        heldKey = -1;
        glide = false;
        picking = false;
        moved = false;
    }
    if (press || wheel) {
        if (p.over(232, 26, 324, 35)) {
            if (press)
                route.edit(clamp(floorToInt((p.x() - 232) / 81), 0, 3));
            else
                route.edit(wrap(route.index() + (p.wheel() < 0 ? 1 : -1), 4));
        }
        if (p.over(568, 26, 89, 35)) {
            route.edit(1);
            if (wheel) split.edit(split + (p.wheel() > 0 ? 1 : -1));
            if (press) split.edit(split + (p.x() > 612 ? 1 : -1));
        }
        if (p.over(139, 339, 273, 30)) {
            if (press)
                accord.edit(clamp(floorToInt((p.x() - 139) / 91), 0, 2));
            else
                accord.edit(wrap(accord.index() + (p.wheel() < 0 ? 1 : -1), 3));
        }
        if (p.over(482, 339, 99, 30)) {
            const int dir = press ? (p.x() > 532 ? 1 : -1) : (p.wheel() > 0 ? 1 : -1);
            root.edit(wrap(root.index() + dir, 12));
        }
    }
    for (int group = 0; group < 2; ++group) {
        const double y = group == 0 ? kManualY : kPedalY;
        if (press && p.over(23, y - 48, 92, 26)) route.edit(group == 0 ? 0 : 3);
        if (press && p.over(25, y - 13, 88, 26)) combination(group == 1, p.alt() ? 2 : 0);
        if (press && p.over(25, y + 17, 88, 26)) combination(group == 1, p.alt() ? 2 : 1);
    }
    hoverNote = keyboard.at(p.x(), p.y());
    if (press && hoverNote >= 0) {
        if (p.alt()) {
            route.edit(1);
            picking = true;
        } else
            glide = true;
    }
    if ((press || drag) && picking && hoverNote >= 0) split.edit(36 + hoverNote);
    if ((press || drag) && glide && heldKey != hoverNote) {
        if (heldKey >= 0) playNote(36 + heldKey, 0.0, false);
        heldKey = hoverNote;
        if (heldKey >= 0) playNote(36 + heldKey, keyboard.velocity(heldKey, p.y()), true);
    }
    for (int i = 0; i < kStops; ++i) {
        if (!p.within(stopX(i), stopY(i), 43.5)) continue;
        over = i;
        const auto& par = drawstop(i);
        if (press && p.ctrl()) {
            clearRow(i >= 9);
            par.edit(1.0);
        } else if (press && p.alt())
            par.reset();
        else if (press) {
            down = i;
            oldValue = par.value();
            origin = p.y();
        }
        if (wheel) par.edit(par.value() + (p.shift() ? .01 : .05) * p.wheel());
    }
    if (drag && down >= 0) {
        if (abs(p.y() - origin) > 2.0) moved = true;
        if (moved) {
            drawstop(down).edit(oldValue + (origin - p.y()) * (p.shift() ? .001 : .009));
        }
    }
    for (int i = 0; i < 14; ++i) {
        const double x = meterX(i);
        const double y = meterY(i);
        if (!p.over(x - 6, y - 34, 135, 52)) continue;
        hover = i;
        const auto& par = slider(i);
        if (press && p.alt())
            par.reset();
        else if (press) {
            adjust = i;
            if (p.y() > y - 9 && !p.shift()) par.editNormalized((p.x() - x) / 121.0);
        }
        if (wheel) par.editNormalized(par.normalized() + p.wheel() * (p.shift() ? .002 : .013));
    }
    if (drag && adjust >= 0) {
        const auto& par = slider(adjust);
        par.editNormalized(par.normalized() + (p.dx() - p.dy()) * (p.shift() ? .0007 : .007));
    }
}

void header(Canvas& g) {
    crest(g);
    const Array<const char*, 4> modes = {"Manual", "Split", "Channel 2", "Pedal"};
    text(g, "DIVISION", 232, 16, 10, kFog, TextAlign::Left);
    for (int j = 0; j < 4; ++j)
        tag(g, modes[j], 232 + 81 * j, 28, 79, 31, route.index() == j, kGold);
    text(g, "LAST PEDAL", 569, 16, 10, kFog, TextAlign::Left);
    tag(g, "", 568, 28, 89, 31, false, kViolet);
    arrow(g, 579, 43, -1);
    arrow(g, 646, 43, 1);
    g.monoFont(13);
    g.fillStyle(route.index() == 1 ? kGold : kFog);
    fillNote(g, split.index(), 612.5, 43);
    const double head = manometer.get() > 0 ? manometer.get() : 1.0;
    text(g, "WIND", 685, 16, 10, kFog, TextAlign::Left);
    mono(g, format("%.1f%%", 100.0 * head), 836, 16, 12, kWater, TextAlign::Right);
    const double h = 685 + 151 * clamp((head - .7) / .48, 0.0, 1.0);
    g.fillStyle(kBack);
    g.fillRoundRect(685, 30, 151, 27, 4);
    for (int j = 0; j <= 24; ++j) {
        const double x = 688 + 145.0 * j / 24;
        const double length = imod(j, 5) == 0 ? 16.0 : 8.0;
        rule(g, x, 52, x, 52 - length, j == 15 ? kGold : kFog, 1);
    }
    diamond(g, h, 41, 3.5, 15, kWater);
    text(g, "OUTPUT", 857, 16, 10, kFog, TextAlign::Left);
    const double db = max(outL.get(), outR.get());
    const double current = manometer.get() > 0 ? db : -120.0;
    mono(g, current < -80 ? "—" : format("%.1f dB", current), 1009, 16, 12,
         current >= 0 ? kEmber : kGold, TextAlign::Right);
    for (int i = 0; i < 2; ++i) {
        const double v = i == 0 ? outL.get() : outR.get();
        for (int j = 0; j < 26; ++j) {
            const bool on = manometer.get() > 0 && v >= (j - 25) * 1.8;
            g.fillStyle(!on ? kInset : j >= 24 ? kEmber : j >= 21 ? kGold : kWater);
            g.fillRect(857 + j * 5.9, 33 + i * 12, 4.8, 9);
        }
    }
}

void dials(Canvas& g) {
    text(g, "TEMPERAMENT", 24, 354, 11.5, kFog, TextAlign::Left);
    const Array<const char*, 3> accordName = {"Equal", "Pure fifths", "Meantone"};
    for (int i = 0; i < 3; ++i)
        tag(g, accordName[i], 139 + 91 * i, 340, 89, 28, accord.index() == i, kViolet);
    text(g, "HOME", 430, 354, 11.5, kFog, TextAlign::Left);
    tag(g, "", 482, 340, 99, 28, false, kViolet);
    arrow(g, 493, 354, -1);
    arrow(g, 571, 354, 1);
    const Array<const char*, 12> noteNames = {"C",  "C#", "D",  "Eb", "E",  "F",
                                              "F#", "G",  "Ab", "A",  "Bb", "B"};
    text(g, noteNames[root.index()], 531, 354, 13, accord.index() != 0 ? kViolet : kFog,
         TextAlign::Center);
    const int j = down >= 0 ? down : over;
    const char* hint =
        j >= 0 ? (loaded(j) ? "Click to draw   •   Drag up for level   •   Ctrl to isolate"
                            : "Parked division   •   Select Split to play both rows")
        : hoverNote >= 0 ? "Alt-click a key to place the top of the pedalboard"
        : hover >= 0
            ? "Drag or scroll   •   Shift for fine control   •   Alt to reset"
            : "1–9   Stops      F   Flutes      P   Full      0   Clear      Shift   Pedal";
    text(g, hint, 1008, 354, 11.6, kFog, TextAlign::Right);
    rule(g, 25, 377, 1009, 377, kLine, 1.0);
    const Array<const char*, 14> label = {"Swell",  "Touch", "Speech", "Wind",   "Chiff",
                                          "Action", "Pedal", "Tune",   "Spread", "Trem",
                                          "Speed",  "Width", "Room",   "Output"};
    for (int i = 0; i < 14; ++i) {
        const auto& par = slider(i);
        const double x = meterX(i), y = meterY(i);
        const bool lit = hover == i || adjust == i;
        const bool dim = (i == 6 && route.index() == 0) || (i == 10 && trem <= 0.0);
        const int hue = lit ? kGold : dim ? 0x7e7181 : i < 7 ? kWater : kViolet;
        const double v = x + 121 * par.normalized();
        const double zero = x + 121 * (i == 7 ? .50 : i == 6 ? 2.0 / 3 : i == 13 ? .80 : 0);
        text(g, label[i], x, y - 16, 12.5, dim ? kFog : kParchment, TextAlign::Left);
        mono(g, par.text(), x + 121, y - 16, 11.4, hue, TextAlign::Right);
        rule(g, x, y + 2, x + 121, y + 2, kLine, 3.5);
        rule(g, zero, y + 2, v, y + 2, hue, 2.5);
        if (zero > x) rule(g, zero, y - 3, zero, y + 7, kFog, .8);
        diamond(g, v, y + 2, lit ? 6.3 : 5.1, lit ? 10 : 7.6, hue);
        diamond(g, v, y + 2, 1.5, 3.1, kPage);
    }
}

void manualKeys(Canvas& g) {
    placeKeys();
    g.fillStyle(kBack);
    g.fillRoundRect(15, 489, 1002, 123, 6);
    const double y = keyboard.top;
    const Array<int, 2> tint = {kGold, kWater};
    for (int phase = 0; phase < 2; ++phase) {
        const bool sharp = phase == 1;
        for (int i = 0; i < 61; ++i) {
            if (keyboard.black[i] != sharp) continue;
            const double x = keyboard.left[i], end = keyboard.right[i], w = end - x;
            const double h = sharp ? keyboard.blackLength : keyboard.bottom - y;
            const int midi = i + 36;
            const bool foot = route.index() == 3 || (route.index() == 1 && midi <= split.index());
            int which = foot ? 1 : 0;
            double power = heldKey == i ? 1.0 : 0.0;
            for (int j = 0; j < kNotes; ++j) {
                if ((lights[j] & 127) == midi && lift[j] > power) {
                    power = lift[j];
                    which = lights[j] >= 128 ? 1 : 0;
                }
            }
            if (!sharp) {
                g.fillStyle(foot ? 0x3c796d : 0x884d38);
                g.fillRect(x, 496, w, 7);
            }
            g.linearGradient(x, y, x, y + h, sharp ? 0x1a1620 : 0x494153,
                             sharp ? 0x302735 : 0x443f4c);
            g.fillRoundRect(x + .6, y, w - 1.2, h, 2);
            if (!sharp) {
                g.linearGradient(x, y, x, y + 32, 0x4b4253, 0x706571);
                g.fillRoundRect(x + .6, y, w - 1.2, h - 5, 2);
            } else {
                g.fillStyle(0x14111a);
                g.fillRoundRect(x + 2, y, w - 4, h - 5, 1.8);
                rule(g, x + 3, y + h - 7, end - 3, y + h - 7, kLine, .8);
            }
            if (power > .002 || hoverNote == i) {
                g.globalAlpha(.10 + .77 * power);
                g.fillStyle(tint[which]);
                g.fillRoundRect(x + .4, y, w - .8, h - 1, 2);
                g.globalAlpha(1.0);
                g.fillStyle(tint[which]);
                g.fillCircle(x + w * .5, 499, 3);
            }
            if (imod(midi, 12) == 0)
                mono(g, format("C%d", idiv(midi, 12) - 1), x + w * .5, 588, 10.5,
                     power > .31 ? kBack : kParchment, TextAlign::Center);
        }
    }
    if (route.index() == 1 && split.index() >= 36) {
        const int i = split.index() - 36;
        diamond(g, keyboard.right[i], 498.5, 5.2, 9.0, kParchment);
    }
}

void draw(Canvas& g) {
    g.fillStyle(kPage);
    g.fillRect(0, 0, kWidth, kHeight);
    header(g);
    screen(g);
    for (int i = 0; i < 2; ++i) {
        const double y = i == 0 ? kManualY : kPedalY;
        const bool on = loaded(i == 0 ? 0 : 9);
        const int hue = i == 0 ? kGold : kWater;
        text(g, i == 0 ? "MANUAL" : "PEDAL", 69, y - 33, 13, on ? hue : kFog, TextAlign::Center);
        tag(g, "Flutes", 25, y - 13, 88, 26, false, hue);
        tag(g, "Full", 25, y + 17, 88, 26, false, hue);
        if (on) diamond(g, 69, y - 49, 4, 5, hue);
    }
    for (int i = 0; i < kStops; ++i)
        porcelain(g, i, drawstop(i).value(), over == i || down == i, loaded(i));
    dials(g);
    manualKeys(g);
}

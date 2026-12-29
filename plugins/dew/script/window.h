// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int pointing = -1, slider = -1, plucking = -1, overStop = -1, overSlide = -1;
double holdY = 0.0;
bool setting = false;

void editor(Editor& view) {
    view.size(966, 580);
    view.keyInput();
}

const Param& ribbon(int i) const {
    if (i == 0) return position;
    if (i == 1) return color;
    if (i == 2) return nail;
    if (i == 3) return duration;
    if (i == 4) return intonation;
    if (i == 5) return body;
    if (i == 6) return sympathy;
    if (i == 7) return width;
    if (i == 8) return distance;
    return output;
}

int hoverString(double x, double y) const {
    const int i = roundToInt((x - column(0)) / kSpacing);
    if (i >= 0 && i < kStrings && y >= neck(x) - 7 && y < bridge(x) + 13) return i;
    return -1;
}
double velocity(int i, double y) const {
    const double x = column(i);
    return .21 + .79 * clamp((y - neck(x)) / (bridge(x) - neck(x)), 0.0, 1.0);
}

void pluck(int i, double y) {
    if (i == plucking || i < 0) return;
    // Interpolate position between pointer events so a fast glissando
    // still catches the intervening strings.
    const int first = plucking;
    const int step = i > first ? 1 : -1;
    const int count = first == -1 ? 1 : abs(i - first);
    for (int k = 1; k <= count; ++k) {
        if (plucking >= 0) playNote(whiteKey(plucking + 16), 0.0, false);
        plucking = first < 0 ? i : first + k * step;
        const double height = lerp(holdY, y, 1.0 * k / count);
        playNote(whiteKey(plucking + 16), velocity(plucking, height), true);
    }
    holdY = y;
}

void setPedal(int i, int notch) {
    if (!pedals.on()) pedals.edit(1.0);
    lever(i).edit(clamp(notch, 0, 2));
}

void pointer(const Pointer& p) {
    const bool down = p.action() == PointerAction::Press;
    const bool wheel = p.action() == PointerAction::Wheel;
    const bool drag = p.action() == PointerAction::Drag;
    if (p.action() == PointerAction::Key) {
        if (p.key("p")) pedals.edit(pedals.on() ? 0 : 1);
        if (p.key("h")) harmonic.edit(harmonic.on() ? 0 : 1);
        if (p.key("r")) damping.edit(imod(damping.index() + 1, 3));
        if (p.key("0"))
            for (int i = 0; i < 7; ++i) lever(i).reset();
        if (p.digit() >= 1 && p.digit() <= 7) {
            const int i = p.digit() - 1;
            setPedal(i, p.alt() ? 1 : imod(lever(i).index() + (p.shift() ? 2 : 1), 3));
        }
        return;
    }
    pointing = -1;
    overStop = -1;
    overSlide = -1;
    if (p.action() == PointerAction::Leave || p.action() == PointerAction::Blur) return;
    if (p.action() == PointerAction::Release || down) {
        plucking = -1;
        slider = -1;
        setting = false;
    }
    pointing = hoverString(p.x(), p.y());
    if (down && pointing >= 0) pluck(pointing, p.y());
    if (drag && plucking >= 0) {
        pointing = clamp(roundToInt((p.x() - column(0)) / kSpacing), 0, kStrings - 1);
        pluck(pointing, p.y());
    }
    if (down && p.over(25, 454, 131, 33)) pedals.edit(pedals.on() ? 0 : 1);
    if (down && p.over(25, 498, 131, 31))
        for (int i = 0; i < 7; ++i) lever(i).reset();
    if (down && p.over(261, 19, 111, 32)) harmonic.edit(harmonic.on() ? 0 : 1);
    if (down && p.over(397, 19, 255, 32)) damping.edit(clamp(floorToInt((p.x() - 397) / 85), 0, 2));

    for (int i = 0; i < 7; ++i) {
        if (!p.over(stopX(i) - 26, 441, 52, 106)) continue;
        overStop = i;
        if (down) setting = true;
        if (setting && (down || drag)) {
            const int target = roundToInt((p.y() - 475) / 25);
            setPedal(i, p.alt() || p.y() < 462 ? 1 : target);
        }
        if (wheel) setPedal(i, lever(i).index() + (p.wheel() > 0 ? -1 : 1));
    }
    for (int i = 0; i < 10; ++i) {
        if (!p.over(695, slideY(i) - 24, 256, 43)) continue;
        overSlide = i;
        const auto& par = ribbon(i);
        if (wheel) par.editNormalized(par.normalized() + (p.shift() ? .002 : .012) * p.wheel());
        if (down && p.alt())
            par.reset();
        else if (down) {
            slider = i;
            if (p.y() >= slideY(i) - 3 && !p.shift()) par.editNormalized((p.x() - 706) / 233);
        }
    }
    if (drag && slider >= 0) {
        const auto& par = ribbon(slider);
        par.editNormalized(par.normalized() + (p.dx() - p.dy()) * (p.shift() ? .10 : 1.0) / 233);
    }
    if (pointing >= 0 && plucking < 0) holdY = p.y();
}

void drawHand(Canvas& pen) {
    type(pen, "HAND", 706, 18, 10.5, kBrass, TextAlign::Left);
    line(pen, 751, 18, 940, 18, 0x3a564c, 1);
    type(pen, "STRINGS", 706, 185, 10.5, kBrass, TextAlign::Left);
    line(pen, 764, 185, 940, 185, 0x3a564c, 1);
    type(pen, "SOUNDBOARD", 706, 307, 10.5, kBrass, TextAlign::Left);
    line(pen, 794, 307, 940, 307, 0x3a564c, 1);
    line(pen, 706, 505, 940, 505, 0x3a564c, 1);
    for (int i = 0; i < 10; ++i) {
        const auto& par = ribbon(i);
        const bool lit = overSlide == i || slider == i;
        const int shade = lit ? 0xffc17e : kMoss;
        const double y = slideY(i);
        const double x = 706 + 233 * par.normalized();
        type(pen, par.name(), 706, y - 12, 13, lit ? shade : kInk, TextAlign::Left);
        dialText(pen, par.text(), 939, y - 12, 13, shade, TextAlign::Right);
        line(pen, 706, y + 7, 939, y + 7, 0x48685d, 2);
        const double origin = 706 + 233 * (i == 1 ? .5 : i == 9 ? .8 : 0.0);
        if (i == 1 || i == 9) line(pen, origin, y + 2, origin, y + 12, 0x7b998c, 1);
        line(pen, origin, y + 7, x, y + 7, shade, 2);
        pen.fillStyle(shade);
        pen.fillCircle(x, y + 7, lit ? 6.2 : 5.1);
        pen.fillStyle(kPine);
        pen.fillCircle(x, y + 7, 1.8);
    }
}

void pedalChart(Canvas& pen) {
    const Array<const char*, 7> names = {"D", "C", "B", "E", "F", "G", "A"};
    switchFace(pen, pedals.on() ? "Pedals on" : "Pedals off", 25, 456, 131, pedals.on());
    switchFace(pen, "All natural", 25, 498, 131, false);
    const int label = pedals.on() ? kBrass : kPale;
    type(pen, "b", 177, 475, 14, label, TextAlign::Center);
    type(pen, "–", 177, 500, 15, label, TextAlign::Center);
    type(pen, "#", 177, 525, 14, label, TextAlign::Center);
    line(pen, 193, 500, 649, 500, 0x3b5750, 1.0);
    line(pen, 386, 444, 386, 538, 0x527066, 1.0);
    for (int i = 0; i < 7; ++i) {
        const double x = stopX(i);
        const int shade = overStop == i ? kIvory : label;
        type(pen, names[i], x, 449, 15, shade, TextAlign::Center);
        line(pen, x, 475, x, 525, 0x6d9486, 1.0);
        for (int j = 0; j < 3; ++j) {
            const double y = 475 + 25 * j;
            if (lever(i).index() == j) {
                pen.fillStyle(shade);
                pen.fillRoundRect(x - 18, y - 5, 36, 10, 5);
                pen.fillStyle(kPine);
                pen.fillCircle(x, y, 2.1);
            } else {
                pen.fillStyle(0x81aa9c);
                pen.fillCircle(x, y, 2.4);
            }
        }
    }
}

void harp(Canvas& pen) {
    pen.lineCap(LineCap::Round);
    for (int i = 0; i < kStrings; ++i) {
        const double x = column(i);
        const double y = neck(x), end = bridge(x);
        const int key = whiteKey(i + 16);
        const int pedal = pedalOf(key);
        const bool lit = pointing == i;
        const int shade = pedal == 1 ? 0xf4886b : pedal == 4 ? 0x70bce8 : 0xe5ddbd;
        double voiceLevel = 0.0;
        for (int j = 0; j < kVoices; ++j) {
            if (liveKeys[j] == key) voiceLevel = max(voiceLevel, levels[j]);
        }
        const double intensity = clamp(sqrt(voiceLevel * 5.4), 0.0, 1.0);
        const double weight = (pedal == 1 || pedal == 4 ? 1.58 : .90) + .30 * (1.0 - i / 43.0);
        pen.globalAlpha(lit ? 1.0 : .72);
        line(pen, x, y, x, end, lit ? kIvory : shade, weight + (lit ? .95 : 0.0));
        pen.globalAlpha(1.0);
        if (lit || intensity > .002) {
            const double location = lit ? velocity(i, holdY) : .21 + .79 * (1.0 - position);
            const double at = lerp(y, end, (location - .21) / .79);
            pen.globalAlpha(.28 * intensity + (lit ? .12 : 0.0));
            const double w = max(3.0, 8.0 * intensity);
            pen.fillStyle(kIvory);
            pen.fillEllipse(x, (y + end) * .5, w, (end - y) * .5);
            pen.globalAlpha(1.0);
            drop(pen, x, at, (lit ? 5.0 : 3.6) + 2.6 * intensity, lit ? kIvory : kBrass);
        }
        pen.fillStyle(shade);
        pen.fillCircle(x, y, 2.3);
        pen.fillCircle(x, end, 1.7);
        if (pedal == 1)
            dialText(pen, format("C%d", idiv(key, 12) - 1), x, end + 22, 11.0, shade,
                     TextAlign::Center);
        if (pedals.on() && offset(key) != 0)
            type(pen, offset(key) > 0 ? "#" : "b", x, y - 18, 11, shade, TextAlign::Center);
    }
}

void draw(Canvas& pen) {
    pen.linearGradient(678, 0, 966, 580, 0x19332e, 0x10221f);
    pen.fillRect(678, 0, 288, 580);
    line(pen, 679, 0, 679, 580, 0x35564d, 1);
    pen.fillStyle(0x102d2b);
    pen.fillRect(0, 0, 678, 580);
    pen.save();
    pen.clip(0, 0, 678, 424);
    mountains(pen);
    harp(pen);
    pen.restore();

    drop(pen, 39, 41, 13, kBrass);
    pen.align(TextAlign::Left, TextBaseline::Middle);
    pen.serifFont(43);
    pen.fillStyle(kIvory);
    pen.fillText("Dew", 62, 36);
    type(pen, "CONCERT", 171, 28, 10, kPale, TextAlign::Left);
    type(pen, "HARP", 171, 42, 10, kPale, TextAlign::Left);
    switchFace(pen, "Harmonics", 261, 20, 111, harmonic.on());
    const Array<const char*, 3> ends = {"Let ring", "Finger", "Palm"};
    for (int i = 0; i < 3; ++i)
        switchFace(pen, ends[i], 397 + i * 85, 20, 82, damping.index() == i);

    if (pointing >= 0) {
        const int key = whiteKey(pointing + 16);
        const int midi = key + offset(key) + (harmonic.on() ? 12 : 0);
        const Array<const char*, 12> name = {"C",  "C#", "D",  "D#", "E",  "F",
                                             "F#", "G",  "G#", "A",  "A#", "B"};
        type(pen, name[imod(midi, 12)], 430, 386, 19, kBrass, TextAlign::Right);
        dialText(pen, format("%d", idiv(midi, 12) - 1), 432, 386, 19, kBrass, TextAlign::Left);
        dialText(pen, format("%.1f Hz", mtof(midi)), 553, 386, 13, kIvory, TextAlign::Right);
        dialText(pen, format("vel %d", roundToInt(127 * velocity(pointing, holdY))), 648, 386, 13,
                 kPale, TextAlign::Right);
    } else {
        pen.serifItalicFont(15.5);
        pen.align(TextAlign::Right, TextBaseline::Middle);
        pen.fillStyle(kIvory);
        pen.fillText("Sweep across the strings. Pluck lower to play louder.", 648, 396);
    }
    line(pen, 0, 424, 678, 424, 0x56776b, 1);
    pedalChart(pen);
    drawHand(pen);
    const char* hint =
        overStop >= 0
            ? "Click or sweep to set pedals     •     Alt returns to natural     •     0 resets all"
        : overSlide >= 0
            ? "Drag or scroll     •     Shift for fine adjustment     •     Alt to reset"
            : "P   Pedals      1 – 7   Cycle      Shift   Reverse      0   Natural       H   "
              "Harmonics       R   Release";
    type(pen, hint, 25, 559, 11.5, kPale, TextAlign::Left);
}

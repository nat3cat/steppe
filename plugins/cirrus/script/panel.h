// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

bool over(double x, double y, double w, double h) const {
    return hovering && mouseX >= x && mouseX < x + w && mouseY >= y && mouseY < y + h;
}

void brand(Canvas& g) const {
    // Long, wind-sheared strokes form the C of the word mark.
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 5; ++i) {
        const double y = 20.5 + i * 4;
        g.setStroke(i < 3 ? kAqua : 0x83bbd7, 1.8);
        g.beginPath();
        g.moveTo(22 + i * 1.6, y);
        g.bezierCurveTo(30, y - 15.0 + i * 3.4, 43, 12.0 + i * 5.7, 51.0 - i * 1.8, 15 + i * 6);
        g.stroke();
    }
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kInk);
    g.serifItalicFont(29);
    g.fillText("Cirrus", 61, 26.5);
    caption(g, "EQ", 154, 28, 10.5, kAqua, TextAlign::Left);
}

void button(Canvas& g, double x, double y, double w, double h, const char* name, bool on,
            int color) const {
    const bool hot = !help && !menu && over(x, y, w, h);
    g.fillStyle(on ? color : hot ? 0x2c414f : 0x202f3c);
    g.fillRoundRect(x, y, w, h, 5.0);
    caption(g, name, x + 0.5 * w, y + 0.5 * h, 11.5,
            on    ? kBlack
            : hot ? kInk
                  : 0xb4c3ce,
            TextAlign::Center);
}

void numeric(Canvas& g, int i, int f, int color) const {
    const bool on = available(i, f);
    const auto& param = control(max(i, 0), f);
    const double x = fieldX(f), y = fieldY(f), w = fieldW(f), h = fieldH(f);
    const bool big = f <= kWidthQ, top = f >= kAmount;
    const bool editing = entry.field == f;
    const bool hot = !menu && !help && over(x, y, w, h);
    const double cx = x + w * 0.5;
    const double center = y + (top ? 32.0 : big ? 46.0 : 34.0);
    const double size = top ? 14.0 : big ? 21.0 : 16.0;
    const int light = top ? kAqua : color;
    const Array<const char*, 9> names = {"FREQUENCY", "GAIN",    "Q",      "RANGE", "THRESHOLD",
                                         "ATTACK",    "RELEASE", "AMOUNT", "OUTPUT"};
    if (editing || (hot && on) || field == f) {
        g.fillStyle(editing ? 0x253e4a : 0x1c2c39);
        g.fillRoundRect(x + 1.0, y + 1.0, w - 2.0, h - 2.0, 5);
    }
    const bool slope = f == kGain && i >= 0 && isEdge(bands[i].shape.index());
    g.globalAlpha(on || slope ? 1.0 : 0.36);
    caption(g, slope ? "SLOPE" : names[f - 1], cx,
            y + (top   ? 13.0
                 : big ? 17.0
                       : 12.0),
            10, editing || hot ? light : kSoft, TextAlign::Center);
    if (!on && !slope) {
        digits(g, "—", cx, center, size, kSoft, TextAlign::Center);
        g.globalAlpha(1.0);
        return;
    }
    if (editing && !entry.empty())
        entry.draw(g, cx, center, entry.length > 6 ? size * 0.75 : size, light);
    else {
        double value = bounded(max(0, i), f);
        if (slope) {
            digits(g, format("%d", 6 * poles(bands[i].slope.index())), cx, center, size, kInk,
                   TextAlign::Center);
        } else {
            const char* text = f == kFrequency                 ? format("%.1f", value)
                               : f == kWidthQ                  ? format("%.2f", value)
                               : f == kAmount                  ? format("%.0f %%", value * 100)
                               : f == kOutput                  ? format("%+.1f dB", value)
                               : f == kAttack || f == kRelease ? format("%.1f", value)
                                                               : format("%+.1f", value);
            digits(g, text, cx, center, size, editing ? light : kInk, TextAlign::Center);
        }
        if (editing)
            line(g, x + 12, center + size * 0.8, x + w - 12, center + size * 0.8, 1.1, light);
    }
    if (!top) {
        const double bottom = y + h - 10;
        const double start = x + 12, end = x + w - 12;
        double amountNow = slope ? bands[i].slope.index() / 7.0 : param.normalized();
        if (f == kFrequency) amountNow = log2(bounded(i, f) / 10.0) / log2(ceiling() / 10.0);
        if (f == kWidthQ)
            amountNow = log2(bounded(i, f) / 0.12) / log2(qLimit(bands[i].shape.index()) / 0.12);
        const double thumb = lerp(start, end, amountNow);
        const double base = (f == kGain && !slope) || f == kRange ? cx : start;
        line(g, start, bottom, end, bottom, 2.5, 0x30404c);
        line(g, base, bottom, thumb, bottom, 2.5, light);
        g.fillStyle(light);
        g.fillCircle(thumb, bottom, 3.25);
        if (big) {
            if (f == kFrequency) {
                digits(g, "Hz", cx - 6, y + 68, 11, kSoft, TextAlign::Right);
                g.textAlign(TextAlign::Left);
                fillNote(g, roundToInt(ftom(bounded(i, f))), cx + 4, y + 68);
            } else if (f == kGain)
                digits(g, slope ? "dB / oct" : "dB", cx, y + 68, 11, kSoft, TextAlign::Center);
            else {
                const bool bell = bands[i].shape.index() == kBell;
                const double width =
                    2.0 * log2(hypot(1.0, 0.5 / param.value()) + 0.5 / param.value());
                digits(g, bell ? format("%.2f oct", width) : "resonance", cx, y + 68, 11, kSoft,
                       TextAlign::Center);
            }
        } else {
            digits(g, f < kAttack ? "dB" : "ms", cx, y + 49.0, 10.0, kSoft, TextAlign::Center);
        }
    }
    g.globalAlpha(1);
}

void header(Canvas& g) const {
    g.fillStyle(kPanel);
    g.fillRect(0, 0, kWidth, 57);
    line(g, 0, 56.5, kWidth, 56.5, 1.0, kBorder);
    brand(g);
    const int m = monitor.index();
    button(g, 213, 13, 69, 30, "EQ", m == 0 && solo.index() == 0, kLemon);
    button(g, 284, 13, 69, 30, "Delta", m == 2 && solo.index() == 0, kAqua);
    button(g, 355, 13, 71, 30, "Bypass", m == 1, kRose);
    button(g, 439, 13, 80, 30, match.on() ? format("%+.1f dB", correction.value()) : "Match",
           match.on(), kAqua);
    numeric(g, 0, kAmount, kAqua);
    numeric(g, 0, kOutput, kAqua);
    line(g, 727, 11, 727, 45, 1.0, kBorder);
    const Array<const char*, 4> labels = {"Output", "Input", "Ext key", "Off"};
    const int tap = source.index();
    const int light = tap == 3 ? kFaint : tap == 2 && !externalPresent.get() ? kRose : kInk;
    // The spectrum and its controls share one swatch.
    g.setStroke(light, 1.5);
    g.beginPath();
    g.moveTo(744, 34);
    g.lineTo(749, 32);
    g.lineTo(753, 21);
    g.lineTo(757, 30);
    g.lineTo(762, 27);
    g.lineTo(767, 34);
    g.stroke();
    caption(g, labels[tap], 779, 28, 12.0, light, TextAlign::Left);
    g.setStroke(kSoft, 1.4);
    g.beginPath();
    g.moveTo(827, 26);
    g.lineTo(831, 30);
    g.lineTo(835, 26);
    g.stroke();
    g.fillStyle(pin ? kAqua : over(849, 7, 43, 43) ? 0x354454 : 0x202f3c);
    g.fillRoundRect(851, 13, 36, 30, 5);
    for (int j = 0; j < 2; ++j)
        line(g, 866.0 + 6 * j, 22, 866.0 + 6 * j, 34, 2.5, pin ? kBlack : kSoft);
    button(g, 899, 13, 96, 30, format("±%.0f dB", span()), false, kAqua);
    button(g, 1009, 13, 34, 30, "?", help, kAqua);
}
void bank(Canvas& g, int active) const {
    g.fillStyle(0x111c27);
    g.fillRect(0, 438, kWidth, 43);
    line(g, 0, 438, kWidth, 438, 1, kBorder);
    line(g, 0, 481, kWidth, 481, 1, kBorder);
    caption(g, "+", 27, 459, 21, freeSlot() < 0 ? kFaint : kAqua, TextAlign::Center);
    for (int i = 0; i < kBands; ++i) {
        const double x = 63.0 + i * 34;
        const bool used = bands[i].enabled.on();
        const bool lit = used && (i == active || selected[i]);
        const bool hot = hovering && bankAt(mouseX, mouseY) == i;
        const int color = !used || bands[i].bypass.on() ? kFaint : hue(i);
        if (lit || hot) {
            g.fillStyle(lit ? color : kBorder);
            g.fillRoundRect(x - 14, 446.5, 28, 25, 5);
        } else if (used) {
            line(g, x - 5, 472, x + 5, 472, 1.7, color);
        }
        digits(g, format("%02d", i + 1), x, 459, 12, lit ? kBlack : color, TextAlign::Center);
    }
    if (solo.index() > 0)
        caption(g, format("LISTEN   %02d", solo.index()), 682, 459, 11.0, kLemon,
                TextAlign::Center);
    else if (plot.split) {
        line(g, 617, 459, 632, 459, 2, kLemon);
        line(g, 690, 459, 705, 459, 2, 0x88adff);
        caption(g, plot.ms ? "Mid" : "Left", 641, 459, 11.5, kSoft, TextAlign::Left);
        caption(g, plot.ms ? "Side" : "Right", 715, 459, 11.5, kSoft, TextAlign::Left);
    } else {
        line(g, 635, 459, 655, 459, 2, kLemon);
        caption(g, "Stereo", 663, 459, 11.5, kSoft, TextAlign::Left);
    }
    line(g, 770, 448, 770, 470, 1, kBorder);
    digits(g, format("Tilt  %+.1f dB/oct", tilt), 849, 459, 11.5, kSoft, TextAlign::Center);
    caption(g, "Full range", 990, 459, 11.5,
            loHz() > 10.001 || hiHz() < min(24000.0, sr() * 0.5) - 0.1 ? kAqua : kFaint,
            TextAlign::Center);
}

void shapeGlyph(Canvas& g, int type, double x, double y, int ink) const {
    g.setStroke(ink, 1.65);
    g.beginPath();
    for (int j = 0; j <= 32; ++j) {
        const double u = (j - 16.0) / 16.0;
        const double ridge = exp(-7.0 * u * u);
        double v = ridge * 1.4 - 0.6;
        if (type == kLowShelf || type == kHighShelf || type == kTilt)
            v = (type == kLowShelf ? -1 : 1) * tanh((type == kTilt ? 1.5 : 4.0) * u) * 0.85;
        if (type == kLowCut || type == kHighCut)
            v = 0.55 - 1.5 * pow(max(0.0, (type == kLowCut ? -u : u) + 0.02), 2.0);
        if (type == kNotch) v = 0.6 - 1.55 * ridge * ridge * ridge;
        if (type == kPass) v = 0.7 - 1.5 * u * u;
        if (type == kPhase) v = sin(u * pi);
        if (j == 0)
            g.moveTo(x + j, y - 8.0 * v);
        else
            g.lineTo(x + j, y - 8.0 * v);
    }
    g.stroke();
}
void shapeName(Canvas& g, int type, double x, double y, int color) const {
    const Array<const char*, 9> names = {"Bell",  "Low shelf", "High shelf",
                                         "Tilt",  "Low cut",   "High cut",
                                         "Notch", "Band pass", "All pass"};
    caption(g, names[type], x, y, 13, color, TextAlign::Left);
}
void inspector(Canvas& g, int i) const {
    g.fillStyle(kPanel);
    g.fillRect(0, 482, kWidth, 126);
    if (i < 0) {
        caption(g, "Click the spectrum to place a band", 25, 507, 14, kInk, TextAlign::Left);
        caption(g, "OR START WITH A SHAPE", 1031, 507, 10, kSoft, TextAlign::Right);
        const Array<int, 6> types = {kLowCut, kLowShelf, kBell, kNotch, kHighShelf, kHighCut};
        for (int j = 0; j < 6; ++j) {
            const double x = 22.0 + 169.33 * j;
            g.fillStyle(over(x, 526, 164, 60) ? 0x2e4550 : 0x1d2b37);
            g.fillRoundRect(x, 526, 163, 60, 6);
            shapeGlyph(g, types[j], x + 18, 556, kAqua);
            shapeName(g, types[j], x + 65, 556, kInk);
        }
        return;
    }
    const auto& b = bands[i];
    const int type = b.shape.index();
    const int color = hue(i);
    g.fillStyle(color);
    g.fillRoundRect(0, 493, 4, 102, 2);
    button(g, 16, 491, 82, 26, b.bypass.on() ? "Muted" : format("Band  %02d", i + 1),
           !b.bypass.on(), color);
    button(g, 103, 491, 57, 26, "Solo", solo.index() == i + 1, kLemon);
    button(g, 165, 491, 32, 26, "×", false, color);
    g.fillStyle(over(16, 522, 182, 38) ? 0x304452 : 0x1e303e);
    g.fillRoundRect(16, 523, 181, 37, 5);
    shapeGlyph(g, type, 27, 541, color);
    shapeName(g, type, 72, 541, kInk);
    line(g, 174, 539, 178, 543, 1.4, kSoft);
    line(g, 178, 543, 182, 539, 1.4, kSoft);
    const Array<const char*, 5> route = {"ST", "M", "S", "L", "R"};
    for (int k = 0; k < 5; ++k)
        button(g, 16.0 + 36 * k, 567, 34, 28, route[k], b.channel.index() == k, color);
    for (int f = 1; f <= 7; ++f) numeric(g, i, f, color);
    line(g, 602, 495, 602, 594, 1, kBorder);
    const bool can = hasGain(type);
    const bool on = can && b.dynamic.on();
    const bool ext = b.key.index() == 1;
    g.fillStyle(on ? color : 0x344453);
    g.fillRoundRect(622, 497, 31, 16, 8);
    g.fillStyle(on ? kBlack : kSoft);
    g.fillCircle(on ? 645 : 630, 505, 5.2);
    caption(g, "Dynamics", 664, 505, 13.0, can ? kInk : kFaint, TextAlign::Left);
    if (on) {
        const double x = 756, w = 101;
        const double level = detectorLevel[i];
        line(g, x, 505, x + w, 505, 4, 0x344453);
        line(g, x, 505, x + w * clamp(1.0 + level / 90.0, 0.0, 1.0), 505, 4, color);
        const double threshold = x + w * (1.0 + b.threshold / 90.0);
        line(g, threshold, 499, threshold, 511, 1.7, kInk);
        digits(g, format("%+.1f", movement[i].value()), 891, 505, 11.5, color, TextAlign::Center);
        button(g, 927, 491, 110, 28, ext ? externalPresent.get() ? "External" : "No key" : "Input",
               ext, externalPresent.get() ? color : kRose);
    } else {
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(kFaint);
        g.font(11.5);
        g.fillText(can ? "Add a cut or boost that follows the band"
                       : "Available on bells, shelves and tilts",
                   1030, 505);
    }
}

void footer(Canvas& g, int i) const {
    g.fillStyle(kBlack);
    g.fillRect(0, 608, kWidth, 32);
    g.font(11.5);
    g.fillStyle(kSoft);
    g.align(TextAlign::Left, TextBaseline::Middle);
    const char* text =
        "Drag to shape     •     Wheel on a node changes width     •     Shift for precision     • "
        "    Ctrl + drag to select";
    if (entry.field)
        text =
            "Type a value     •     K for kilohertz     •     Enter applies     •     Tab moves on "
            "    •     Esc cancels";
    else if (menu)
        text = "Choose a filter for the selected bands     •     Esc cancels";
    else if (over(213, 10, 213, 36))
        text =
            "Delta plays only the EQ change, before trim     •     Bypass always returns the dry "
            "input";
    else if (over(439, 10, 80, 36))
        text =
            "Match the output power to the input, within 12 dB     •     Manual trim comes after "
            "matching";
    else if (over(735, 7, 111, 43))
        text =
            "Cycle the white trace through output, input, external key and off     •     Shift "
            "goes back";
    else if (over(849, 7, 43, 43))
        text = "Freeze the analyzer while editing     •     Press P to resume";
    else if (over(897, 7, 102, 43))
        text = "Cycle the gain scale     •     Ctrl + wheel on the graph also changes it";
    else if (over(771, 442, 155, 35))
        text = "Analyzer slope about 1 kHz     •     Click to choose 0, 3 or 4.5 dB per octave";
    else if (over(14, 489, 86, 30) && i >= 0)
        text = "Bypass the selected bands without removing them     •     B or Alt + click a node";
    else if (over(922, 487, 123, 36) && i >= 0)
        text = "Choose the input or an external sidechain     •     A missing key is silent";
    else if (i >= 0 && (thresholdBar || over(748, 487, 117, 36)) && bands[i].dynamic.on())
        text =
            "Drag on the detector meter to set the threshold     •     The white tick is the start "
            "of the knee";
    else if (reach || (hovering && rangeAt(mouseX, mouseY) >= 0))
        text =
            "Drag the handle to set the dynamic range     •     Above the band boosts, below it "
            "cuts";
    else if (i >= 0 && over(210, 487, 830, 110))
        text =
            "Click a value to type     •     Drag or scroll to adjust     •     Double-click to "
            "reset";
    else if (dragBand < 0 && nearest(mouseX, mouseY) < 0 && peakAtPointer() > 0.0)
        text = format(
            "A places a bell at %.1f Hz     •     Shift + A moves the active band there     •     "
            "P freezes the trace",
            peakAtPointer());
    else if (i < 0)
        text =
            "Click and drag for a bell     •     Alt adds a shelf     •     Alt + Shift adds a cut "
            "    •     Wheel zooms at the pointer";
    else if (dragBand >= 0)
        text =
            "Alt locks the dominant axis     •     Shift moves in small steps     •     Wheel to "
            "adjust width after releasing";
    g.fillText(text, 20, 623.5);
    caption(g, "H    Shortcuts", 1036, 623.5, 11.0, kAqua, TextAlign::Right);
}
void popups(Canvas& g, int active) const {
    if (menu && active >= 0) {
        g.fillStyle(0x070e16);
        g.fillRoundRect(13, 220, 198, 296, 8);
        g.fillStyle(0x20303d);
        g.fillRoundRect(15, 222, 192, 288, 7);
        for (int j = 0; j < 9; ++j) {
            const double y = 238.0 + j * 32;
            if (menuAt(mouseX, mouseY) == j) {
                g.fillStyle(0x334856);
                g.fillRoundRect(19, y - 14, 184, 28, 4);
            }
            const bool on = bands[active].shape.index() == j;
            shapeGlyph(g, j, 29, y, on ? hue(active) : kSoft);
            shapeName(g, j, 76, y, on ? hue(active) : kInk);
        }
    }
    if (!help) return;
    g.globalAlpha(0.68);
    g.fillStyle(0x03080d);
    g.fillRect(0, 57, kWidth, kHeight - 57);
    g.globalAlpha(1.0);
    g.fillStyle(0x172530);
    g.fillRoundRect(143, 101, 774, 450, 16);
    g.setStroke(0x364d59, 1);
    g.strokeRoundRect(143, 101, 774, 450, 16);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kInk);
    g.serifItalicFont(26);
    g.fillText("Working on the curve", 174, 139);
    caption(g, "ESC   /   CLOSE", 881, 139, 11.5, kSoft, TextAlign::Right);
    line(g, 175, 166, 881, 166, 1, 0x334654);
    const Array<const char*, 20> keys = {
        "Click + drag", "Alt + click",  "Alt + Shift",    "Ctrl + drag",  "Shift + drag",
        "Alt + drag",   "Wheel",        "Wheel on graph", "Ctrl + wheel", "A    Shift + A",
        "Tab",          "Left / Right", "Up / Down",      "Alt + arrows", "F    G    Q",
        "B    S    D",  "Ctrl + D",     "Delete",         "Home    P",    "N    Ctrl + A"};
    const Array<const char*, 20> tasks = {"Create or move a band",
                                          "Add shelf or bypass node",
                                          "Add a cut",
                                          "Select a box of bands",
                                          "Fine motion",
                                          "Lock to one axis",
                                          "Q or cut slope on a node",
                                          "Zoom around the pointer",
                                          "Change gain scale",
                                          "Add or move to a peak",
                                          "Next band by frequency",
                                          "Semitones, Shift for cents",
                                          "Gain, Shift for 0.1 dB",
                                          "Up or down changes Q",
                                          "Type frequency, gain or Q",
                                          "Bypass, solo or dynamics",
                                          "Duplicate the active band",
                                          "Remove selected bands",
                                          "Full range or freeze trace",
                                          "New band or select all"};
    for (int j = 0; j < 20; ++j) {
        const double x = j < 10 ? 175.0 : 546.0;
        const double y = 192.0 + 32.0 * imod(j, 10);
        digits(g, keys[j], x, y, 12, kAqua, TextAlign::Left);
        g.fillStyle(kInk);
        g.font(13.5);
        g.fillText(tasks[j], x + 134, y);
    }
    digits(g, "Hold Cmd on Mac for Ctrl.  Esc returns from solo or bypass.", 175, 522, 12, kSoft,
           TextAlign::Left);
}
void draw(Canvas& g) {
    const int i = current();
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    header(g);
    graph(g, i);
    bank(g, i);
    inspector(g, i);
    footer(g, i);
    popups(g, i);
}

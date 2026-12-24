// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Hardware drawn from the side. The same pieces sit on the selection
// buttons and on the working length between the two brass pins.
void piece(Canvas& g, int which, double x, double y, double size, double pressure, double riseBy) {
    g.save();
    g.translate(x, y);
    g.scale(size, size);
    if (which == 0) {
        for (int i = -1; i <= 1; ++i) {
            line(g, 0x422919, 3.3, -23, 10 * i + 1, 23, 10 * i + 1);
            line(g, 0xFFE0A2, 2., -23, 10 * i, 23, 10 * i);
        }
    } else if (which == 1) {
        const double w = 12. + 13. * pressure;
        g.translate(0, -5. * (1. - pressure));
        g.fillStyle(0x261212);
        g.fillRoundRect(-w, -16, w * 2 + 1, 32, 4);
        g.linearGradient(0, -15, 0, 15, 0xF5B4A3, 0x8D322B);
        g.fillRoundRect(-w, -16, w * 2, 30, 4);
        for (int j = -6; j <= 6; ++j) {
            const double at = j * (w - 3) / 6.;
            line(g, j % 2 == 0 ? 0xBA6861 : 0xD47D70, .7, at - 1, -13, at + 1, 11);
        }
        for (int j = -1; j <= 1; ++j) {
            line(g, 0x7E3028, 3, -w, j * 8 + 1, w, j * 8 + 1);
            line(g, 0xE99C8C, 1.2, -w, j * 8 - 1, w, j * 8 - 1);
        }
        g.linearGradient(0, -21, 0, -13, 0xF5D691, 0x8D562B);
        g.fillRoundRect(-w - 1, -21, w * 2 + 2, 7, 2);
        pin(g, -w + 5, -17.7, 2);
        pin(g, w - 5, -17.7, 2);
    } else if (which == 2) {
        g.translate(0, -5. * (1. - pressure));
        g.fillStyle(0x372012);
        g.fillRoundRect(-5, -18, 11, 29, 4);
        g.linearGradient(-5, 0, 5, 0, 0xFFF2D7, 0xB8A984);
        g.fillRoundRect(-5, -20, 10, 29, 4);
        g.linearGradient(-11, 0, 8, 0, 0x79C8B0, 0x275750);
        g.fillRoundRect(-10, -23, 20, 17, 5);
        line(g, 0xBBF2DD, 1.3, -7, -19, -7, -10);
        pin(g, .4, -15, 4.1);
        g.fillStyle(0x776343);
        g.fillRoundRect(-9, 11, 18, 4, 2);
        line(g, 0xE3C790, 1.2, -8, 11, 8, 11);
    } else if (which == 3) {
        const double s = .67 + .47 * pressure;
        g.scale(s, s);
        g.fillStyle(0x161714);
        g.fillRoundRect(-6, -20, 13, 41, 1.5);
        g.linearGradient(-5, 0, 5, 0, 0xCFD5CA, 0x666C6A);
        g.fillRect(-5, -17, 10, 37);
        for (int k = 0; k < 10; ++k) {
            line(g, 0x464E4D, 1.5, -5, k * 3.5 - 13, 5, k * 3.5 - 16);
            line(g, 0xD2D3BD, 1, -5, k * 3.5 - 12, 5, k * 3.5 - 15);
        }
        for (int j = 0; j < 2; ++j) {
            const double at = j == 0 ? -18. : 9.;
            g.fillStyle(0x332D21);
            g.fillRoundRect(-14, at, 29, 11, 2);
            g.linearGradient(0, at, 0, at + 9., 0xE6DFC7, 0x696D6A);
            g.fillRoundRect(-14, at, 28, 9, 1.5);
            g.fillStyle(0x656E69);
            g.fillRect(8, at + 1, 5.5, 7.8);
            line(g, 0xF3E5C0, 1.3, -8, at + 1, -8, at + 7);
            line(g, 0xF1E4CD, 1., -12, at, 12, at);
        }
    } else {
        const double r = 7.5 + 7. * pressure;
        g.translate(0, 6. - r - riseBy);
        g.fillStyle(0x312010);
        g.fillCircle(0, 1., r + .8);
        g.radialGradient(-.38 * r, -.46 * r, 0., 1.24 * r, 0xFFF3BC, 0x915425);
        g.fillCircle(0, 0, r);
        g.setStroke(0xE9B765, 1.2);
        g.strokeArc(0, 0, r - 1.6, .07 * pi, .79 * pi);
        g.fillStyle(0xFFF6D5);
        g.fillCircle(-.37 * r, -.44 * r, .21 * r);
        g.fillStyle(0x643414);
        g.fillCircle(2, 2, r * .27);
        g.fillStyle(0xD39348);
        g.fillCircle(2, 3, r * .17);
    }
    g.restore();
}

void preparationBar(Canvas& g) {
    const Array<const char*, 5> names = {"Open", "Felt", "Harmonic", "Bolt", "Bead"};
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int i = 0; i < 5; ++i) {
        const double x = 231. + 106. * i;
        const bool on = preparation.index() == i;
        const bool warm = active(40 + i) || (active(32) && on);
        g.fillStyle(0x091413);
        g.fillRoundRect(x, 107, 102, 36, 4);
        g.linearGradient(x, 107, x, 140, on ? 0xEDD1A1 : (warm ? 0x506C61 : 0x394B47),
                         on ? 0xBA8C54 : 0x24322F);
        g.fillRoundRect(x + .6, 107.5, 100.8, 33, 4);
        g.setStroke(warm ? 0xFFF0CD : on ? 0xF8D799 : 0x506059, warm ? 1.4 : .8);
        g.strokeRoundRect(x + 1.2, 108, 99.6, 32, 3.5);
        piece(g, i, x + 17., 125, .48, .81, 0.);
        g.boldFont(12.1);
        textAt(g, names[i], x + 63., 124.5, on ? 0x261F10 : 0xE7ECDF);
    }
}

void mounting(Canvas& g, bool left) {
    g.save();
    g.translate(left ? 246. : 742., 214.);
    if (!left) g.scale(-1., 1.);
    g.fillStyle(0x311C0E);
    g.fillRoundRect(-11., -22., 23., 49., 6.);
    g.linearGradient(-11., 0., 10., 0., 0xECD193, 0x99602C);
    g.fillRoundRect(-11., -24., 22., 49., 6.);
    pin(g, -2., -17., 3.4);
    pin(g, -2., 17., 3.4);
    line(g, 0xFFE5AB, 1., -9., -20., -9., 21.);
    g.linearGradient(3., 0., 8., 0., 0x674420, 0xE8D9AA);
    g.fillRoundRect(4., -14., 5., 28., 2.);
    g.restore();
}

void courseView(Canvas& g) {
    const int mode = preparation.index();
    const double point = prepPoint.value();
    const double x = stringX(point);
    const double amount = prepDepth.value();
    const Array<const char*, 5> hints = {"Choose an object for the next notes",
                                         "Damp a strip of each string", "Touch the wire to damp it",
                                         "Change the mass at one point",
                                         "Let the wire throw a loose bead"};
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.serifItalicFont(15.5);
    int divisor = 0;
    if (mode == 2)
        for (int n = 2; n <= 12; ++n)
            if (abs(point * n - roundToInt(point * n)) < .0001) {
                divisor = n;
                break;
            }
    if (divisor > 0)
        textAt(g, format("Let multiples of partial %.0f ring", 1. * divisor), 494., 161., 0xE8D8BC);
    else
        textAt(g, hints[mode], 494., 161., 0xE8D8BC);
    if (mode) {
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.boldFont(11.5);
        textAt(g, "Position", 238., 161., 0xC2D4C9);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.monoFont(12.);
        textAt(g, format("%.2f %%", point * 100.), 749., 161., active(33) ? 0xFFEDBD : 0xA7DCC6);
    }
    g.save();
    g.clip(229, 178, 530, 72);
    g.linearGradient(0, 178, 0, 250, 0x2A160E, 0x7A4225);
    g.fillRect(229, 178, 530, 72);
    for (int j = 0; j < 42; ++j) {
        const double y = 177 + j * 1.8 + sin(j * 1.8);
        g.globalAlpha(.22 + .16 * sin(j * 1.5));
        line(g, j % 3 == 0 ? 0xBA7D46 : 0x271005, 1.2, 229., y, 759., y + 1.3 * sin(j * 5.3));
    }
    g.globalAlpha(1.);
    for (int j = -1; j <= 1; ++j) {
        const double y = 214. + j * 8.;
        line(g, 0x1B100A, 3.1, 248., y + 1.8, 739., y + 1.8);
        line(g, 0xBA8651, 2.8, 248., y, 739., y);
        line(g, 0xFFF0B0, .99, 248., y - .6, 739., y - .6);
    }
    mounting(g, true);
    mounting(g, false);
    if (mode) {
        const double lift = 15. * sqrt(clamp(12. * liftHeight[0], 0., 1.));
        piece(g, mode, x, 214., 1., amount, lift);
    }
    g.restore();
    g.setStroke(active(33) ? 0xCCB17F : 0x806246, 1.);
    g.strokeRoundRect(229.5, 178.5, 529., 71., 2);
    if (!mode) return;
    const Array<const char*, 9> labels = {"1/8", "1/5", "1/4", "1/3", "1/2",
                                          "2/3", "3/4", "4/5", "7/8"};
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.monoFont(10.3);
    for (int j = 0; j < 9; ++j) {
        const double tick = stringX(fraction(j));
        const bool chosen = abs(tick - x) < .02;
        line(g, chosen ? 0xFDEA9A : 0x889789, 1., tick, 244., tick, 254.);
        textAt(g, labels[j], tick, 265., chosen ? 0xFFE0A4 : 0xBAC7BF);
    }
    g.fillStyle(0xFFDC97);
    g.beginPath();
    g.moveTo(x - 5, 249.);
    g.lineTo(x + 5, 249.);
    g.lineTo(x, 241.);
    g.closePath();
    g.fill();
}

void keyLabel(Canvas& g, int note, double x, double y, int ink) {
    const Array<const char*, 12> notes = {"C",  "C#", "D",  "D#", "E",  "F",
                                          "F#", "G",  "G#", "A",  "A#", "B"};
    g.align(TextAlign::Right, TextBaseline::Middle);
    textAt(g, notes[note % 12], x, y, ink);
    g.align(TextAlign::Left, TextBaseline::Middle);
    textAt(g, format("%.0f", 1. * (note / 12 - 1)), x, y, ink);
}

void amountFader(Canvas& g) {
    const double x = 326. + 346. * prepDepth.value();
    const int ink = active(34) ? 0xFFEDBF : 0xECC48A;
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(12.);
    textAt(g, "Amount", 238., 302., 0xE1E9DC);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.monoFont(12.);
    textAt(g, prepDepth.text(), 749., 302., ink);
    const bool activePrep = preparation.index() > 0;
    for (int i = 0; i < 41; ++i) {
        const double dx = 326. + 8.65 * i;
        line(g, dx < x && activePrep ? 0xA8946C : 0x55615A, 1., dx, 293., dx, i % 5 ? 290. : 287.);
    }
    g.lineCap(LineCap::Round);
    line(g, 0x526158, 7., 326., 302., 672., 302.);
    line(g, 0x061311, 6., 326., 301., 672., 301.);
    line(g, ink, 2.2, 326., 301., x, 301.);
    g.lineCap(LineCap::Butt);
    g.fillStyle(0x0A1210);
    g.fillRoundRect(x - 6.5, 289., 15., 26., 3.);
    g.linearGradient(x - 6., 0, x + 6., 0, 0xF8E1B9, 0x9A6729);
    g.fillRoundRect(x - 6., 289., 12., 23., 2.5);
    line(g, 0x53331F, 1., x, 291., x, 310.);
}

void keyStrip(Canvas& g) {
    const int a = roundToInt(lowKey.value()), b = roundToInt(highKey.value());
    const int start = min(a, b), end = max(a, b);
    const bool glow = active(35) || active(36) || active(37);
    const int ink = glow ? 0xA6F9D5 : 0x8BCDB4;
    const double left = splitX(start), right = splitX(end);
    line(g, 0x455952, .9, 234., 324., 754., 324.);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(12.);
    textAt(g, "Prepared keys", 238., 342., 0xDCE3D8);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.font(11.4);
    textAt(g, "Drag either end or Shift-drag the keys below", 494., 342., 0xB1C3B8);
    g.monoFont(12.);
    keyLabel(g, start, 682., 342., ink);
    keyLabel(g, end, 736., 342., ink);
    line(g, 0x6BA48D, 1., 699., 342., 714., 342.);
    g.fillStyle(0x091310);
    g.fillRoundRect(238, 361, 512, 39, 3);
    for (int layer = 0; layer <= 1; ++layer)
        for (int i = 0; i < 88; ++i) {
            if (mini.black[i] != (layer == 1)) continue;
            const bool selected = i + 21 >= start && i + 21 <= end;
            const double w = mini.right[i] - mini.left[i];
            const double length = layer ? mini.blackLength : mini.bottom - mini.top;
            const int colour =
                layer ? (selected ? 0x1F493D : 0x13211C) : (selected ? 0xB6DED0 : 0x6E7D75);
            g.fillStyle(down[i] > 0. || playing == i ? 0xF8C982 : colour);
            g.fillRoundRect(mini.left[i] + .45, mini.top, w - .9, length, .7);
        }
    g.setStroke(ink, 1.4);
    g.strokeRoundRect(left - 3., 362.5, right - left + 6., 36., 2);
    for (int i = 0; i < 2; ++i) {
        const double x = (i ? right + 3. : left - 3.);
        const bool hitHandle = active(i == 0 ? (a > b ? 36 : 35) : (a > b ? 35 : 36));
        g.fillStyle(0x071B16);
        g.fillRoundRect(x - 4., 371., 8., 20., 3.);
        g.fillStyle(hitHandle ? 0xFFDEA2 : ink);
        g.fillRoundRect(x - 2., 373., 4., 16., 1.5);
    }
}

void workshop(Canvas& g) {
    g.save();
    g.linearGradient(0., 89., 0., 420., 0x0D1916, 0x586E60);
    g.fillRoundRect(213., 89., 562., 332., 8.);
    g.fillStyle(0x080E0D);
    g.fillRoundRect(215., 91., 558., 328., 6.5);
    g.radialGradient(424., 137., 12., 375., 0x29413D, 0x101B19);
    g.fillRoundRect(218., 94., 552., 322., 4.);
    g.setStroke(0x756C51, .86);
    g.strokeRoundRect(217., 93., 554., 324., 4.);
    preparationBar(g);
    courseView(g);
    if (preparation.index() > 0) {
        amountFader(g);
        keyStrip(g);
    } else {
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.serifFont(19);
        textAt(g, "Prepared piano", 494., 284., 0xF3D29D);
        g.font(12.6);
        textAt(g, "Move the object along the wire. Drag vertically to change its weight.", 494.,
               317., 0xD3E1D7);
        textAt(g, "Use the strip to limit the preparation to part of the keyboard.", 494., 340.,
               0xD3E1D7);
        g.monoFont(11.5);
        textAt(g, "1–5   Select     /     Arrows   Adjust     /     W   Mics", 494., 385.,
               0xA6CBBF);
    }
    g.restore();
}

void viewTabs(Canvas& g) {
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(0x091613);
    g.fillRoundRect(784, 441, 192, 34, 5.);
    for (int j = 0; j < 2; ++j) {
        const bool on = workbench() == (j == 1);
        const double x = j ? 855 : 786;
        const double w = j ? 119 : 67;
        if (on || active(38 + j)) {
            g.linearGradient(0., 443., 0., 474., on ? 0x455B52 : 0x35433B, 0x243730);
            g.fillRoundRect(x, 443., w, 30., 3.);
            g.setStroke(on ? 0x768E7F : 0x686A5C, .86);
            g.strokeRoundRect(x + .5, 443.5, w - 1., 29., 3.);
        }
        const int label = on || active(38 + j) ? 0xFFE7AF : 0xD7DBCE;
        g.boldFont(12.3);
        textAt(g, j ? "Workshop" : "Mics", x + w * .5 - (j ? 9. : 0.), 458.5, label);
        if (j) {
            g.setStroke(0x859087, .8);
            g.strokeRoundRect(948., 449., 18., 18., 3.);
            g.monoFont(11.);
            textAt(g, "W", 957., 458.5, label);
            if (preparation.index() != 0) {
                g.fillStyle(0xF9BB73);
                g.fillCircle(863., 458., 2.5);
            }
        }
    }
}

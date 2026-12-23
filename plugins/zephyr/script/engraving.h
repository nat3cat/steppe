// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Side elevations. On each turned piece the reflections wrap around the
// surface, so the same bands of light can run from a socket into a flare.

constexpr int kSilver = 0;
constexpr int kEbony = 1;
constexpr int kMaple = 2;
constexpr int kBrass = 3;
constexpr int kIvory = 4;

int material(int finish, int band) {
    const Array<int, 10> silver = {0x404F51, 0xABB9B7, 0xF8F8E7, 0xDCE7E5, 0x697C80,
                                   0x495656, 0x989287, 0xEEE8D2, 0x9CA8A5, 0x415053};
    const Array<int, 10> ebony = {0x121819, 0x353A36, 0x515552, 0x373B39, 0x1C2423,
                                  0x101514, 0x121211, 0x272622, 0x242825, 0x0E1211};
    const Array<int, 10> maple = {0x2D1712, 0x633020, 0xAD6540, 0x954226, 0x6F2C19,
                                  0x49180F, 0x552114, 0x8A3A20, 0x833D20, 0x341710};
    const Array<int, 10> brass = {0x675034, 0xC99657, 0xFFF0B5, 0xF1D08A, 0xB4894F,
                                  0x786041, 0x967141, 0xEBC984, 0xE1B777, 0x6E5230};
    const Array<int, 10> ivory = {0xB8A073, 0xDDCEAA, 0xFCF7E2, 0xF9F0D5, 0xE0CEAD,
                                  0xC6AA7D, 0xBA996A, 0xD7BC91, 0xCCB58D, 0xAA9167};
    if (finish == kEbony) return ebony[band];
    if (finish == kMaple) return maple[band];
    if (finish == kBrass) return brass[band];
    if (finish == kIvory) return ivory[band];
    return silver[band];
}

void turned(Canvas& g, double x, double y, double end, double r, double radius, int finish) {
    const Array<double, 10> bands = {-1.0, -0.88, -0.63, -0.49, -0.15, 0.18, 0.43, 0.66, 0.82, 1.0};
    for (int j = 0; j < 9; ++j) {
        const double a = bands[j];
        const double b = bands[j + 1];
        const double mid = (r + radius) * 0.5;
        g.linearGradient(x, y + a * mid, x, y + b * mid, material(finish, j),
                         material(finish, j + 1));
        g.beginPath();
        g.moveTo(x, y + r * a - 0.28);
        g.lineTo(end, y + radius * a - 0.28);
        g.lineTo(end, y + radius * b + 0.32);
        g.lineTo(x, y + r * b + 0.32);
        g.closePath();
        g.fill();
    }
    if (finish == kEbony || finish == kMaple) {
        g.setStroke(finish == kEbony ? 0xB5CCC0 : 0xF7BD8D, 0.42);
        g.globalAlpha(finish == kEbony ? 0.045 : 0.13);
        for (int j = 0; j < 23; ++j) {
            const double h = grainAt(j + 219) * 1.78 - 0.88;
            const double a = grainAt(3 * j + 17) * 0.65;
            const double b = a + 0.12 + grainAt(j + 54) * (0.88 - a);
            g.beginPath();
            g.moveTo(lerp(x, end, a), y + h * lerp(r, radius, a));
            g.quadraticCurveTo(lerp(x, end, (a + b) * 0.5), y + h * (r + radius) * 0.5 - 1.5,
                               lerp(x, end, b), y + h * lerp(r, radius, b));
            g.stroke();
        }
        g.globalAlpha(1.0);
    }
}

void collar(Canvas& g, double x, double y, double radius, double w, int finish) {
    g.fillStyle(0x101B1C);
    g.fillRoundRect(x - 0.5 * w - 1.2, y - radius, w + 2.4, 2.0 * radius + 1.5, 1.5);
    turned(g, x - 0.5 * w, y, x + 0.5 * w, radius, radius, finish);
    g.setStroke(material(finish, 2), 0.78);
    g.strokeLine(x - 0.5 * w + 0.6, y - radius + 1.0, x - 0.5 * w + 0.6, y + radius - 1.0);
    if (w > 7.0) {
        g.setStroke(material(finish, 5), 0.84);
        g.strokeLine(x + 0.5 * w - 2.3, y - radius, x + 0.5 * w - 2.3, y + radius);
    }
}

// Every rod has a dark contact shadow and a much narrower highlight.
void rod(Canvas& g, double x, double y, double end, double bottom, double size) {
    g.lineCap(LineCap::Round);
    g.setStroke(0x151D1C, size + 1.8);
    g.strokeLine(x, y + 0.9, end, bottom + 0.9);
    g.setStroke(0x8A9793, size);
    g.strokeLine(x, y, end, bottom);
    g.setStroke(0xEBF1E9, size * 0.32);
    g.strokeLine(x, y - size * 0.26, end, bottom - size * 0.26);
}

void stud(Canvas& g, double x, double y, double radius) {
    g.radialGradient(x - 0.29 * radius, y - 0.46 * radius, 0, radius * 1.4, 0xFEF9E4, 0x364648);
    g.fillCircle(x, y, radius);
    g.setStroke(0x25312E, 0.65);
    g.stroke();
}

void hinge(Canvas& g, double x, double y, double radius, bool open) {
    g.fillStyle(0x111716);
    g.fillEllipse(x + 0.6, y + 1.7, radius + 1.2, radius * 0.90 + 1.5);
    g.linearGradient(x - radius, y - radius, x + radius, y + radius, 0xFEFCE8, 0x607275);
    g.fillEllipse(x, y, radius, radius * 0.91);
    g.setStroke(0xCCD9D1, 0.61);
    g.stroke();
    g.radialGradient(x + 0.14 * radius, y + 0.47 * radius, 0.1, 1.3 * radius, 0xE4E0C9, 0x647277);
    g.fillEllipse(x, y, 0.79 * radius, 0.69 * radius);
    g.setStroke(0x4F5C5B, 0.68);
    g.stroke();
    if (open) {
        g.fillStyle(0x121A19);
        g.fillEllipse(x + 0.1, y, 0.49 * radius, 0.45 * radius);
        g.setStroke(0xE3E2CE, 0.82);
        g.stroke();
        g.setStroke(0x4D5952, 0.82);
        g.strokeArc(x, y + 0.30, 0.36 * radius, 0.12 * pi, 0.86 * pi);
    } else {
        g.setStroke(0xF8F5E0, 0.66);
        g.strokeArc(x, y, 0.64 * radius, 3.7, 5.0);
    }
}

void spatula(Canvas& g, double x, double y, double w, double angle) {
    g.save();
    g.translate(x, y);
    g.rotate(angle);
    g.fillStyle(0x1A2825);
    g.fillRoundRect(-w * 0.51, -3.4, w * 1.03, 9.1, 4.2);
    g.linearGradient(0, -3.6, 0, 4.2, 0xF0F1DF, 0x839390);
    g.fillRoundRect(-w * 0.5, -3.8, w, 7.6, 3.8);
    g.setStroke(0xD7DDD3, 0.74);
    g.stroke();
    g.restore();
}

void rail(Canvas& g, double from, double to, double y, int sections) {
    rod(g, from, y, to, y, 3.3);
    for (int i = 0; i <= sections; ++i) {
        const double x = from + (to - from) * i / sections;
        rod(g, x, y - 3.5, x, y + 4.0, 3.9);
        stud(g, x, y, 3.0);
    }
}

void hand(Canvas& g, double x, double y, double gap, double radius, bool open, bool extra) {
    for (int i = 0; i < 3; ++i) {
        const double at = x + i * gap;
        const double h = y + (i == 2 ? 1.7 : 0.0);
        rod(g, at - 5.6, y - 15.8, at, h, 4.6);
        if (extra && i < 2) {
            const double between = at + gap * 0.52;
            rod(g, between, y - 15.0, between, y - 5.0, 2.9);
            hinge(g, between, y - 4.2, 5.7, false);
        }
        hinge(g, at, h, radius, open && i != 0);
    }
}

void flutes(Canvas& g, bool piccolo) {
    const double begin = piccolo ? 181.0 : 80.0;
    const double end = piccolo ? 819.0 : 920.0;
    const double head = piccolo ? 388.0 : 341.0;
    const double r = piccolo ? 14.5 : 12.6;
    const int finish = piccolo ? kEbony : kSilver;
    turned(g, begin, 0, head, r, r, kSilver);
    turned(g, head, 0, end, r, r, finish);
    collar(g, begin + 4.0, 0, r + 1.9, 11.0, kSilver);
    collar(g, begin + 17.0, 0, r + 0.6, 2.2, kBrass);
    collar(g, head - 11.0, 0, r + 1.1, 3.3, kSilver);
    collar(g, head + 5.5, 0, r + 1.3, 12.0, kSilver);
    collar(g, end - 6.0, 0, r + 1.1, 11.0, kSilver);
    g.fillStyle(0x172320);
    g.fillEllipse(end + 0.3, 0, 2.5, r - 0.5);
    const double emb = begin + (piccolo ? 68.0 : 88.0);
    g.fillStyle(0x364446);
    g.fillEllipse(emb, 1.2, 31.0, 17.8);
    g.linearGradient(emb, -17.0, emb, 16.0, 0xFFFFF2, 0x859DA2);
    g.fillEllipse(emb, -1.0, 30.0, 17.4);
    g.setStroke(0xEEECD8, 1.22);
    g.stroke();
    g.linearGradient(emb, -9.0, emb, 7.0, 0x081A1D, 0x353D38);
    g.fillRoundRect(emb - 12.0, -8.6, 24.0, 15.0, 7.5);
    g.setStroke(0x657373, 1.26);
    g.stroke();
    const double start = head + 36.0;
    const double gap = piccolo ? 35.0 : 49.0;
    rail(g, start - 1.0, end - 28.0, -14.5, piccolo ? 5 : 7);
    rail(g, start + 21.0, end - 57.0, -21.1, piccolo ? 4 : 6);
    rail(g, start + gap * 1.5, end - 49.0, 12.4, 6);
    hand(g, start + gap * 0.7, 0.0, gap, piccolo ? 9.6 : 12.0, !piccolo, true);
    hand(g, start + gap * 4.7, 0.0, gap, piccolo ? 9.6 : 12.0, !piccolo, true);
    for (int j = 0; j < 3; ++j) {
        const double at = start + gap * (3.17 + j * 0.51);
        rod(g, at - 6.5, -19.0, at, 0.5, 2.6);
        hinge(g, at, 0.0, j == 1 ? 8.6 : 6.1, false);
    }
    rod(g, start + 2.0, -14.0, start - 9.5, 0.0, 4.5);
    hinge(g, start - 9.0, 0.0, 9.5, false);
    rod(g, start + gap * 2.15, 11.0, start + gap * 2.6, 20.4, 4.6);
    spatula(g, start + gap * 2.66, 20.4, 29.0, -0.12);
    const double foot = start + gap * 7.4;
    if (!piccolo) collar(g, foot - 1.5, 0, r + 1.3, 7.0, kSilver);
    for (int j = 0; j < 3; ++j) {
        const double at = lerp(foot + 17.0, end - 32.0, j * 0.5);
        rod(g, at + 4.2, -13.0, at, 0.0, 3.5);
        hinge(g, at, 0.4, piccolo ? 7.6 : 10.8, false);
    }
    rod(g, foot + 35.0, 12.0, foot - 8.0, 18.0, 4.0);
    spatula(g, foot - 10.0, 19.0, 24.0, 0.0);
    spatula(g, foot + 21.0, 18.0, 25.0, -0.15);
    for (int j = 0; j < 2; ++j) {
        const double x = start + gap * (5.1 + j * 1.1);
        rod(g, x - 10, -15.0, x + 1, -28.0, 2.6);
        spatula(g, x + 4.0, -28.5, 17.0, 0.14);
    }
}

void cane(Canvas& g, double x, double y, double length) {
    turned(g, x, y, x + 0.47 * length, 5.1, 2.7, kIvory);
    turned(g, x + 0.47 * length, y, x + length, 3.5, 4.2, kBrass);
    g.fillStyle(0x7E4540);
    g.fillRoundRect(x + 0.48 * length, y - 4.3, length * 0.31, 8.6, 1.0);
    g.setStroke(0xC97F67, 0.85);
    for (int j = 0; j < 9; ++j) {
        const double at = x + length * (0.49 + 0.033 * j);
        g.strokeLine(at, y - 3.9, at + 0.6, y + 3.9);
    }
}

void bell(Canvas& g, double x, double y, double length, double radius, double flare, int finish) {
    // Carry each reflection all the way down the accelerating flare.
    // Both edges of a strip are cubic, with no joints at the rim.
    const Array<double, 10> bands = {-1.0, -0.88, -0.63, -0.49, -0.15, 0.18, 0.43, 0.66, 0.82, 1.0};
    const double end = x + length;
    for (int j = 0; j < 9; ++j) {
        const double a = bands[j];
        const double b = bands[j + 1];
        const double r = radius + 0.32 * flare;
        g.linearGradient(x, y + a * r, x, y + b * r, material(finish, j), material(finish, j + 1));
        g.beginPath();
        g.moveTo(x, y + a * radius - 0.29);
        g.bezierCurveTo(x + length * 0.36, y + a * radius - 0.29, x + length * 0.73,
                        y + a * radius - 0.29, end, y + a * (radius + flare) - 0.29);
        g.lineTo(end, y + b * (radius + flare) + 0.29);
        g.bezierCurveTo(x + length * 0.73, y + b * radius + 0.29, x + length * 0.36,
                        y + b * radius + 0.29, x, y + b * radius + 0.29);
        g.closePath();
        g.fill();
    }
    collar(g, x + length - 7.0, y, radius + flare, 4.8, kSilver);
    g.fillStyle(0x151D1C);
    g.fillEllipse(x + length, y, 5.5, radius + flare);
    g.setStroke(0x81867D, 1.2);
    g.stroke();
}

void reeds(Canvas& g, bool oboe) {
    const double start = oboe ? 163.0 : 277.0;
    const double r = oboe ? 12.7 : 17.5;
    const double end = oboe ? 832.0 : 798.0;
    const double outer = oboe ? 21.0 : 18.5;
    if (oboe) {
        cane(g, 74.0, 0.0, 89.0);
        collar(g, 165.0, 0, r + 1.0, 10.0, kSilver);
        turned(g, 166.0, 0, 205.0, r + 1.0, 16.5, kEbony);
    } else {
        // A flattened beak above the cane, then a short barrel.
        g.beginPath();
        g.moveTo(74.0, 5.5);
        g.bezierCurveTo(108.0, -7.0, 116.0, -14.0, 155.0, -15.7);
        g.lineTo(210.0, -16.0);
        g.lineTo(210.0, 16.0);
        g.lineTo(120.0, 12.6);
        g.lineTo(74.0, 10.0);
        g.closePath();
        g.linearGradient(0, -15.0, 0, 12.0, 0x414645, 0x0B1213);
        g.fill();
        g.setStroke(0x75827B, 0.9);
        g.stroke();
        g.setStroke(0xDDC08D, 2.8);
        g.strokeLine(76, 11.5, 166, 16.0);
        collar(g, 157.0, 0, 17.4, 32.0, kBrass);
        collar(g, 139.0, 0, 18, 3.5, kBrass);
        collar(g, 175.0, 0, 18, 3.5, kBrass);
        for (int j = 0; j < 2; ++j) {
            const double x = 147 + 19 * j;
            rod(g, x, -14.0, x, -24.0, 2.4);
            spatula(g, x, -25.0, 11.2, 0);
        }
        turned(g, 203.0, 0, 245.0, 18.0, 21.5, kEbony);
        turned(g, 245.0, 0, 281.0, 21.5, 18.0, kEbony);
        collar(g, 205.0, 0, 18.8, 5.5, kSilver);
    }
    turned(g, start, 0, end, r, outer, kEbony);
    collar(g, start + 2.0, 0, r + 1.6, 7.2, kSilver);
    if (oboe) collar(g, start + 34.0, 0, 15.4, 5.2, kSilver);
    const double divide = oboe ? 509.0 : 527.0;
    collar(g, divide - 4, 0, 20.0, 5.0, kSilver);
    collar(g, divide + 6.0, 0, 20.8, 9.0, kSilver);
    bell(g, end, 0, 922.0 - end, outer, oboe ? 9.0 : 23.5, kEbony);
    collar(g, end, 0, outer + 2.1, 9.0, kSilver);
    if (oboe) collar(g, 898.0, 0, 25.8, 2.8, kBrass);
    const double first = oboe ? 260.0 : 347.0;
    const double gap = oboe ? 63.0 : 53.0;
    rail(g, first - 32.0, divide - 18.0, -15.0, 4);
    rail(g, divide + 22.0, end - 27.0, -17.0, 6);
    rail(g, first - 24.0, divide - 25.0, 14.5, 4);
    rail(g, divide + 24.0, end - 36.0, 14.5, 6);
    hand(g, first, -1.5, gap, oboe ? 10.5 : 12.0, !oboe, true);
    hand(g, divide + 51.0, 0.0, gap, 11.5, !oboe, true);
    for (int j = 0; j < 4; ++j) {
        const double at = first + 19.0 + j * gap * 0.66;
        const double y = -23.0 - (j % 2) * 6.5;
        rod(g, at - 13, -13, at, y, 3.5);
        spatula(g, at + 1.0, y, 19.0 + 2 * j, -0.19);
        if (oboe) {
            rod(g, at - 10, 15, at - 2.0, 23.0, 2.9);
            hinge(g, at + 1, 22.0, 5.3, true);
        }
    }
    rail(g, divide + 65.0, end - 18.0, 21.2, 3);
    for (int j = 0; j < 3; ++j) {
        const double at = end - 77.0 + 22.0 * j;
        rod(g, at + 5.5, -16.0, at, 1.3, 3.7);
        hinge(g, at, -1.0, 8.8, false);
        const double y = -27.0 - (j % 2) * 8.8;
        rod(g, at - 9.0, -15.0, at - 49.0, y, 3.1);
        spatula(g, at - 52.0, y, 27.0, -0.08);
    }
    for (int j = 0; j < 2; ++j) {
        const double at = divide + 42.0 + 40.0 * j;
        rod(g, at - 6, 14.0, at + 21.0, 28.0, 3.4);
        spatula(g, at + 20.0, 28.5, 32.0, 0.14);
    }
}

void bassoon(Canvas& g) {
    turned(g, 114.0, -17.0, 741.0, 16.3, 22.8, kMaple);
    turned(g, 108.0, 16.7, 622.0, 15.2, 10.0, kMaple);
    turned(g, 93.0, 0.0, 324.0, 34.4, 33.5, kMaple);
    collar(g, 92, 0, 35.5, 20.0, kSilver);
    collar(g, 115, 0, 34.5, 4.2, kSilver);
    collar(g, 317, 0, 35.3, 9.0, kSilver);
    collar(g, 333.0, -17.0, 19.6, 7.0, kSilver);
    collar(g, 336.0, 16.7, 15.0, 7.0, kSilver);
    collar(g, 618.0, 16.7, 12.8, 11.0, kSilver);
    turned(g, 731.0, -17.0, 891.0, 22.5, 31.0, kMaple);
    collar(g, 738.0, -17.0, 24.0, 8.5, kSilver);
    collar(g, 891.0, -17.0, 32.0, 14.0, kIvory);
    g.fillStyle(0x33190E);
    g.fillEllipse(898.0, -17.0, 3.9, 31.3);
    rail(g, 139.0, 298.0, -11.4, 4);
    rail(g, 148.0, 301.0, 24.0, 3);
    rail(g, 361.0, 708.0, -5.1, 6);
    rail(g, 364.0, 576.0, 25.1, 4);
    for (int j = 0; j < 4; ++j) {
        const double at = 145.0 + j * 43.5;
        rod(g, at + 5.5, 19.5, at, -1.5, 4.2);
        hinge(g, at, 3.5, 10.2, j < 3);
        rod(g, at - 6.5, -8.5, at + 8.0, -24.0, 3.2);
        spatula(g, at + 10, -24.0, 23.0, -0.14);
    }
    for (int j = 0; j < 6; ++j) {
        const double at = 371 + 61 * j;
        rod(g, at - 16.0, -5.0, at, -22.0, 3.9);
        hinge(g, at, -21.5, 9.5 + j * 0.8, false);
        if (j < 4) {
            rod(g, at, 24.5, at + 18, 15.2, 2.9);
            hinge(g, at + 19.0, 15.0, 7.9, true);
        }
    }
    for (int j = 0; j < 3; ++j) {
        const double x = 394.0 + j * 63;
        rod(g, x - 10.0, 24.0, x + 9.0, 37.0, 3.1);
        spatula(g, x + 13.0, 37.0, 31.0, 0.03);
    }
    // The conical crook turns away from the wing joint.
    g.lineCap(LineCap::Round);
    for (int j = 0; j < 3; ++j) {
        const double off = 1.5 - 1.43 * j;
        g.setStroke(j == 0 ? 0x152322 : (j == 1 ? 0x9BA6A1 : 0xF6F4DE), 8.0 - j * 3.1);
        g.beginPath();
        g.moveTo(625.0, 16.5 + off);
        g.bezierCurveTo(692.0, 12.0 + off, 678.0, 50.0 + off, 738.0, 50.0 + off);
        g.bezierCurveTo(787.0, 50.0 + off, 807.0, 27.0 + off, 855.0, 30.0 + off);
        g.stroke();
    }
    g.save();
    g.translate(925.0, 34.0);
    g.rotate(pi + 0.063);
    cane(g, 0.0, 0.0, 71.0);
    g.restore();
}

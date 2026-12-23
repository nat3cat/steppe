// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The rim, bridge, grain and string ends follow the same bent side.
double railHeight(double x, int model) const {
    if (model != 0) return 26.0;
    const double rise = span(x, 99, 333);
    const double waist = span(x, 317, 425);
    const double left = span(x, 62, 24);
    const double right = span(x, 417, 528);
    return 21 + 76 * rise * rise * (3 - 2 * rise) - 12 * waist * waist * (3 - 2 * waist) +
           33 * (1 - sqrt(1 - left * left)) + 84 * (1 - sqrt(1 - right * right));
}

void rim(Canvas& g, int model) {
    g.beginPath();
    g.moveTo(24, 299);
    for (int j = 0; j <= 84; ++j) {
        const double x = 24.0 + 6 * j;
        g.lineTo(x, railHeight(x, model));
    }
    g.lineTo(528, 299);
    g.closePath();
}

void pin(Canvas& g, double x, double y, double r) {
    g.fillStyle(0x382015);
    g.fillCircle(x, y + 0.9, r + 0.9);
    g.linearGradient(x, y - r, x, y + r, 0xF6D893, 0x8C562B);
    g.fillCircle(x, y, r);
    line(g, 0x654024, 0.85, x - r * 0.51, y + r * 0.4, x + r * 0.51, y - r * 0.4);
}

void casting(Canvas& g, double x, double y, double u, double v, double size) {
    g.lineCap(LineCap::Round);
    line(g, 0x47291A, size + 4.8, x + 1.5, y + 3.0, u + 1.5, v + 3.0);
    const bool modern = piano.index() == 2;
    line(g, modern ? 0x34342B : 0x89552B, size + 2, x, y, u, v);
    line(g, modern ? 0x727566 : 0xC88D46, size, x, y - 1.4, u, v - 1.4);
    line(g, modern ? 0xA29F88 : 0xDBAC65, size * 0.43, x - 1, y - 2.5, u - 1, v - 2.5);
    line(g, modern ? 0xE3DEC2 : 0xF0CD8D, 1.1, x - 0.22 * size, y - 3.1, u - 0.22 * size, v - 3.1);
    g.lineCap(LineCap::Butt);
}

void board(Canvas& g, int model) {
    g.radialGradient(231, 135, 31, 371, 0x33413C, 0x0F1819);
    g.fillRect(0, 0, 552, 322);
    g.lineJoin(LineJoin::Round);
    if (model == 0) {
        g.save();
        g.translate(25, -12);
        rim(g, model);
        g.linearGradient(148, 0, 282, 154, 0x344440, 0x0A1112);
        g.fill();
        g.setStroke(0x515A50, 1.1);
        g.stroke();
        g.restore();
    }
    rim(g, model);
    const int wood = model == 0 ? 0x925830 : (model == 1 ? 0x783321 : 0xB98151);
    const int end = model == 1 ? 0x401A13 : 0x512C19;
    g.linearGradient(111, 32, 209, 281, wood, end);
    g.fill();
    for (int j = 0; j < 119; ++j) {
        const double x = 28 + j * 4.17;
        const double f = sin(j * 4.57);
        const double y = railHeight(x, model) + 5;
        g.globalAlpha(0.13 + 0.062 * f);
        g.setStroke(j % 3 == 0 ? 0xF8BE70 : 0x230F08, 0.78 + 0.32 * f);
        g.beginPath();
        g.moveTo(x, y);
        g.bezierCurveTo(x + 9 * f, y + 35, x - 8 * f, 222, x + 8, 292);
        g.stroke();
    }
    g.globalAlpha(1);
    for (int j = 0; j < 5; ++j) {
        const double x = 63 + j * 94;
        const double y = railHeight(x, model) + 22;
        line(g, 0x4C2C19, 15, x, y, x + 49, 272);
        line(g, 0x794825, 12, x, y, x + 49, 272);
    }
    rim(g, model);
    g.setStroke(0x080D0D, 26);
    g.stroke();
    g.setStroke(model == 1 ? 0x5C2E21 : 0x29312F, 20);
    g.stroke();
    g.setStroke(model == 1 ? 0x8A5332 : 0x475451, 15.5);
    g.stroke();
    g.setStroke(0x161B18, 14.2);
    g.stroke();
    g.setStroke(0xBF9055, 5.3);
    g.stroke();
    g.setStroke(0x5A341D, 2.2);
    g.stroke();

    g.beginPath();
    for (int j = 0; j <= 80; ++j) {
        const double x = 36 + j * 6;
        const double y = railHeight(x, model) + 15;
        if (j == 0)
            g.moveTo(x, y);
        else
            g.lineTo(x, y);
    }
    g.lineCap(LineCap::Round);
    g.setStroke(0x41261A, 30);
    g.stroke();
    g.setStroke(model == 2 ? 0x3F3D31 : (model == 1 ? 0x95522B : 0xAD7038), 27);
    g.stroke();
    g.setStroke(model == 2 ? 0xDDD5AA : (model == 1 ? 0xB57941 : 0xCF934D), 22.5);
    g.stroke();
    g.setStroke(model == 2 ? 0x969880 : (model == 1 ? 0xC18B4B : 0xDBAB62), 19.5);
    g.stroke();
    g.lineCap(LineCap::Butt);
    for (int j = 0; j < 13; ++j) {
        const double x = 52 + j * 37.4;
        const double y = railHeight(x, model) + 15;
        if (model == 2 && j % 3 != 0) {
            g.fillStyle(0xD5CA9F);
            g.fillRoundRect(x - 13, y - 5, 26, 11, 5);
            g.fillStyle(0x292B24);
            g.fillRoundRect(x - 13, y - 6, 26, 10, 5);
            line(g, 0x5E6251, 1.1, x - 10, y + 1.2, x + 10, y + 1.2);
        } else if (j % 3 == 0 || j == 11) {
            pin(g, x, y, 3.3);
        } else {
            g.fillStyle(0xF1C980);
            g.fillCircle(x, y + 0.7, 9.1);
            g.fillStyle(0x894F2A);
            g.fillCircle(x, y - 0.4, 8.8);
            g.fillStyle(0x2A1B10);
            g.fillCircle(x, y + 0.1, 7.5);
            g.setStroke(0x76502E, 1.1);
            g.strokeArc(x, y + 0.6, 6.5, pi * 1.02, 1.77 * pi);
        }
    }
}

double lowerPin(int i) const { return 41 + i * 5.38; }

double upperPin(int i, int model) const {
    const double x = lowerPin(i);
    if (i < 24) return x + (model == 0 ? 63.0 : 103.0) + 1.27 * i;
    const double spread = span(i, 24, 87);
    return x - (model == 0 ? 72 : 98) * (1 - spread) + 2.0 * spread;
}

double stringEnd(int i, int model) const {
    const double x = upperPin(i, model);
    const double treble = span(i, 25, 88);
    if (model == 0) return railHeight(x, model) + 32 + 17 * treble;
    return 60 + 6 * sin(0.0091 * x) + (model == 2 ? 11 : 1) * treble;
}

void bearing(Canvas& g, int model, int first, int end) {
    g.beginPath();
    for (int j = first; j <= end; ++j) {
        const double x = upperPin(j, model);
        const double y = stringEnd(j, model) + 9;
        if (j == first)
            g.moveTo(x, y);
        else
            g.lineTo(x, y);
    }
    g.lineCap(LineCap::Round);
    g.setStroke(0x2B1911, 16);
    g.stroke();
    g.setStroke(0x634125, 13);
    g.stroke();
    g.setStroke(model == 2 ? 0x253630 : 0x832F22, 6.8);
    g.stroke();
    g.setStroke(0xDC9C64, 0.95);
    g.stroke();
    g.lineCap(LineCap::Butt);
}

void stringRun(Canvas& g, int model, int i) {
    const bool wound = i < 24;
    const double u = lowerPin(i);
    const double v = 268;
    const double x = upperPin(i, model);
    const double y = stringEnd(i, model);
    const double lit = max(energy[i], playing == i ? 1.0 : 0.0);
    const double weight = wound ? 1.18 : 0.68;
    line(g, 0x412614, wound ? 3.1 : 2.7, x + 1, y, u + 1, v);
    g.fillStyle(0x302419);
    g.fillCircle(x, y, 1.86);
    if (lit > 0.015) {
        g.globalAlpha(min(1.0, lit * 0.65));
        line(g, 0xFFC454, 5.5, x, y, u, v);
    }
    g.globalAlpha(lit > 0.05 ? 1.0 : (0.61 + 0.14 * sin(i * 2.09)));
    if (wound) {
        line(g, 0xAD6137, 3.1, x, y, u, v);
        line(g, 0xF4B46D, weight, x - 0.52, y, u - 0.52, v);
    } else {
        line(g, 0xC2B092, weight, x + 0.84, y, u + 0.84, v);
        line(g, model == 1 ? 0xEDC790 : 0xF3E5C3, weight, x - 0.84, y, u - 0.84, v);
    }
    g.globalAlpha(1);
    if (lit > 0.02) {
        g.globalAlpha(lit);
        line(g, 0xFFFFCF, 1.7, x, y, u, v);
        g.globalAlpha(1);
    }
    g.fillStyle(wound ? 0xE7AC61 : 0xC3A479);
    g.fillCircle(x - 0.4, y - 0.4, 1.25);
}

void harpFrame(Canvas& g, int model) {
    bearing(g, model, 24, 87);
    for (int j = 24; j < 88; ++j) stringRun(g, model, j);
    bearing(g, model, 0, 23);
    for (int j = 0; j < 24; ++j) stringRun(g, model, j);
    const Array<double, 5> feet = {32, 169, 290, 413, 520};
    const Array<double, 5> grand = {33, 90, 238, 393, 517};
    const Array<double, 5> upright = {33, 67, 227, 371, 517};
    const Array<double, 5> studio = {33, 111, 263, 391, 517};
    for (int j = 0; j < 5; ++j) {
        const double x = model == 0 ? grand[j] : (model == 1 ? upright[j] : studio[j]);
        const double y = railHeight(x, model) + (j == 0 || j == 4 ? 21 : 27);
        casting(g, x, y, feet[j], 266, j == 0 || j == 4 ? 9.0 : 10.5);
        pin(g, x, y, 3.7);
        pin(g, feet[j], 264, 3.7);
    }
    if (model != 0) {
        uprightAction(g, model == 1);
    }
}

void uprightAction(Canvas& g, bool old) {
    const double rail = old ? 211 : 214;
    const double lineY = old ? 132 : 159;
    line(g, 0x251711, 7, 32, lineY + 14, 518, lineY + 14);
    line(g, old ? 0x872B21 : 0x234337, 4.7, 32, lineY + 12, 518, lineY + 12);
    for (int j = 0; j < 88; ++j) {
        const double x = lowerPin(j);
        const double hit = max(down[j], playing == j ? 1.0 : 0.0);
        const double y = lineY + (old ? 0.99 * sin(2.88 * j) : 0.0) + 5 * span(j, 17, 70) -
                         hit * 11 + soft * 2.7;
        const double h = 15.5 - 3 * span(j, 14, 73);
        line(g, 0x3F2B1A, 3.4, x + 1, rail, x + 1, y);
        line(g, old ? 0xC59661 : 0xD8BD89, 2, x, rail, x, y);
        g.fillStyle(0x2D231A);
        g.fillRoundRect(x - 2.4, y - 5, 5.2, h + 1.8, 1.6);
        g.linearGradient(x, y - 6, x, y + h - 6, old ? 0xF4D49D : 0xF8EDCF,
                         old ? 0xA9723C : 0xB89E68);
        g.fillRoundRect(x - 2.3, y - 6, 4.6, h, 1.7);
        line(g, hit > 0.0 ? 0x78F3BC : (old ? 0x964032 : 0x34584B), 2, x - 2, y + 1.2, x + 2,
             y + 1.2);
    }
    casting(g, 33, rail, 519, rail, 7.5);
    for (int j = 0; j < 5; ++j) {
        const double x = 32.5 + 121.3 * j;
        line(g, old ? 0x744327 : 0x192320, 7, x, lineY + 15, x + 2, rail);
        line(g, old ? 0xCA954C : 0x74796A, 2, x - 2, lineY + 15, x, rail);
        pin(g, x + 2, rail - 2, 3.1);
    }
}

void railwork(Canvas& g, int model) {
    g.linearGradient(0, 261, 0, 301, 0xD3A260, 0x7E4726);
    g.fillRoundRect(25, 262, 502, 38, 3);
    line(g, 0x371F16, 4.1, 28, 264, 524, 264);
    line(g, 0xE4AA5A, 2, 30, 262, 520, 262);
    line(g, 0x1E1915, 7, 26, 249, 525, 249);
    line(g, model == 2 ? 0x385146 : 0x87312B, 4.5, 27, 247.5, 524, 247.5);
    for (int j = 0; j < 88; ++j) {
        const double x = lowerPin(j);
        const bool lifted = down[j] > 0 || playing == j;
        const double y = (model == 0 ? 251 : 237) - (lifted ? 8 : 3.2 * sustain.normalized());
        if (j < (model == 1 ? 65 : 68)) {
            g.fillStyle(0x241A16);
            g.fillRoundRect(x - 2.3, y - 14, 4.8, 17, 1.4);
            g.fillStyle(lifted ? 0x9AE7BB : (model == 1 ? 0xB58254 : 0xDDD0A5));
            g.fillRoundRect(x - 1.8, y - 15, 3.8, 7.8, 1.2);
            g.fillStyle(model == 1 ? 0x5C3322 : 0x43352A);
            g.fillRoundRect(x - 1.7, y - 6.7, 3.6, 6.5, 0.6);
        }
        const double foot = 274 + (j % 2 == 0 ? 0 : 6);
        line(g, j < 24 ? 0xEABD78 : 0xD6C299, 0.97, x, 251, x, foot);
        g.fillStyle(0x34281C);
        g.fillCircle(x, foot, 2.2);
        g.fillStyle(0xD8C59E);
        g.fillCircle(x - 0.5, foot - 0.55, 1.41);
    }
    g.linearGradient(0, 288, 0, 304, 0x423528, 0x0E1310);
    g.fillRoundRect(26, 289, 500, 13, 1.7);
    line(g, 0xD0A466, 1.05, 27, 289.5, 525, 289.5);
    for (int j = 0; j < 6; ++j) pin(g, 37 + 95 * j, 296, 2.3);
}

void microphone(Canvas& g, int direction) {
    const double x = micX(direction) - 218;
    const double y = micY() - 94;
    const double turn = direction * (0.11 + 0.23 * width.normalized());
    const bool hot = active(30) || active(8) || active(9);
    g.lineCap(LineCap::Round);
    g.beginPath();
    g.moveTo(x + 28 * sin(turn), y + 29);
    g.bezierCurveTo(x + direction * 28, y + 85, x + direction * 46, 270, x + direction * 59, 332);
    g.setStroke(0x090C0A, 4.3);
    g.stroke();
    g.setStroke(0x36403C, 1.45);
    g.stroke();
    g.save();
    g.translate(x, y);
    g.rotate(-turn);
    g.globalAlpha(0.5);
    g.fillStyle(0x160F08);
    g.fillRoundRect(-12, -29, 33, 74, 12);
    g.globalAlpha(1);
    if (hot) {
        g.setStroke(0x9DE4CD, 1.6);
        g.strokeRoundRect(-20, -42, 40, 85, 15);
    }
    g.linearGradient(-6, 0, 7, 0, 0xBCC9C2, 0x282E29);
    g.fillRoundRect(-6, 26, 12, 19, 2);
    g.fillStyle(0x191E1C);
    g.fillRoundRect(-5, 39, 10, 7, 1);
    g.fillStyle(0x111918);
    g.fillRoundRect(-15.2, -37.5, 30.4, 69, 12);
    g.linearGradient(-14, 0, 14, 0, 0xD4DDD7, 0x5B6969);
    g.fillRoundRect(-13.5, -36, 27, 36, 11);
    g.setStroke(0xD8DED4, 1.2);
    g.strokeRoundRect(-13, -36, 26, 35, 11);
    g.lineCap(LineCap::Butt);
    for (int j = 0; j < 9; ++j) {
        const double yy = -32 + j * 3.3;
        const double w = j == 0 ? 7.8 : (j == 1 ? 10.3 : 11.4);
        line(g, 0x343A36, 1.6, -w, yy, w, yy);
    }
    for (int j = 0; j < 8; ++j) {
        const double xx = -10.5 + j * 3;
        line(g, j < 4 ? 0xA2ACA3 : 0x72776D, 0.62, xx, -33 + 0.05 * xx * xx, xx, -5);
    }
    g.fillStyle(0x15201F);
    g.fillRoundRect(-14.5, -7, 29, 39, 5);
    g.linearGradient(-13, 0, 4, 0, 0x475857, 0x121C1C);
    g.fillRoundRect(-12.7, -2, 25.4, 32, 3.5);
    line(g, 0x677674, 1.05, -10.7, -2, -10.7, 27);
    line(g, 0x9FA6A2, 1.05, 12.7, -1, 12.7, 27);
    g.linearGradient(-14, 0, 14, 0, 0xFFDD95, 0xAC7336);
    g.fillRoundRect(-14.6, -6.5, 29.2, 3.7, 0.7);
    g.fillRoundRect(-12.7, 25.5, 25.4, 2.1, 0.7);
    g.setStroke(0x93CBB6, 0.9);
    g.strokeCircle(0, 11.3, 8.1);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(10.4);
    textAt(g, direction < 0 ? "L" : "R", 0, 11.5, 0xC2EFDE);
    g.restore();
    g.lineCap(LineCap::Butt);
}

void cutaway(Canvas& g) {
    const int model = piano.index();
    g.save();
    g.translate(218, 94);
    g.linearGradient(0, -5, 0, 327, 0x091311, 0x576C5E);
    g.fillRoundRect(-5, -5, 562, 332, 8);
    g.fillStyle(0x080E0D);
    g.fillRoundRect(-3, -3, 558, 328, 6.5);
    g.clip(0, 0, 552, 322);
    board(g, model);
    harpFrame(g, model);
    railwork(g, model);
    if (active(30) || active(8) || active(9)) {
        const double end = micX(1) - 218;
        g.globalAlpha(0.77);
        for (double x = micX(-1) - 194; x < end - 21; x += 7)
            line(g, 0xD1F3CB, 1.5, x, micY() - 94, x + 3, micY() - 94);
        g.globalAlpha(1);
    }
    microphone(g, -1);
    microphone(g, 1);
    g.restore();
    g.setStroke(0x756C51, 0.86);
    g.strokeRoundRect(217, 93, 554, 324, 4);
}

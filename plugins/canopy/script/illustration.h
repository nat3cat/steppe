// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The origin is on the bridge. The outline, strings and bow all turn
// around it, so the playing point stays on the same instrument.
void outline(Canvas& g, bool sloped) {
    g.beginPath();
    g.moveTo(0, -188);
    if (sloped) {
        g.bezierCurveTo(37, -180, 86, -148, 84, -107);
        g.quadraticCurveTo(82, -80, 88, -70);
    } else {
        g.bezierCurveTo(52, -189, 91, -171, 90, -130);
        g.bezierCurveTo(90, -104, 76, -89, 88, -70);
    }
    g.bezierCurveTo(51, -83, 42, 34, 94, 24);
    g.bezierCurveTo(80, 44, 110, 51, 113, 100);
    g.bezierCurveTo(116, 159, 67, 184, 0, 184);
    g.bezierCurveTo(-67, 184, -116, 159, -113, 100);
    g.bezierCurveTo(-110, 51, -80, 44, -94, 24);
    g.bezierCurveTo(-42, 34, -51, -83, -88, -70);
    if (sloped) {
        g.quadraticCurveTo(-82, -80, -84, -107);
        g.bezierCurveTo(-86, -148, -37, -180, 0, -188);
    } else {
        g.bezierCurveTo(-76, -89, -90, -104, -90, -130);
        g.bezierCurveTo(-91, -171, -52, -189, 0, -188);
    }
    g.closePath();
}

void soundHole(Canvas& g, int ink) {
    g.fillStyle(ink);
    g.beginPath();
    g.moveTo(29, -43);
    g.bezierCurveTo(50, -58, 36, -8, 49, 12);
    g.bezierCurveTo(57, 27, 70, 33, 64, 45);
    g.bezierCurveTo(60, 51, 49, 44, 51, 39);
    g.bezierCurveTo(59, 47, 68, 39, 57, 31);
    g.bezierCurveTo(47, 23, 43, 13, 41, 5);
    g.lineTo(35, 1);
    g.lineTo(41, 2);
    g.bezierCurveTo(37, -11, 45, -51, 29, -43);
    g.fill();
    g.fillCircle(31.4, -40.0, 4.8);
    g.fillCircle(54.8, 39.7, 5.7);
    g.setStroke(ink, 1.2);
    g.strokeLine(45, -2, 51, -4);
}

void varnish(Canvas& g, bool sloped, bool dark) {
    g.save();
    for (int i = 0; i < 8; ++i) {
        const double size = 1.15 - 0.017 * i;
        g.save();
        g.translate(6, 13);
        g.scale(size, size);
        g.globalAlpha(0.075 + 0.04 * i);
        g.fillStyle(0x030907);
        outline(g, sloped);
        g.fill();
        g.restore();
    }
    g.translate(0, 7);
    g.fillStyle(0x461C0C);
    outline(g, sloped);
    g.fill();
    g.restore();

    g.radialGradient(-13, -8, 15, 143, dark ? 0xBC612A : 0xE89639, 0x602009);
    outline(g, sloped);
    g.fill();
    g.setStroke(0x41160B, 4);
    g.stroke();
    g.setStroke(0xF6B34F, 1.3);
    g.stroke();
    g.save();
    g.scale(0.962, 0.977);
    outline(g, sloped);
    g.setStroke(0x391508, 2.5);
    g.stroke();
    g.setStroke(0xDA8B3C, 0.65);
    g.stroke();
    g.restore();

    // Quarter-sawn grain, lit from the left. The cut follows the waist.
    g.save();
    for (int i = -61; i <= 61; ++i) {
        const double x = 1.56 * i + 0.31 * sin(i * 13.41);
        const double edge = abs(x);
        const double fade = unit((105.0 - edge) * 0.033);
        g.globalAlpha((0.042 + 0.038 * cos(i * 4.19)) * fade);
        g.setStroke(i % 3 == 0 ? 0xFFE29A : 0x401000, 0.63 + 0.35 * sin(i * 7.1));
        const double end = 173 - 0.0055 * x * x;
        const double start = (sloped ? -158.0 : -169.0) + 0.008 * x * x;
        if (edge < 54) {
            g.strokeLine(x, start, x, end);
        } else {
            if (edge < (sloped ? 66.0 : 81.0)) g.strokeLine(x, start, x, -81);
            g.strokeLine(x, 25 + max(0.0, edge - 69.0) * 1.8, x, end);
        }
    }
    for (int i = -28; i < 25; ++i) {
        const double y = i * 5.1 + sin(i * 0.81);
        const double wide = 50.0 + (y < -82 ? 15.0 : (y > 45 ? 33.0 : 0.0));
        g.globalAlpha(0.043);
        g.setStroke(i % 2 == 0 ? 0x381509 : 0xFFF1A2, 2.6 + sin(i * 3.5));
        g.beginPath();
        g.moveTo(-wide, y - 2.6);
        g.bezierCurveTo(-wide * 0.3, y - 5, wide * 0.3, y + 7, wide, y + 3.1);
        g.stroke();
    }
    g.globalAlpha(0.28);
    g.radialGradient(-44, -92, 2, 64, 0xFFE5A7, 0x86350F);
    g.fillEllipse(-42, -100, 26, 47);
    g.restore();

    for (int side = -1; side <= 1; side += 2) {
        g.save();
        g.scale(side, 1);
        g.save();
        g.translate(0, 1.3);
        soundHole(g, 0xF0A24B);
        g.restore();
        soundHole(g, 0x29100A);
        g.restore();
    }
}

void fittings(Canvas& g) {
    g.save();
    g.fillStyle(0x351608);
    g.globalAlpha(0.32);
    g.fillRoundRect(-15, -238, 47, 186, 3);
    g.restore();
    g.linearGradient(-22, 0, 23, 0, 0x3F3429, 0x100E0C);
    g.beginPath();
    g.moveTo(-15, -270);
    g.lineTo(-22, -63);
    g.quadraticCurveTo(0, -67, 22, -63);
    g.lineTo(15, -270);
    g.closePath();
    g.fill();
    g.setStroke(0x160F0B, 1.3);
    g.stroke();
    g.setStroke(0x847561, 0.8);
    g.strokeLine(-14, -237, -20, -65);

    g.linearGradient(-25, 64, 20, 160, 0x453424, 0x110D0B);
    g.beginPath();
    g.moveTo(-24, 69);
    g.quadraticCurveTo(0, 56, 24, 69);
    g.bezierCurveTo(20, 99, 8, 122, 10, 174);
    g.lineTo(-10, 174);
    g.bezierCurveTo(-8, 122, -20, 99, -24, 69);
    g.fill();
    g.setStroke(0x190F0A, 2);
    g.stroke();
    g.setStroke(0xBC8953, 1.2);
    g.strokeLine(-21, 73, 21, 73);

    // Bridge feet, heart and kidneys.
    g.fillStyle(0x7D3816);
    g.fillRoundRect(-27, 2, 57, 16, 5);
    g.linearGradient(0, -3, 0, 17, 0xFFDEA0, 0xDA8B44);
    g.beginPath();
    g.moveTo(-28, 1);
    g.quadraticCurveTo(-4, -9, 28, 1);
    g.lineTo(26, 16);
    g.lineTo(14, 16);
    g.bezierCurveTo(13, 9, -13, 9, -14, 16);
    g.lineTo(-26, 16);
    g.closePath();
    g.fill();
    g.setStroke(0x49200F, 1);
    g.stroke();
    g.fillStyle(0x733012);
    g.fillEllipse(-18.5, 7.3, 4.1, 2.4);
    g.fillEllipse(18.5, 7.3, 4.1, 2.4);
    g.fillCircle(-1.8, 1.8, 2.5);
    g.fillCircle(1.8, 1.8, 2.5);
    g.fillEllipse(0, 4, 2.2, 2.7);

    for (int s = 0; s < 4; ++s) {
        const double x = (s - 1.5) * 9.1;
        const double width = 1.31 - 0.18 * s;
        g.setStroke(0x2E170F, width + 0.78);
        g.strokeLine(x * 0.6 + 0.55, -258, x + 1.0, 75);
        g.setStroke(s == 0 ? 0xE7BC79 : 0xEDE0C1, width);
        g.strokeLine(x * 0.6, -258, x, 75);
        g.fillStyle(0xA88962);
        g.fillCircle(x, 76, 2.5);
        g.fillStyle(0x0D0E0C);
        g.fillCircle(x, 76, 1.5);
    }
}

void bowStick(Canvas& g, double place, double force, double travel) {
    g.save();
    g.translate(0, -98.0 + 83.0 * place);
    g.rotate(-0.13);
    g.translate(119.0 * (force - 0.5) + travel, 0);
    g.save();
    g.globalAlpha(0.37);
    g.fillStyle(0x3A170B);
    g.fillRoundRect(-190, -1, 528, 10, 4);
    g.restore();
    g.linearGradient(0, -5, 0, 1, 0x94633A, 0xFFF1B5);
    g.fillRect(-190, -4.2, 529, 4.8);
    g.setStroke(0xFFE6A8, 0.8);
    g.strokeLine(-189, -3.1, 338, -3.1);
    g.setStroke(0x5B240F, 4.8);
    g.beginPath();
    g.moveTo(-239, -22);
    g.bezierCurveTo(-53, -11, 167, -5, 335, -19);
    g.stroke();
    g.setStroke(0xBD6834, 2.1);
    g.stroke();
    g.setStroke(0xFBBF75, 0.63);
    g.stroke();
    g.fillStyle(0x161210);
    g.fillRoundRect(-220, -23, 52, 22, 3);
    g.setStroke(0xB79565, 1.1);
    g.strokeRoundRect(-220, -23, 52, 22, 3);
    g.fillStyle(0xDBC094);
    g.fillRoundRect(-225, -23, 6, 22, 1);
    g.fillRoundRect(-170, -14, 5.5, 14, 1);
    g.fillCircle(-201, -12, 4);
    g.fillStyle(0x95AEA2);
    g.fillCircle(-201, -12, 2.7);
    g.fillStyle(0x201812);
    g.fillRoundRect(-168, -21, 43, 7, 2);
    g.setStroke(0xD6AC70, 1.2);
    for (int j = 0; j < 18; ++j)
        g.strokeLine(-123 + j * 2.3, -20 + 0.11 * j, -124 + j * 2.3, -15 + 0.11 * j);
    g.restore();
}

void instrumentFace(Canvas& g, int part, bool plucked, double position, double pressure,
                    double travel, bool selected) {
    g.save();
    g.clip(17, 78, 426, 274);
    g.radialGradient(211, 210, 25, 265, 0x3B5745, 0x0B1B18);
    g.fillRect(17, 78, 426, 274);
    g.save();
    g.globalAlpha(0.12);
    g.setStroke(0xADC391, 0.9);
    for (int i = 0; i < 17; ++i) g.strokeCircle(228, 242, 113 + 8 * i);
    g.restore();
    g.save();
    g.translate(225, 241);
    g.rotate(0.226);
    const double size = part <= kViolin ? 1.0 : 1.0 + 0.039 * (part - 1);
    g.scale(1.12 * size, 1.04);
    varnish(g, part == kBass, part >= kCello);
    fittings(g);
    if (plucked) {
        const double y = -112 + 92 * position;
        g.setStroke(0xFFE3A0, 1.1);
        g.strokeCircle(0, y, 9.0 + pressure * 12.0 + abs(travel));
        g.fillStyle(0xFFE7B1);
        g.fillCircle(0, y, 4.0);
    } else {
        bowStick(g, position, pressure, travel);
    }
    g.restore();

    if (selected) {
        g.fillStyle(0x102621);
        g.fillRoundRect(28, 312, 404, 27, 5);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(12);
        g.fillStyle(0xF5E8C8);
        g.fillText(
            format("Dynamics  %.0f %%       Contact  %.0f %%", pressure * 100, position * 100), 230,
            326);
    }
    g.restore();
}

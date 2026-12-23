// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void orbitText(Canvas& g, int i) const {
    const double a = i == 0 ? 45. : 586.;
    const double rate = i == 0 ? hornHz.value() : drumHz.value();
    const double lag = i == 0 ? hornGap.value() : drumGap.value();
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifItalicFont(23.);
    g.fillStyle(hue(i));
    g.fillText(i == 0 ? "Horn" : "Drum", a, 104.);
    digits(g, format("%+.1f RPM", rate * 60.), a + 169., 105., 14., label, TextAlign::Center);
    digits(g, format("%+.3f ms", lag), a + 433., 105., 13., cream, TextAlign::Center);
    caption(g, "R − L", a + 337., 105., 11., bronze, TextAlign::Center);
    line(g, a, 121.5, a + 485., 121.5, 1., 0x6a4e43);
}
void plinth(Canvas& g, int i, double radius, double angleNow, double rate) const {
    g.linearGradient(0., -151., 0., 151., 0x796254, 0x17151a);
    g.fillCircle(0, 0, 151.);
    g.linearGradient(0., -148., 0., 148., 0x100f14, 0x2c262a);
    g.fillCircle(0, 0, 148.);
    g.setStroke(0x514239, 1.);
    g.strokeCircle(0., 0., 141.);
    g.strokeCircle(0., 0., 104.);
    for (int k = 0; k < 60; ++k) {
        const double a = twoPi * k / 60., cs = cos(a), sn = sin(a);
        const bool hour = k % 5 == 0;
        line(g, 141. * sn, -141. * cs, (hour ? 131. : 137.) * sn, -(hour ? 131. : 137.) * cs,
             hour ? 1.8 : 1., hour ? bronze : 0x6f5f57);
    }
    g.fillStyle(edge);
    g.fillCircle(0., 0., 100.);
    g.radialGradient(-12., -23., 28., 131., 0x473335, 0x191419);
    g.fillCircle(0., 0., 97.);
    g.setStroke(0x584346, 1.);
    g.strokeCircle(0., 0., 91.);
    for (int n = 0; n < 4; ++n) {
        const double r = 35. + n * 17.;
        g.setStroke(0x493b3c, 1.);
        g.strokeCircle(0., 0., r);
    }
    const double alpha = rate < 0. ? 1. : -1.;
    const double length = clamp(abs(rate) * .48, 0., 3.1);
    if (length > .005) {
        for (int j = 0; j < 26; ++j) {
            const double a = angleNow - .5 * pi + alpha * length * (j + .5) / 26.;
            g.setStroke(blend(hue(i), 0x36282b, j / 26.), 3.8);
            g.strokeArc(0., 0., radius, a - length * .021, a + length * .021);
        }
    }
}
void bell(Canvas& g, double size, double intensity, int color) const {
    const int tone = blend(0x665047, color, intensity);
    const double r = 19. + size * .17;
    g.linearGradient(-r, 0., r, 0., 0x442d29, tone);
    g.beginPath();
    g.moveTo(-9., 0.);
    g.lineTo(9., 0.);
    g.bezierCurveTo(9., -size * .78, r * .48, -size * .86, r, -size);
    g.lineTo(-r, -size);
    g.bezierCurveTo(-r * .48, -size * .86, -9., -size * .78, -9., 0.);
    g.closePath();
    g.fill();
    g.setStroke(blend(tone, label, .47), 1.6);
    g.stroke();
    line(g, -5., -12., -5., -size * .72, 1.5, blend(tone, label, .45));
    panel(g, -r - 1., -size - 5., 2. * r + 2., 9., 3., tone);
    panel(g, -r + 2., -size - 3., 2. * r - 4., 4., 2., edge);
    g.fillStyle(blend(black, color, intensity * .68));
    g.fillEllipse(0., -size - 1., r - 5., 1.9);
}
void baffle(Canvas& g, double size) const {
    g.linearGradient(-size, -size, size, size, 0x786052, 0x36282b);
    g.fillCircle(0., 0., size);
    g.setStroke(blue, 2.5);
    g.strokeCircle(0., 0., size);
    g.fillStyle(0x2b2728);
    g.beginPath();
    g.arc(0., 0., size - 4., -.5 * pi + .84, 1.5 * pi - .84);
    g.lineTo(0., 0.);
    g.closePath();
    g.fill();
    g.setStroke(0x73594a, 1.3);
    for (int i = 0; i < 5; ++i) {
        const double r = (.43 + i * .112) * size;
        g.strokeArc(0., 0., r, -.5 * pi + .84, 1.5 * pi - .84);
    }
    g.linearGradient(0., 0., 0., -size, 0x1d3437, 0x5fa69f);
    g.beginPath();
    g.moveTo(-12., -7.);
    g.lineTo(-size * .66, -size * .68);
    g.arc(0., 0., size * .95, -.5 * pi - .77, -.5 * pi + .77);
    g.lineTo(12., -7.);
    g.closePath();
    g.fill();
    g.setStroke(blue, 2.);
    g.stroke();
    for (int i = -2; i <= 2; ++i)
        line(g, i * 4., -13., size * i * .239, -size * (.84 - .039 * i * i), 1.4, 0x2b4d4f);
    g.fillStyle(blue);
    g.fillCircle(0., -size + 1., 4.5);
}
void receiver(Canvas& g, int side, double r, double a, bool hot) const {
    g.save();
    g.rotate(a);
    const int shade = hot ? signal : label;
    g.fillStyle(black);
    g.fillRoundRect(-9., -r - 12., 18., 27., 6.);
    g.linearGradient(-7., 0., 7., 0., 0x9b8066, shade);
    g.fillRoundRect(-7., -r - 11., 14., 24., 4.);
    panel(g, -5.5, -r - 9., 11., 13., 2., edge);
    caption(g, side == 0 ? "L" : "R", 0., -r - 2., 10., shade, TextAlign::Center);
    for (int j = 0; j < 3; ++j) line(g, -5., -r + 6. + 2. * j, 5., -r + 6. + 2. * j, 1., brown);
    g.restore();
}
void machine(Canvas& g, int i) const {
    const bool hot = hover == 31 + i || grab == 31 + i, edit = hover == 33 + i || grab == 33 + i;
    const double mark = control(10 + 6 * i).value() * pi / 180.;
    const double speedNow = i == 0 ? hornHz.value() : drumHz.value();
    const double deg = running.get() ? (i == 0 ? hornHead.value() : drumHead.value())
                                     : control(10 + 6 * i).value();
    const double now = deg * pi / 180., rad = sweepSize(control(9 + 6 * i).value());
    const double span = angle * pi / 360., range = micSpan(distance);
    g.save();
    g.translate(axle(i), pivot);
    plinth(g, i, rad, now, speedNow);
    g.setStroke(hot ? signal : 0x867364, hot ? 2.4 : 1.5);
    g.strokeArc(0., 0., range, -pi, 0.);
    const double target = edit ? mark : now;
    for (int side = 0; side < 2; ++side) {
        const double a = side == 0 ? -span : span;
        const double length =
            hypot(range * sin(a) - rad * sin(target), range * cos(a) - rad * cos(target));
        line(g, rad * sin(target), -rad * cos(target), range * sin(a), -range * cos(a),
             hot ? 1.75 : 1., blend(0x4e4443, hue(i), clamp(1.15 - length / 194., .12, .85)));
    }
    g.save();
    g.rotate(now);
    if (i == 0) {
        bell(g, rad, 1., red);
        g.rotate(pi);
        bell(g, rad, twin, red);
    } else
        baffle(g, rad);
    g.restore();
    g.radialGradient(-4., -6., 2., 23., 0xecdec8, 0x483d3a);
    g.fillCircle(0., 0., 16.);
    g.fillStyle(black);
    g.fillCircle(0., 0., 9.);
    screw(g, 0., 0., now + .8);
    g.save();
    g.rotate(mark);
    g.fillStyle(hue(i));
    g.beginPath();
    g.moveTo(-5., -102.);
    g.lineTo(5., -102.);
    g.lineTo(0., -93.);
    g.closePath();
    g.fill();
    if (edit) {
        g.setStroke(label, 1.3);
        g.strokeCircle(0., 0., rad);
        g.fillStyle(edge);
        g.fillCircle(0., -rad, 7.);
        g.setStroke(hue(i), 2.);
        g.strokeCircle(0., -rad, 6.);
        line(g, 0., -rad, 0., -92., 1., label);
    }
    g.restore();
    receiver(g, 0, range, -span, hot);
    if (span > .024) receiver(g, 1, range, span, hot);
    g.restore();
}

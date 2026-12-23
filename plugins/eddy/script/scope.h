// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void star(Canvas& g, double x, double y, double r, int color) const {
    dot(g, x, y, r, deep);
    ring(g, x, y, r - 1., color, 1.65);
    dot(g, x, y, 2., color);
}
void blob(Canvas& g, double x, double y, int color, double r) const {
    g.save();
    for (int j = 7; j > 0; --j) {
        g.globalAlpha(.025 + .012 * (7 - j));
        dot(g, x, y, r * (1. + .48 * j), color);
    }
    g.restore();
    dot(g, x, y, r + 1.6, deep);
    dot(g, x, y, r, color);
    dot(g, x - r * .24, y - r * .21, r * .43, light);
}
void pane(Canvas& g) const {
    panelFill(g, 20, 74, 446, 458, 16, well);
    g.radialGradient(cx, cy, 0, 250, 0x232238, 0x131220);
    g.fillRoundRect(22, 76, 442, 454, 15);
    g.setStroke(0x302d44, 1);
    g.strokeRoundRect(20, 74, 446, 458, 16);
    for (int x = -10; x <= 10; ++x)
        for (int y = -10; y <= 10; ++y) {
            if (x == 0 || y == 0) continue;
            const bool strongDot = x % 5 == 0 && y % 5 == 0;
            dot(g, coordX(.1 * x), coordY(.1 * y), strongDot ? 1.55 : .85,
                strongDot ? 0x544967 : 0x39364d);
        }
    for (int i = 1; i <= 4; ++i) ring(g, cx, cy, .25 * i * radius, 0x3d3750, i == 4 ? 1.5 : .85);
    line(g, 42, cy, 444, cy, 1, 0x665679);
    line(g, cx, 119, cx, 483, 1, 0x665679);
    for (int i = 0; i < 48; ++i) {
        const double a = i * twoPi / 48;
        const double d = radius + (i % 4 == 0 ? 8. : 3.);
        line(g, cx + (radius + 1) * sin(a), cy - (radius + 1) * cos(a), cx + d * sin(a),
             cy - d * cos(a), 1., i % 4 == 0 ? dim : hair);
    }
    digits(g, "L", 443, cy - 14, 12, xInk, TextAlign::Center);
    digits(g, "R", cx + 16, 115, 12, yInk, TextAlign::Center);
    caption(g, "STEREO PATH", 38, 96, 11.75, light, TextAlign::Left);
    const int hotKnot = nearby >= 0 ? nearby : selected;
    if (hotKnot >= 0 && held != 51) {
        digits(g, format("%02d ", hotKnot + 1), 300, 96, 12, light, TextAlign::Left);
        digits(g, format("%+.0f%%", curve.x[hotKnot] * 100), 385, 96, 12, xInk, TextAlign::Right);
        digits(g, format("%+.0f%%", curve.y[hotKnot] * 100), 447, 96, 12, yInk, TextAlign::Right);
        line(g, coordX(curve.x[hotKnot]), cy, coordX(curve.x[hotKnot]), coordY(curve.y[hotKnot]),
             1.3, yInk);
        line(g, cx, coordY(curve.y[hotKnot]), coordX(curve.x[hotKnot]), coordY(curve.y[hotKnot]),
             1.3, xInk);
    } else {
        digits(g, "HORIZ  L", 365, 96, 11, xInk, TextAlign::Right);
        digits(g, "VERT  R", 447, 96, 11, yInk, TextAlign::Right);
    }
}
void pathView(Canvas& g) const {
    pane(g);
    g.save();
    g.lineJoin(LineJoin::Round);
    g.lineCap(LineCap::Round);
    for (int j = 0; j < 2; ++j) {
        g.beginPath();
        g.moveTo(coordX(curve.x[0]), coordY(curve.y[0]));
        for (int i = 1; i <= 240; ++i) {
            const double p = i / 240.;
            g.lineTo(coordX(curve.pos(p, 0)), coordY(curve.pos(p, 1)));
        }
        g.closePath();
        g.globalAlpha(held == 51 ? .22 : j == 0 ? .09 : 1.);
        g.setStroke(j == 0 ? purple : 0x9a90be, j == 0 ? 10. : 2.35);
        g.stroke();
    }
    g.globalAlpha(held == 51 ? .24 : 1.);
    for (int j = 0; j < points; ++j) {
        const double x = coordX(curve.x[j]), y = coordY(curve.y[j]);
        const bool hot = j == selected || j == nearby;
        const int color = hot ? gold : j == 0 ? light : pale;
        star(g, x, y, hot ? 9. : 6.5, color);
        if (hot) ring(g, x, y, 11.35, gold, .85);
        if (j == 0 || hot) {
            const double dx = x >= cx ? -11. : 11., dy = y >= cy ? -15. : 15.;
            digits(g, format("%02d", j + 1), x + dx, y + dy, 10.5, color,
                   dx > 0 ? TextAlign::Left : TextAlign::Right);
        }
    }
    if (held == 51) {
        g.globalAlpha(1.);
        g.setStroke(gold, 2.5);
        g.beginPath();
        for (int j = 0; j < sketch.n; ++j) {
            if (j == 0)
                g.moveTo(coordX(sketch.u[j]), coordY(sketch.v[j]));
            else
                g.lineTo(coordX(sketch.u[j]), coordY(sketch.v[j]));
        }
        g.stroke();
        if (sketch.n > 1)
            line(g, coordX(sketch.u[0]), coordY(sketch.v[0]), coordX(sketch.u[sketch.n - 1]),
                 coordY(sketch.v[sketch.n - 1]), 1.25, dim);
    } else {
        const int n = mode.index() == 0 ? voices.index() : 1;
        for (int j = n - 1; j >= 0; --j) {
            const double p = voicePosition(j);
            const int color = j == 0   ? xInk
                              : j == 1 ? yInk
                              : j == 2 ? gold
                              : j == 3 ? purple
                                       : light;
            const double extent = .61 / n;
            for (int k = 36; k > 0; --k) {
                const double t = p - k * extent / 36., u = t + extent / 36.;
                line(g, coordX(curve.pos(t, 0)), coordY(curve.pos(t, 1)), coordX(curve.pos(u, 0)),
                     coordY(curve.pos(u, 1)), 3.7 - k * .056, blend(color, 0x9a90be, .027 * k));
            }
            blob(g, coordX(curve.pos(p, 0)), coordY(curve.pos(p, 1)), color, j == 0 ? 6.2 : 4.8);
        }
    }
    g.restore();
    if (selected >= 0)
        digits(g, format("KNOT   %02d / 12", selected + 1), 39, 506, 11.5, gold, TextAlign::Left);
    else
        digits(g, "12 KNOTS", 39, 506, 11.5, dim, TextAlign::Left);
}

void waves(Canvas& g) const {
    panelFill(g, 482, 74, 578, 151, 13, well);
    for (int j = 0; j <= points; ++j) {
        const double x = waveX + waveW * j / points;
        line(g, x, 85, x, 201, 1, j % 3 == 0 ? hair : 0x2c293d);
    }
    for (int c = 0; c < 2; ++c) {
        const double y = laneY(c);
        const int color = c == 0 ? xInk : yInk;
        line(g, waveX, y, waveX + waveW, y, 1, 0x45405b);
        caption(g, c == 0 ? "L" : "R", 505, y, 15, color, TextAlign::Center);
        g.beginPath();
        for (int j = 0; j <= 240; ++j) {
            const double u = j / 240., v = y - swingY * curve.pos(u, c);
            if (j == 0)
                g.moveTo(waveX, v);
            else
                g.lineTo(waveX + u * waveW, v);
        }
        g.setStroke(color, 2.05);
        g.stroke();
        for (int j = 0; j <= points; ++j) {
            const double u = j * 1. / points;
            const bool lit = j % points == nearby || j % points == selected;
            const double x = waveX + waveW * u, v = y - swingY * curve.pos(u, c);
            dot(g, x, v, lit ? 5.25 : 3.65, lit ? gold : color);
            dot(g, x, v, 1.9, well);
        }
    }
    const int n = mode.index() == 0 ? voices.index() : 1;
    for (int j = n - 1; j >= 0; --j) {
        const double p = voicePosition(j), x = waveX + (p - floor(p)) * waveW;
        line(g, x, 82, x, 202, j == 0 ? 1.5 : 1, j == 0 ? light : pale);
        for (int c = 0; c < 2; ++c) {
            const double y = laneY(c) - swingY * curve.pos(p, c);
            dot(g, x, y, j == 0 ? 5. : 3.75, well);
            dot(g, x, y, j == 0 ? 3.9 : 2.65, j == 0 ? light : pale);
        }
    }
    for (int i = 0; i <= 4; ++i)
        digits(g, format("%d°", i * 90), waveX + waveW * i * .25, 213, 10.5,
               held == 54 ? gold : pale, TextAlign::Center);
    dot(g, waveX + start * waveW / 360., 201., 3.2, gold);
}

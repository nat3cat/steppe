// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void driver(Canvas& g) const {
    const double cy = axisY;
    const double step = clamp(10. * travel[(pointerAt.get() - 1) & 511], -10., 10.);
    g.save();
    g.translate(0, cy);
    g.scale(1., scaleY / 76.);
    g.linearGradient(0, -57, 0, 55, 0x726b5f, 0x2f3232);
    g.fillRoundRect(42, -57, 41, 114, 4);
    for (int j = 0; j < 8; ++j) line(g, 46 + j * 4.5, -55, 46 + j * 4.5, 55, 1., 0x383c3a);
    slab(g, 81, -59, 13, 118, 1, 0xa9a396);
    slab(g, 55, -19, 70, 38, 3, 0x282b2a);
    for (int j = 0; j < 2; ++j) {
        const double s = j == 0 ? -1. : 1.;
        line(g, 86, s * 47, 155, s * 86, 6, 0x726b5b);
        line(g, 87, s * 45, 155, s * 84, 2, 0xb1a68c);
        slab(g, 143, s * 87 - 8, 34, 16, 3, 0x766851);
        slab(g, 162, s * 87 - 6, 18, 12, 2, 0xc2ad88);
        g.setStroke(0x827867, 2.);
        g.beginPath();
        g.moveTo(94., s * 43);
        for (int k = 0; k < 5; ++k) {
            const double u = (k + 1) * .2;
            g.lineTo(94 + u * (30 + step), s * (43. - 19. * u + (k % 2 == 0 ? -2.5 : 2.5)));
        }
        g.stroke();
        g.fillStyle(s < 0. ? 0x9f9580 : 0x6c685b);
        g.beginPath();
        g.moveTo(118 + step, 24 * s);
        g.bezierCurveTo(137 + step, 32 * s, 152 + step, 59 * s, 166, 71 * s);
        g.lineTo(172, 67 * s);
        g.bezierCurveTo(157 + step, 57 * s, 144 + step, 33 * s, 134 + step, 23 * s);
        g.closePath();
        g.fill();
        line(g, 84 + step, s * 23, 135 + step, s * 23, 4, 0xd3b488);
        for (int k = 0; k < 11; ++k)
            line(g, 89 + step + 2 * k, s * 23, 89 + step + 2 * k, s * 29, 1.3, 0xff9752);
        g.setStroke(0xb4a68a, 4);
        g.beginPath();
        g.moveTo(168, 69 * s);
        g.bezierCurveTo(180, 72 * s, 178, 79 * s, 166, 82 * s);
        g.stroke();
    }
    g.linearGradient(121 + step, -23, 157 + step, 18, 0xb4a88f, 0x5c6158);
    g.beginPath();
    g.moveTo(126 + step, -23);
    g.bezierCurveTo(159 + step, -22, 159 + step, 22, 126 + step, 23);
    g.closePath();
    g.fill();
    g.restore();
    for (int j = 0; j < 43; ++j) {
        const double y = cy - 84 + 4. * j;
        line(g, 181., y, 185., y + 2, 1, 0x647071);
        line(g, 185., y + 2, 189., y, 1, 0x647071);
    }
}

void rays(Canvas& g, int mic) const {
    const double x = atX(mic), y = atY(mic), side = axisFor(mic);
    const int ink = inkFor(mic);
    for (int j = 0; j < 9; ++j) {
        const double v = side * 15.5 * (j - 4);
        const int c = blend(well, ink, (.095 + .11 * (chosen == mic)) * (1. - abs(j - 4) * .08));
        line(g, 146 + abs(v) * .31, axisY + v, x, y, 1., c);
    }
}
void cable(Canvas& g, int mic) const {
    const double x = atX(mic), y = atY(mic), u = cos(angleRad(mic)), v = sin(angleRad(mic));
    const double length = 64. * lengthScale(mic);
    const double tipY = y + length * v;
    const double midY = clamp(tipY + 43. * v, 292., 491.);
    g.setStroke(blend(well, inkFor(mic), .36), 2.2);
    g.beginPath();
    g.moveTo(x + length * u, tipY);
    g.bezierCurveTo(x + (length + 44.) * u, midY, 596, axisY + axisFor(mic) * 43., 674,
                    axisY + axisFor(mic) * 38.);
    g.stroke();
}
void capsule(Canvas& g, int mic) const {
    const int kind = control(micId(mic)).index();
    const double angle = angleRad(mic), x = atX(mic), y = atY(mic);
    const int ink = inkFor(mic);
    const int id = mic + 37;
    const bool over =
        hover == id || hover == id + 2 || grab == id || grab == id + 2 || chosen == mic;
    const double dist = kind == 2 ? 6. : kind == 1 ? 10. : 11.;
    g.save();
    g.translate(x, y);
    g.rotate(angle);
    const double scale = lengthScale(mic);
    g.scale(scale, 1.);
    slab(g, 30, -5, 35, 10, 3, 0x615e56);
    slab(g, 55, -6, 10, 12, 2, 0x444745);
    line(g, 65, -4, 65, 4, 2, ink);
    g.linearGradient(0, -dist, 0, dist, over ? 0xe3dcc9 : 0xafa99b, 0x383c3b);
    if (kind == 0) {
        g.beginPath();
        g.moveTo(9, -10);
        g.lineTo(55, -6);
        g.lineTo(55, 6);
        g.lineTo(9, 10);
        g.closePath();
        g.fill();
    } else
        g.fillRoundRect(6, -dist + 1, 49, dist * 2 - 2, 1.8);
    g.fillStyle(ink);
    g.fillRoundRect(-9, -dist, 29, dist * 2, kind == 2 ? 1. : kind == 1 ? 3. : 8.);
    for (int j = 0; j < 6; ++j)
        line(g, 3 + j * 2.5, -dist + 1.8, 3 + j * 2.5, dist - 1.8, 1.4, blend(well, ink, .25));
    g.scale(1. / scale, 1.);
    disk(g, 0, 0, 10.6, ink);
    caption(g, mic ? "B" : "A", 0, 0, 13., well, TextAlign::Center);
    if (over) {
        g.setStroke(ink, 1.2);
        g.strokeCircle(0, 0, 14.7);
    }
    if (scale > .58) line(g, 23 * scale, -dist + 2., 23 * scale, dist - 2., 2, 0x302f2b);
    disk(g, 48 * scale, 0, 4.8, ink);
    disk(g, 48 * scale, 0, 2., charcoal);
    g.restore();
}

void mapRoom(Canvas& g) const {
    const Region& b = face.box[31];
    slab(g, b.x, b.y, b.w, b.h, 6, well);
    g.save();
    g.clip(b.x, b.y, b.w, b.h);
    const Array<double, 6> marks = {.012, .025, .05, .1, .2, .4};
    for (int j = 0; j < 7; ++j) {
        const double v = j == 6 ? .8 : marks[j];
        const double x = distanceX(v);
        line(g, x, 303., x, 500., 1., 0x22292b);
        digits(g,
               j == 0   ? "1.2"
               : j == 1 ? "2.5"
                        : format("%.0f", v * 100.),
               x, 515., 11.5, mute, TextAlign::Center);
    }
    for (int j = -4; j <= 4; ++j) {
        const double y = axisY + j * .25 * scaleY;
        line(g, 193., y, 650., y, 1., j == 0 ? iron : abs(j) == 4 ? coat : 0x1f2527);
        if (j == 0 || abs(j) == 4)
            digits(g, j == 0 ? "CAP" : "RIM", 640., y - 9., 10.7, mute, TextAlign::Right);
    }
    for (int i = 0; i < 2; ++i) rays(g, i);
    g.save();
    g.clip(20, 282, 652, 217);
    cable(g, 0);
    cable(g, 1);
    g.restore();
    driver(g);
    if (chosen == 0) {
        capsule(g, 1);
        capsule(g, 0);
    } else {
        capsule(g, 0);
        capsule(g, 1);
    }
    const double t = (plot.geometry.right.centre - plot.geometry.left.centre) / .343;
    digits(g, align.on() ? "ALIGNED" : format("B−A  %+.2f ms", t), 39, 515., 11.5,
           align.on() ? straw : mute, TextAlign::Left);
    digits(g, "cm", 620., 515., 12., cream, TextAlign::Left);
    g.restore();
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void panel(Canvas& g, double a, double b, double w, double h, double r, int color) const {
    g.fillStyle(color);
    g.fillRoundRect(a, b, w, h, r);
}
void trim(Canvas& g, double a, double b, double w, double h, double r, int color) const {
    g.setStroke(color, 1.);
    g.strokeRoundRect(a + .5, b + .5, w - 1., h - 1., r);
}
void screw(Canvas& g, double a, double b, double turn) const {
    g.save();
    g.translate(a, b);
    g.rotate(turn);
    g.linearGradient(-4., -4., 5., 5., 0xe5cfac, 0x675449);
    g.fillCircle(0, 0, 4.6);
    line(g, -3.3, .0, 3.3, .0, 1.34, edge);
    g.restore();
}
void shell(Canvas& g) const {
    g.linearGradient(0., 0., 0., 665., 0x733c2d, wood);
    g.fillRect(0., 0., 1128., 664.);
    for (int i = 0; i < 130; ++i) {
        const double b = 2. + i * 5., a = cos(i * 1789.232);
        g.globalAlpha(.17 + .12 * sin(i));
        g.setStroke(a < 0. ? 0xbd7146 : 0x36141a, 1.25 + a * .7);
        g.beginPath();
        g.moveTo(0., b + 2. * a);
        g.bezierCurveTo(467., b + 24. * a, 706., b - 17. * a, 1128., b);
        g.stroke();
    }
    g.globalAlpha(1.);
    panel(g, 11., 77., 1106., 404., 9., 0x20191c);
    panel(g, 13., 79., 1102., 400., 8., face);
    trim(g, 15., 81., 1098., 396., 7., 0x695146);
    line(g, 564., 93., 564., 464., 1., 0x554243);
    g.linearGradient(0., 489., 0., 652., 0x463636, 0x271f22);
    g.fillRoundRect(11., 489., 1106., 163., 8.);
    trim(g, 11., 489., 1106., 163., 8., 0x917258);
    line(g, 19., 491.5, 1108., 491.5, .95, 0x69503e);
    line(g, 25., 627.5, 1103., 627.5, 1., 0x5b4642);
    screw(g, 24., 91., .36);
    screw(g, 1104., 91., -.85);
    screw(g, 24., 640., 1.24);
    screw(g, 1104., 640., .7);
}
void brand(Canvas& g) const {
    g.save();
    g.translate(47., 37.);
    for (int i = 0; i < 5; ++i) {
        g.rotate(twoPi / 5.);
        g.setStroke(i == 0 ? signal : cream, 2.6);
        g.beginPath();
        g.moveTo(0., -4.);
        g.bezierCurveTo(11., -6., 16., -14., 7., -22.);
        g.bezierCurveTo(21., -16., 22., -4., 8., 5.);
        g.stroke();
    }
    g.fillStyle(signal);
    g.fillCircle(0., 0., 3.);
    g.restore();
    g.serifItalicFont(36.);
    g.fillStyle(label);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Whorl", 85., 36.);
    g.setStroke(hover == 30 ? label : bronze, 1.5);
    g.strokeCircle(1092., 36., 15.5);
    caption(g, "?", 1092., 36., 15., label, TextAlign::Center);
}
void switches(Canvas& g, int id) const {
    const double a = switchX(id), b = switchY(id), sw = switchW(id), h = switchH(id);
    const int n = segments(id);
    const double w = sw / n;
    const bool belt = id >= 4;
    const int color = id == 4 ? red : id == 5 ? blue : 0xebbc68;
    panel(g, a - 2., b - 2., sw + 4., h + 5., 6., black);
    if (belt) caption(g, "CLUTCH", a - 48., b + 16., 11.8, bronze, TextAlign::Center);
    const Array<const char*, 4> belts = {"Follow", "Park", "Slow", "Fast"};
    const Array<const char*, 4> turn = {"Oppose", "Pair", "Flip", "Back"};
    const Array<const char*, 3> out = {"Both", "Horn", "Drum"};
    for (int j = 0; j < n; ++j) {
        const double left = a + j * w;
        const bool on = control(id).index() == j, hot = hover == id && sectionAt(id) == j;
        const int hueOn = id == 3 && j > 0 ? hue(j - 1) : color;
        const int bg = on ? hueOn : hot ? 0x72605a : 0x49393a;
        const int fg = on ? brown : cream;
        g.linearGradient(0., b, 0., b + h, blend(bg, label, on ? .15 : .08), bg);
        g.fillRoundRect(left + 1., b, w - 2., h, 3.);
        if (!on) line(g, left + 2., b + h - 2., left + w - 2., b + h - 2., 2.5, 0x36292b);
        const char* text = belt ? belts[j] : id == 2 ? turn[j] : id == 3 ? out[j] : belts[j + 1];
        caption(g, text, left + .5 * w, b + .5 * h + (on ? 1. : -.5) + (id == 2 ? 6. : 0.),
                id == 2 ? 12. : 13.8, fg, TextAlign::Center);
        if (id == 2) {
            for (int k = 0; k < 2; ++k) {
                const bool reverse = k == 0 ? j > 1 : j == 0 || j == 3;
                const double mid = left + .5 * w + (k == 0 ? -9. : 9.);
                const double tip = mid + (reverse ? -1. : 1.) * 5., v = reverse ? 1. : -1.;
                const int tint = on ? brown : hue(k);
                line(g, mid - 5., b + 10., mid + 5., b + 10., 1.4, tint);
                line(g, tip, b + 10., tip + v * 3., b + 7., 1.3, tint);
                line(g, tip, b + 10., tip + v * 3., b + 13., 1.3, tint);
            }
        }
    }
}
void strip(Canvas& g, int i) const {
    const double a = stripX(i);
    const int accent = hue(i);
    const Array<const char*, 7> names = {"Slow", "Fast", "Ramp", "Radius", "Park", "Twin", "Port"};
    for (int j = 0; j < 6; ++j) {
        const int id = 6 + i * 6 + j;
        const double b = stripY(j);
        const bool hot = hover == id || grab == id || focus == id;
        const bool on = control(4 + i).index() - 1 < 0 ? speed.index() == j + 1
                                                       : control(4 + i).index() == j + 2;
        if (hot) panel(g, a, b, 177., 46., 4., 0x493b3b);
        caption(g, names[j == 5 ? j + i : j], a + 7., b + 13., 13.5, j < 2 && on ? accent : cream,
                TextAlign::Left);
        valueAt(g, id, a + 126., b + 13., 12.8, hot ? label : accent);
        const double at = a + 9. + 157. * control(id).normalized();
        line(g, a + 9., b + 32., a + 166., b + 32., 6., black);
        line(g, a + 9., b + 32., at, b + 32., 2.6, accent);
        for (int k = 0; k < 9; ++k) {
            const double px = a + 9. + k * 157. / 8.;
            line(g, px, b + 37., px, k % 4 == 0 ? b + 41. : b + 39., 1., 0x8c7866);
        }
        panel(g, at - 5., b + 24., 10., 15., 2., black);
        panel(g, at - 4., b + 24., 8., 13., 2., hot ? accent : cream);
        line(g, at, b + 25., at, b + 36., 1., brown);
    }
}
void pot(Canvas& g, int i) const {
    const int id = 18 + i;
    const double a = potX(i), b = 558.;
    const bool hot = hover == id || grab == id || focus == id;
    const int c = i < 3 ? 0xff9d6d : i < 6 ? 0xf0ce90 : i < 9 ? 0x84d5cb : 0xf99e93;
    if (i > 0 && i % 3 == 0) line(g, a - 46., 505., a - 46., 613., 1., 0x684c45);
    const Array<const char*, 12> names = {"Input width", "Drive",      "Crossover", "Belt play",
                                          "Beam",        "Mic radius", "Mic angle", "Reflection",
                                          "Wall",        "Balance",    "Mix",       "Output"};
    caption(g, names[i], a, 509., 13., hot ? c : cream, TextAlign::Center);
    g.save();
    g.translate(a, b);
    const double n = control(id).normalized();
    for (int j = 0; j < 13; ++j) {
        const double turn = pi * (j / 12. - .5) * 1.5;
        const double dx = sin(turn), dy = -cos(turn);
        const bool reached = j / 12. <= n;
        line(g, 30. * dx, 30. * dy, (j % 3 ? 33. : 36.) * dx, (j % 3 ? 33. : 36.) * dy,
             j % 3 ? 1.2 : 2., reached ? c : 0x7e6860);
    }
    g.radialGradient(1., 4., 20., 32., 0x1d1414, 0x33282a);
    g.fillCircle(1., 5., 31.5);
    g.linearGradient(0., -29., 0., 26., 0x957866, 0x161318);
    g.fillCircle(0., 0., 27.5);
    g.fillStyle(black);
    g.fillCircle(0., 0., 24.5);
    g.linearGradient(0., -25., 0., 25., 0x62504a, 0x2b2426);
    g.fillCircle(0., 0., 21.5);
    g.rotate((n - .5) * pi * 1.5);
    g.fillStyle(hot ? signal : label);
    g.beginPath();
    g.moveTo(-3.7, -10.);
    g.lineTo(0., -26.5);
    g.lineTo(3.7, -10.);
    g.closePath();
    g.fill();
    line(g, 0., -11., 0., 1., 2.6, hot ? signal : label);
    g.restore();
    if (hot) panel(g, a - 42., 593., 84., 24., 5., 0x1f181b);
    valueAt(g, id, a, 605., 13., hot ? c : pale);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void plate(Canvas& g, double a, double b, double w, double h, double r, int color) const {
    g.fillStyle(color);
    g.fillRoundRect(a, b, w, h, r);
}
void frame(Canvas& g, double a, double b, double w, double h, double r, int color) const {
    g.setStroke(color, 1.);
    g.strokeRoundRect(a + .5, b + .5, w - 1., h - 1., r);
}
void pin(Canvas& g, double a, double b, double t) const {
    g.save();
    g.translate(a, b);
    g.rotate(t);
    g.linearGradient(-4., -4., 3., 4., cream, 0x676652);
    g.fillCircle(0., 0., 3.95);
    line(g, -2.5, 0., 2.5, 0., 1.4, green);
    g.restore();
}
void logo(Canvas& g) const {
    g.save();
    g.translate(49., 38.);
    g.lineCap(LineCap::Round);
    for (int j = 0; j < 3; ++j) {
        const double y0 = 6. * j + 6.;
        g.setStroke(j == 0 ? honey : mint, 2.);
        g.beginPath();
        g.moveTo(-23. + j * 4., y0);
        g.bezierCurveTo(-9., y0 - 7., 3., y0 + 5., 23. - j * 4., y0 - 2.);
        g.stroke();
    }
    g.fillStyle(honey);
    g.fillCircle(11., -8., 8.);
    for (int j = 0; j < 3; ++j) {
        g.save();
        g.translate(-8. + j * 7., -.5);
        g.rotate((j - 1) * .15);
        const double tall = j == 1 ? 26. : j == 0 ? 17. : 14.;
        line(g, 0., .5, 0., -tall, 1.75, mint);
        for (int i = 0; i < 3; ++i) {
            const double z = -tall + i * tall * .19;
            g.setStroke(i == 0 ? cream : mint, 1.65);
            g.beginPath();
            g.moveTo(-3. - i, z + 4. + i);
            g.lineTo(0., z);
            g.lineTo(3. + i, z + 4. + i);
            g.stroke();
        }
        g.restore();
    }
    g.restore();
    g.serifItalicFont(35.);
    g.fillStyle(cream);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Bayou", 82., 33.);
}
void topper(Canvas& g) const {
    g.linearGradient(0., 0., 0., 69., 0x27584f, green);
    g.fillRect(0., 0., 1148., 70.);
    line(g, 0., 67.5, 1148., 67.5, 1., dull);
    logo(g);
    const int mode = routing.index();
    if (mode == 2) {
        caption(g, "A   ·   MIDI 1", 530., 34., 14., honey, TextAlign::Center);
        caption(g, "B   ·   MIDI 2", 683., 34., 14., mint, TextAlign::Center);
    } else {
        const int id = 21 + mode;
        const double v = control(id).normalized(), at = 489. + 244. * v;
        const int col = mode == 0 ? blend(honey, mint, v) : cream;
        const bool hot = selected(id);
        caption(g, mode == 0 ? "A" : "B", 470., 38., 16., light(mode), TextAlign::Center);
        caption(g, mode == 0 ? "B" : "A", 752., 38., 16., light(1 - mode), TextAlign::Center);
        for (int i = 0; i <= 20; ++i) {
            const double a = 489. + 12.2 * i;
            line(g, a, 48., a, i % 5 ? 51. : 54., 1., i % 5 ? dull : steel);
        }
        plate(g, 486., 35., 250., 7., 3., dark);
        if (mode == 0)
            plate(g, 486., 36., at - 484., 5., 2., col);
        else {
            plate(g, 486., 36., at - 484., 5., 2., mint);
            plate(g, at, 36., 735. - at, 5., 2., honey);
        }
        plate(g, at - 7., 30., 14., 17., 3., dark);
        plate(g, at - 5., 29., 10., 16., 2., hot ? cream : col);
        line(g, at, 32., at, 42., 1., bark);
        if (typed.field == id)
            typed.draw(g, 611., 17., 14., cream);
        else if (mode == 0)
            digits(g, format("%d  /  %d", 100 - roundToInt(v * 100.), roundToInt(v * 100.)), 611.,
                   17., 12., col, TextAlign::Center);
        else {
            caption(g, "LAST B KEY", 613., 17., 10.7, steel, TextAlign::Right);
            digits(g, format("%d", splitKey.index()), 638., 17., 13., cream, TextAlign::Center);
            fillNote(g, splitKey.index(), 680., 17.);
        }
    }
    const Array<const char*, 3> options = {"Play", "Build", "Wiring"};
    plate(g, 778., 15., 299., 39., 5., dark);
    for (int j = 0; j < 3; ++j) {
        const double a = 779. + j * 99.;
        const bool lit = page == j;
        if (lit || hover == 56 + j) plate(g, a + 1., 17., 97., 35., 4., lit ? leaf : teal);
        caption(g, options[j], a + 49.5, 34., 14., lit ? green : cream, TextAlign::Center);
    }
    g.setStroke(hover == 55 || guide ? cream : mint, 1.5);
    g.strokeCircle(1113., 34., 15.);
    caption(g, "?", 1113., 34., 15., cream, TextAlign::Center);
}
void switchSet(Canvas& g, int id) const {
    const double a = sectionX(id), b = sectionY(id), h = sectionH(id), w = sectionW(id);
    const int n = positions(id);
    const Array<const char*, 3> route = {"Blend", "Split", "Channels"};
    const Array<const char*, 3> strike = {"Off", "2nd", "3rd"};
    const Array<const char*, 2> style = {"Phrase", "Each"};
    const Array<const char*, 7> scan = {"Off", "V1", "V2", "V3", "C1", "C2", "C3"};
    const Array<const char*, 3> speed = {"Park", "Slow", "Fast"};
    plate(g, a - 2., b - 2., w + 4., h + 6., 4., dark);
    const double ww = w / n;
    for (int i = 0; i < n; ++i) {
        const bool on = control(id).index() == i;
        const bool hot = hover == id && segment(id) == i;
        const int col = id == 54   ? honey
                        : id == 53 ? mint
                        : id == 52 ? leaf
                        : id == 51 ? honey
                                   : 0xeac792;
        const double ax = a + i * ww;
        const double dy = on ? 2. : 0.;
        plate(g, ax + 1., b + 3., ww - 2., h - 1., 3., on ? 0x8e6c37 : 0x0c1815);
        g.linearGradient(0., b + dy, 0., b + h,
                         on    ? blend(col, cream, .25)
                         : hot ? 0x568277
                               : 0x3c5b54,
                         on ? col : green);
        g.fillRoundRect(ax + 1., b + dy, ww - 2., h - 3., 3.);
        line(g, ax + 3., b + dy + .6, ax + ww - 3., b + dy + .6, 1., on ? cream : dull);
        const char* item = id == 50   ? route[i]
                           : id == 51 ? strike[i]
                           : id == 52 ? style[i]
                           : id == 53 ? scan[i]
                                      : speed[i];
        caption(g, item, ax + .5 * ww, b + .5 * h - 1. + dy,
                id == 52   ? 11.4
                : id == 53 ? 12.3
                           : 13.3,
                on ? bark : cream, TextAlign::Center);
    }
}
void rotorMark(Canvas& g, double a, double b, double pos, int color) const {
    g.fillStyle(bark);
    g.fillCircle(a, b, 17.5);
    g.setStroke(dull, 1.);
    g.strokeCircle(a, b, 13.);
    g.setStroke(color, 3.5);
    g.strokeArc(a, b, 11.9, pos * twoPi - .45, pos * twoPi + .45);
    g.fillStyle(color);
    g.fillCircle(a, b, 2.8);
    line(g, a, b, a + cos(twoPi * pos) * 11., b + sin(twoPi * pos) * 11., 1.4, color);
}
void rockerBox(Canvas& g) const {
    g.linearGradient(0., 78., 0., 354., 0x34564b, 0x1c3632);
    g.fillRoundRect(861., 77., 271., 282., 6.);
    frame(g, 862., 78., 269., 280., 6., 0x638776);
    caption(g, "PERCUSSION", 876., 95., 12.1, leaf, TextAlign::Left);
    const bool phrase = relay.index() == 0 && harmonic.index() != 0;
    const double chargeNow = capacitor.value();
    if (!phrase) g.globalAlpha(.45);
    for (int i = 0; i < 18; ++i) {
        const double v = 1. * i / 18.;
        const int col = v < chargeNow ? mint : v < tongue.get() ? copper : 0x0d211e;
        plate(g, 989. + 7.1 * i, 90., 5., 10., 1., col);
    }
    g.globalAlpha(1.);
    switchSet(g, 51);
    switchSet(g, 52);
    line(g, 877., 157.5, 1116., 157.5, 1., 0x4f7061);
    caption(g, "SCANNER", 876., 180., 12.1, leaf, TextAlign::Left);
    const double scan = brush.get();
    for (int j = 0; j < 19; ++j) {
        const double d = abs(j - scan);
        const bool on = d < 1.5 && scanner.index() != 0;
        g.fillStyle(on ? copper : 0x729686);
        g.fillCircle(980. + 7.35 * j, 180., on ? 3.35 : 1.45);
    }
    switchSet(g, 53);
    line(g, 877., 249.5, 1116., 249.5, 1., 0x4e6b5f);
    rotorMark(g, 894., 273., wheelPosition.get(), honey);
    rotorMark(g, 1026., 273., drumPosition.get(), mint);
    digits(g, format("%+.0f", 60. * treble), 944., 269., 15., mint, TextAlign::Center);
    digits(g, format("%+.0f", 60. * bass), 1079., 269., 15., mint, TextAlign::Center);
    caption(g, "HORN RPM", 944., 285., 10., steel, TextAlign::Center);
    caption(g, "DRUM RPM", 1079., 285., 10., steel, TextAlign::Center);
    switchSet(g, 54);
}

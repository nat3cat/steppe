// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void tile(Canvas& g, double a, double b, double w, double h, int color) const {
    g.fillStyle(color);
    g.fillRoundRect(a, b, w, h, 5.);
    if (color == pine) {
        g.setStroke(0x6caf97, 1.15);
        g.strokeRoundRect(a + .5, b + .5, w - 1., h - 1., 5.);
    }
}
void chevron(Canvas& g, double a, double b, int color) const {
    line(g, a - 4., b - 2., a, b + 2., 1.6, color);
    line(g, a, b + 2., a + 4., b - 2., 1.6, color);
}
void bird(Canvas& g) const {
    g.save();
    g.translate(20., 10.);
    g.fillStyle(sprig);
    g.beginPath();
    g.moveTo(0, 5);
    g.lineTo(20, 21);
    g.bezierCurveTo(28, 18, 27, 6, 41, 8);
    g.quadraticCurveTo(48, 9, 49, 14);
    g.lineTo(61, 17);
    g.lineTo(50, 18);
    g.bezierCurveTo(48, 37, 26, 45, 15, 26);
    g.lineTo(3, 23);
    g.lineTo(13, 21);
    g.closePath();
    g.fill();
    g.fillStyle(ink);
    g.fillCircle(42, 13.5, 1.9);
    g.setStroke(casework, 1.5);
    g.beginPath();
    g.moveTo(13, 21);
    g.quadraticCurveTo(31, 35, 35, 21);
    g.stroke();
    line(g, 32, 36, 28, 43, 1.7, sprig);
    line(g, 38, 35, 41, 42, 1.7, sprig);
    line(g, 21, 43, 49, 43, 1.6, sprig);
    g.restore();
}
void header(Canvas& g) const {
    bird(g);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(34.5);
    g.fillStyle(cream);
    g.fillText("Wren", 91., 33.);
    tile(g, 216., 12., 166., 44., menu == 10 || pointed == 10 ? 0x337664 : pine);
    caption(g, course.text(), 231., 34., 15., cream, TextAlign::Left);
    chevron(g, 364., 34., cream);
    tile(g, 390., 12., 170., 44., pointed == 11 || focus == 11 ? hoverTile : 0x253c36);
    if (entry.field == 11)
        entry.draw(g, 475, 34, 15., print);
    else {
        g.fillStyle(print);
        g.boldFont(15.);
        g.align(TextAlign::Left, TextBaseline::Middle);
        fillNote(g, fixed.index(), 401., 34.);
        digits(g, format("%.2f Hz", grid.hz(fixed.index())), 549., 34., 13., sprig,
               TextAlign::Right);
    }
    const Array<const char*, 4> outs = {"Through", "Mute", "Tone", "Blend"};
    for (int i = 0; i < 4; ++i) {
        const double a = 601. + 82.5 * i;
        const bool live = monitor.index() == i;
        tile(g, a, 12., 80.5, 44.,
             live                      ? (i >= 2   ? 0xe59e64
                                          : i == 1 ? 0xa6452b
                                                   : pine)
             : over(a, 12., 82.5, 44.) ? hoverTile
                                       : 0x263e37);
        caption(g, outs[i], a + 40., 34., 13., live ? (i < 2 ? cream : ink) : print,
                TextAlign::Center);
    }
    g.setStroke(guide || over(947., 12., 41., 44.) ? sprig : 0x58786a, 1.4);
    g.strokeCircle(968., 34., 18.);
    caption(g, "?", 968., 34., 17., sprig, TextAlign::Center);
}
void inputs(Canvas& g) const {
    for (int i = 1; i < 10; ++i) {
        const Param& v = setting(i);
        const double a = edge(i), w = edge(i + 1) - a, mid = a + (w - 2.) * .5;
        const bool hot = active(i) && (i == pointed || i == menu || focus == i);
        if (hot) tile(g, a, 453., w - 2., 61., hoverTile);
        if (i > 1 && !hot && i - 1 != pointed) line(g, a - .5, 458., a - .5, 508., 1., 0x395247);
        const int color = active(i) ? print : 0x778a7f;
        const bool choice = menuCount(i) > 0;
        caption(g, v.name(), mid, 469., 12., active(i) ? faint : color, TextAlign::Center);
        if (choice && active(i)) chevron(g, a + w - 17., 495., sprig);
        if (entry.field == i)
            entry.draw(g, mid, 494., 14., sprig);
        else if (choice)
            caption(g, v.text(), mid - (active(i) ? 7. : 0.), 494., 14., color, TextAlign::Center);
        else {
            const char* label = i == 3             ? format("%.0f ms", v.value())
                                : i == 4 || i == 7 ? format("%.1f ct", v.value())
                                : i == 8           ? format("%.2f Hz", v.value())
                                                   : format("%.1f dB", v.value());
            digits(g, label, mid, 494., 14., color, TextAlign::Center);
        }
        if (i == focus || i == menu) line(g, a + 8., 512., a + w - 10., 512., 2., sprig);
    }
}
void courses(Canvas& g) const {
    caption(g, "TARGET", 21., 535., 11.6, faint, TextAlign::Left);
    tile(g, 88., 521., 98., 27.,
         course.index() == 0     ? pine
         : over(88, 521, 98, 27) ? hoverTile
                                 : 0x294238);
    caption(g, "Automatic", 137., 535., 12.5, course.index() == 0 ? cream : print,
            TextAlign::Center);
    if (course.index() < 2) {
        const int k = atKey(x, y);
        if (k) {
            digits(g, format("%d", k), 226., 535., 13., faint, TextAlign::Center);
            fillNote(g, k, 273., 535.);
            digits(g, format("%.3f Hz", grid.hz(k)), 322., 535., 13., sprig, TextAlign::Left);
        } else {
            caption(g, course.index() == 1 ? "Fixed key" : "Click a key to lock", 207., 535., 13.,
                    sprig, TextAlign::Left);
            if (course.index() == 1) fillNote(g, fixed.index(), 281., 535.);
        }
    } else {
        for (int i = 0; i < strings(course.index()); ++i) {
            const int k = stringNote(course.index(), i);
            const double a = 202. + 69. * i;
            const bool hit = k == screen.target;
            tile(g, a, 521., 64., 27., hit ? pine : over(a, 521, 64, 27) ? hoverTile : 0x294238);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.boldFont(13.);
            g.fillStyle(hit ? cream : print);
            fillNote(g, k, a + 32., 535.);
        }
    }
    tile(g, 775., 521., 214., 27., temper ? pine : over(775, 521, 214, 27) ? hoverTile : 0x294238);
    caption(g, temper ? "Return to phase & drift" : "Inspect tuning table", 882., 535., 12.5,
            temper ? cream : print, TextAlign::Center);
}
void keyboard(Canvas& g) const {
    g.fillStyle(ink);
    g.fillRoundRect(18., 551., 972., 72., 4.);
    const int hoverKey = atKey(x, y);
    for (int j = 0; j < 2; ++j) {
        for (int k = 12; k <= 108; ++k) {
            if (sharpKey(k) != (j == 1)) continue;
            const bool hit = screen.target == k || (course.index() == 1 && k == fixed.index());
            const bool sideKey = openString(k);
            const double a = keyboardLeft(k), w = j == 0 ? 16. : 11., h = j == 0 ? 67. : 40.;
            const int key = hit             ? 0xf2a05b
                            : k == hoverKey ? 0x84d9ad
                            : sideKey       ? 0x75b995
                            : j == 0        ? 0x51695f
                                            : ink;
            if (!j && !hit && k != hoverKey && !sideKey)
                g.linearGradient(a, 554., a, 621., 0x405b53, key);
            else
                g.fillStyle(key);
            g.fillRoundRect(a, 554., w, h, 1.75);
            if (k == fixed.index()) {
                g.fillStyle(hit || k == hoverKey || sideKey ? ink : 0xffb673);
                g.fillCircle(a + .5 * w, 554. + h - (k % 12 == 0 ? 21. : 9.), 2.65);
            }
            if (k % 12 == 0) {
                g.align(TextAlign::Center, TextBaseline::Middle);
                g.monoFont(10.);
                g.fillStyle(hit || k == hoverKey || sideKey ? ink : cream);
                fillNote(g, k, a + .5 * w, 611.);
            }
        }
    }
    caption(g, "Drag values  •  Shift for fine motion  •  Click and type", 20., 636., 11.8, faint,
            TextAlign::Left);
    caption(g, "C  Automatic      P  Hold      Z  Fine      T  Tuning      H  Help", 988., 636.,
            11.8, sprig, TextAlign::Right);
}
void sheet(Canvas& g) const {
    const Array<const char*, 12> names = {"C",  "C#", "D",  "Eb", "E",  "F",
                                          "F#", "G",  "Ab", "A",  "Bb", "B"};
    const bool edit = tuning.index() == 4;
    caption(g, edit ? "Offsets in cents" : "Temperament in cents", 42., 285., 13.5, cream,
            TextAlign::Left);
    digits(g, edit ? "A is subtracted from every pitch" : "Relative to A • before octave stretch",
           245., 285., 12.5, smoke, TextAlign::Left);
    caption(g, edit ? "Reset offsets" : "Copy to custom", 901., 285., 13.,
            over(829, 272, 139, 26) ? cream : jade, TextAlign::Center);
    for (int j = 0; j < 12; ++j) {
        const double value = grid.adjust(j) - (edit ? 0. : grid.adjust(69));
        const int id = kFirstTrim + j;
        const double a = 42. + 77. * j;
        const int hue = value > 0. ? clay : value < 0. ? azure : cream;
        tile(g, a, 301., 73., 123., edit && (id == focus || id == pointed) ? rule : 0x152f29);
        caption(g, names[j], a + 36.5, 315., 14., cream, TextAlign::Center);
        const double v = 362. - .69 * value;
        line(g, a + 36.5, 362., a + 36.5, v, 10., hue);
        line(g, a + 5., 362., a + 68., 362., 1., 0x658376);
        if (entry.field == id)
            entry.draw(g, a + 36.5, 410., 13., cream);
        else
            digits(g, format("%+.2f", value), a + 36.5, 410., 12., hue, TextAlign::Center);
    }
}

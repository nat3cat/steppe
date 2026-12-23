// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void dial(Canvas& g, int id, const char* name) const {
    const BoxArea& b = face.box[id];
    const double x = b.mid(), y = b.centre() + .5;
    const double p = control(id).normalized(), a = pi * .772, w = pi * 1.456, t = a + w * p;
    const int color = active(id) ? inkFor(mode.index()) : hair;
    const double zero = id == 14 ? 7.75 / 21.75 : 0.;
    const bool hot = focus == id || hover == id;
    caption(g, name, x, y - 37, 12., active(id) ? light : dim, TextAlign::Center);
    display(g, id, x, y + 37, active(id) ? color : dim, 12.7);
    g.save();
    g.lineCap(LineCap::Round);
    g.beginPath();
    g.arc(x, y, 25, a, a + w);
    g.setStroke(hair, 4.0);
    g.stroke();
    if (abs(p - zero) > .0001) {
        g.beginPath();
        g.arc(x, y, 25, min(t, a + w * zero), max(t, a + w * zero));
        g.setStroke(color, 4.);
        g.stroke();
    }
    g.restore();
    dot(g, x, y + 1, 21.5, deep);
    g.radialGradient(x - 7, y - 10, 1., 34, hot ? 0x84799c : 0x665f81, 0x292537);
    g.fillCircle(x, y, 19.6);
    ring(g, x, y, 19.5, hot ? color : dim, .9);
    line(g, x + 7 * cos(t), y + 7 * sin(t), x + 16 * cos(t), y + 16 * sin(t), 2.55,
         active(id) ? light : dim);
    dot(g, x + 25 * cos(t), y + 25 * sin(t), 3.2, hot ? light : color);
}
void readout(Canvas& g) const {
    const double x = 783, w = 250;
    const double minimum = through.on() ? -8. : .0;
    const double lowLimit = minimum + 4000. / max(8000., shownRate.get());
    const double middle = x - minimum * w / (22. - minimum);
    const double leftStop = x + w * (max(lowLimit, offset - span) - minimum) / (22. - minimum);
    const double rightStop = x + w * (max(lowLimit, offset + span) - minimum) / (22. - minimum);
    digits(g,
           format("%.2f  to  %.2f ms", max(lowLimit, offset - span), max(lowLimit, offset + span)),
           x + w * .5, 385, 12, light, TextAlign::Center);
    line(g, middle, 397, middle, 429, 1.4, light);
    for (int j = 0; j < 2; ++j) {
        const double y = 407 + 13 * j;
        line(g, x, y, x + w, y, 2., hair);
        line(g, leftStop, y, rightStop, y, 3.4, dim);
        const double at = shownCoordinate(j);
        const double position =
            x + w * (max(lowLimit, offset + span * at) - minimum) / (22. - minimum);
        dot(g, position, y, 5.5, inkFor(j));
    }
    const bool limited = offset - span < lowLimit;
    digits(g,
           limited        ? "Short end limited"
           : through.on() ? "Dry at 0 ms"
                          : "Live",
           x + w * .5, 446, 11, limited ? gold : pale, TextAlign::Center);
}
void modes(Canvas& g) const {
    panelFill(g, 482, 361, 578, 104, 10, well);
    if (mode.index() == 0) {
        dial(g, 10, "Time");
        dial(g, 11, "Travel");
        dial(g, 12, "Voices");
        dial(g, 13, "Fan");
    } else if (mode.index() == 1) {
        dial(g, 14, "Offset");
        dial(g, 15, "Reach");
        readout(g);
    } else if (mode.index() == 2) {
        dial(g, 17, "Centre");
        dial(g, 18, "Sweep");
        dial(g, 19, "Notches");
        dial(g, 20, "Spacing");
    } else {
        dial(g, 22, "Amount");
        switches(g, 21);
        for (int k = 0; k < 2; ++k) {
            const double v = shownCoordinate(k);
            const double x = 943 + k * 49;
            line(g, x, 383, x, 443, 5.5, hair);
            dot(g, x, 413 - 30 * v, 6., inkFor(k));
            digits(g, k == 0 ? "L" : "R", x + 15, 413, 11.5, inkFor(k), TextAlign::Left);
        }
    }
    if (mode.index() != 3) {
        field(g, 23, "Feedback", yInk);
        field(g, 24, "Turn", yInk);
        field(g, 25, "Damping", yInk);
    } else {
        caption(g,
                action.index() == 0   ? "Gain follows each channel"
                : action.index() == 1 ? "Pan turns the stereo pair"
                                      : "Bipolar reverses polarity",
                494, 493, 13., gold, TextAlign::Left);
        digits(g,
               action.index() == 0   ? "At full Amount each side goes from mute to unity"
               : action.index() == 1 ? "Opposite coordinates give the widest motion"
                                     : "Use with a dense source for fast amplitude changes",
               494, 517, 11., pale, TextAlign::Left);
    }
    field(g, 26, "Low cut", gold);
}
void blendControl(Canvas& g) const {
    const BoxArea& b = face.box[28];
    const int color = inkFor(mode.index());
    panelFill(g, b.x, b.y, b.w, b.h, 7, hover == 28 || focus == 28 ? high : panel);
    const double a = b.x + 18, z = b.x + b.w - 18, y = b.y + 43;
    caption(g, "Dry", a, b.y + 17, 11.5, pale, TextAlign::Left);
    caption(g, "Wet", z, b.y + 17, 11.5, pale, TextAlign::Right);
    display(g, 28, b.mid(), b.y + 17, light, 15.);
    line(g, a, y, z, y, 6., deep);
    const double x = lerp(a, z, mix.value());
    line(g, a, y, x, y, 6., color);
    line(g, b.mid(), y - 8, b.mid(), y + 8, 1., pale);
    panelFill(g, x - 6.7, y - 10, 13.4, 20, 4, light);
    line(g, x, y - 5, x, y + 5, 1.3, deep);
    if (focus == 28) {
        g.setStroke(color, 1.3);
        g.strokeRoundRect(b.x + .7, b.y + .7, b.w - 1.4, b.h - 1.4, 6);
    }
}
void headerAndPanel(Canvas& g) const {
    switches(g, 1);
    button(g, 16, through.on() ? "Through   +8 ms" : "Through   Off", through.on(), yInk);
    button(g, 30, guide ? "Close" : "Guide", guide, gold);
    field(g, 2, "Cycle", xInk);
    field(g, 3, "Rate", xInk);
    field(g, 4, "Start", xInk);
    field(g, 5, "Separation", xInk);
    field(g, 6, "Drift", xInk);
    switches(g, 7);
    field(g, 8, "Push", purple);
    field(g, 9, "Settle", purple);
    const bool missing = source.index() == 2 && !keyIn.get();
    const double delta = envelopeView.get();
    caption(g, "FOLLOW", 1004, 316, 10.75, pale, TextAlign::Center);
    if (missing)
        digits(g, "No key", 1004, 338, 11.5, yInk, TextAlign::Center);
    else {
        line(g, 959, 338, 1048, 338, 3.5, hair);
        line(g, 959, 338, 959. + 89. * delta, 338, 3.5, purple);
    }
    modes(g);
    button(g, 27, "Invert", invert.on(), yInk);
    if (mode.index() == 0) button(g, 40, "Power", power.on(), xInk);
    blendControl(g);
    field(g, 29, "Output", xInk);
}
void draw(Canvas& g) {
    face.place(mode.index());
    curve.build(path);
    background(g);
    headerAndPanel(g);
    waves(g);
    if (guide)
        cheatsheet(g);
    else {
        pathView(g);
        button(g, 37, "Swap", false, light);
        button(g, 38, "Reverse", false, light);
        button(g, 39, "Reset", false, light);
    }
    shapes(g);
    if (menu >= 0) divisionMenu(g);
    hint(g);
    digits(g, guide ? "H   Close" : "H   Guide", 1058, 634, 11.5, gold, TextAlign::Right);
}

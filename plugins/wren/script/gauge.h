// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void rim(Canvas& g, double a, double b, double r, double w, int colour) const {
    g.setStroke(colour, w);
    g.strokeArc(dialX, dialY, r, a - .25 * twoPi, b - .25 * twoPi);
}
double extent() const { return narrow ? 10. : 50.; }
void gauge(Canvas& g) const {
    const int lit = screen.color(window);
    const double band = sweep * min(1., window / extent());
    const double point = sweep * clamp(screen.error / extent(), -1., 1.);
    rim(g, -sweep, sweep, radius - 3., 4., rule);
    rim(g, -band, band, radius - 3., 6., lit == jade ? jade : 0x57795a);
    if (screen.valid() && abs(point) > band) {
        rim(g, min(0., point), max(0., point), radius - 3., 4., lit);
    }
    const int ticks = narrow ? 20 : 50;
    for (int i = -ticks; i <= ticks; ++i) {
        const double a = sweep * i / ticks;
        const bool label = imod(i, narrow ? 4 : 10) == 0;
        const bool longer = label || imod(i, narrow ? 2 : 5) == 0;
        const double r = radius + (label ? 17. : longer ? 12. : 7.);
        const double sx = sin(a), cy = cos(a);
        line(g, dialX + (radius + 3.) * sx, dialY - (radius + 3.) * cy, dialX + r * sx,
             dialY - r * cy, label ? 1.9 : 1.,
             i == 0   ? jade
             : longer ? cream
                      : 0x708980);
        if (label) {
            const int c = roundToInt(i * extent() / ticks);
            digits(g, c == 0 ? "0" : format("%+d", c), dialX + (radius + 30.) * sx,
                   dialY - (radius + 30.) * cy, 12., i == 0 ? jade : smoke, TextAlign::Center);
        }
    }
    if (screen.valid()) {
        const double sx = sin(point), cy = cos(point);
        const double a = dialX + sx * (radius - 3.), b = dialY - cy * (radius - 3.);
        g.radialGradient(a, b, 1., 19., lit, well);
        g.globalAlpha(.26);
        g.fillCircle(a, b, 19.);
        g.globalAlpha(1.);
        line(g, a - sx * 20., b + cy * 20., a + sx * 23., b - cy * 23., 3.2, lit);
        g.fillStyle(lit);
        g.fillCircle(a, b, 6.);
        g.fillStyle(well);
        g.fillCircle(a, b, 2.25);
    }
    caption(g, "FLAT", 45, 101, 11., azure, TextAlign::Left);
    caption(g, "SHARP", 675, 101, 11., clay, TextAlign::Right);
    const bool lock = course.index() == 1;
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.serifFont(67.);
    g.fillStyle(screen.valid() ? lit : 0x5e796e);
    if (screen.valid())
        fillNote(g, screen.target, dialX, 201.);
    else if (lock)
        fillNote(g, fixed.index(), dialX, 201.);
    else
        g.fillText("–", dialX, 201.);
    caption(g,
            lock             ? "LOCKED"
            : screen.valid() ? (abs(screen.error) <= window ? "IN TUNE" : course.text())
                             : "LISTENING",
            dialX, 247., 11.8, lock ? cream : lit, TextAlign::Center);
    const double hz = screen.current;
    digits(g,
           screen.valid() ? (hz < 1000. ? format("%.3f Hz", hz) : format("%.2f Hz", hz)) : "– Hz",
           165, 211, 21., cream, TextAlign::Center);
    digits(g, screen.valid() ? format("aim  %.2f Hz", screen.reference) : "input", 165, 242, 13.,
           smoke, TextAlign::Center);
    const double d = abs(screen.error) < .005 ? 0. : screen.error;
    digits(
        g,
        screen.valid() ? (abs(d) < 100. ? format("%+.2f ct", d) : format("%+.1f ct", d)) : "– ct",
        559, 211, 21., lit, TextAlign::Center);
    digits(g, screen.valid() ? format("%+.3f Hz", screen.rate) : "deviation", 559, 242, 13., smoke,
           TextAlign::Center);
}

void bar(Canvas& g, double a, double b, double amount, int color) const {
    for (int j = 0; j < 38; ++j) {
        g.fillStyle(j / 38. < amount ? color : rule);
        g.fillRect(a + 6.1 * j, b, 4.2, 9.);
    }
}
void signal(Canvas& g) const {
    line(g, 703., 92., 703., 245., 1., rule);
    caption(g, "Input", 733., 102., 14., cream, TextAlign::Left);
    digits(g, screen.volume > -119.99 ? format("%.1f dB", screen.volume) : "– dB", 964., 102., 13.,
           smoke, TextAlign::Right);
    bar(g, 733., 120., (screen.volume + 100.) / 100., screen.volume < gate ? clay : jade);
    const double mark = 733. + (gate + 100.) * 2.30;
    line(g, mark, 116., mark, 132., 1.5, cream);
    caption(g, "Clarity", 733., 154., 14., cream, TextAlign::Left);
    digits(g, screen.valid() ? format("%.1f %%", screen.fit * 100.) : "–", 964., 154., 13., smoke,
           TextAlign::Right);
    bar(g, 733., 171., screen.fit, azure);
    caption(g, "Partials", 733., 207., 13.5, cream, TextAlign::Left);
    caption(g, "Stiffness", 733., 235., 13.5, cream, TextAlign::Left);
    digits(g, screen.valid() ? format("%d", screen.count) : "–", 964., 207., 13., smoke,
           TextAlign::Right);
    digits(g, screen.count >= 2 ? format("%.0f ppm", screen.b) : "–", 964., 235., 13., smoke,
           TextAlign::Right);
}

void stripes(Canvas& g) const {
    caption(g, "Partial phase", 43, 286, 13.5, cream, TextAlign::Left);
    const int row = over(42, 302, 494, 124) ? floorToInt((y - 302.) / 15.5) : -1;
    if (row >= 0 && screen.modes[row] > 0.)
        digits(g, format("%.2f Hz", screen.modes[24 + row]), 530, 286, 12., cream,
               TextAlign::Right);
    else
        digits(g, "CENTS", 530, 286, 11., smoke, TextAlign::Right);
    double loudest = 0.;
    for (int j = 0; j < 8; ++j) loudest = max(loudest, screen.modes[j]);
    for (int i = 0; i < 8; ++i) {
        const double a = screen.modes[i], v = screen.modes[16 + i];
        const int hue = abs(v) <= window ? jade : v < 0. ? azure : clay;
        const double py = 304. + 15.5 * i;
        digits(g, format("%d", i + 1), 47, py + 5.5, 11., i == row ? cream : smoke,
               TextAlign::Center);
        g.fillStyle(row == i ? rule : 0x152f29);
        g.fillRect(65., py, 395., 11.);
        if (a <= 0.) continue;
        // A repeat of the light pattern is exactly one cycle. The long
        // stripe and the fine teeth give the direction even at low speed.
        const int color = blend(rule, hue, .20 + .80 * sqrt(a / loudest));
        const double da = screen.modes[8 + i] * 43.;
        g.save();
        g.clip(65., py, 395., 11.);
        for (int j = -1; j < 10; ++j) {
            const double px = 65. + da + 43. * j;
            g.fillStyle(color);
            g.fillRect(px, py, 12., 11.);
            g.fillRect(px + 17., py, 2., 11.);
            g.fillStyle(blend(color, rule, .52));
            g.fillRect(px + 24., py, 3., 11.);
        }
        g.restore();
        digits(g, abs(v) < 100. ? format("%+.1f", v) : format("%+.0f", v), 530, py + 5.5, 11.5, hue,
               TextAlign::Right);
    }
}
void drift(Canvas& g) const {
    caption(g, "Drift", 564., 286., 13.5, cream, TextAlign::Left);
    digits(g, format("±%.0f ct", extent()), 654., 286., 12., smoke, TextAlign::Center);
    caption(g, narrow ? "Wide" : "Fine", 835., 286., 12.,
            narrow || over(801, 272, 68, 26) ? jade : smoke, TextAlign::Center);
    caption(g, paused ? "Resume" : "Hold", 922., 286., 12.,
            paused || over(881, 272, 79, 26) ? jade : smoke, TextAlign::Center);
    g.fillStyle(nearBlack);
    g.fillRect(563, 303, 400, 121);
    g.fillStyle(0x1c382d);
    const double margin = min(1., window / extent()) * 60.;
    g.fillRect(563, 363. - margin, 400, 2. * margin);
    for (int i = 0; i < 5; ++i) {
        const double px = 563.5 + 80. * i;
        line(g, px, 303, px, 424, 1., 0x243e35);
        digits(g, format("-%ds", 5 - i), px + 5., 414., 10.5, 0x78948a, TextAlign::Left);
    }
    line(g, 563., 363.5, 963., 363.5, 1., 0x54705e);
    double x0 = 0., y0 = 0., best = 12., t0 = 0., e0 = 0.;
    int key0 = 0, k0 = 0;
    for (int j = 0; j < 512; ++j) {
        const int i = (screen.next - 1 - j) & 511;
        const double t = screen.history[i];
        if (t <= 0. || t > screen.now || screen.now - t > 5.) break;
        const int key = roundToInt(screen.history[1024 + i]);
        const double ct = screen.history[512 + i];
        const double px = 963. - 80. * (screen.now - t);
        const double py = 363. - clamp(ct / extent(), -1., 1.) * 58.;
        if (key > 0) {
            if (key == key0 && x0 - px < 7.)
                line(g, x0, y0, px, py, 1.6, cream);
            else {
                g.fillStyle(jade);
                g.fillCircle(px, py, 2.2);
            }
            if (abs(px - x) < best) {
                k0 = key;
                best = abs(px - x);
                t0 = screen.now - t;
                e0 = ct;
            }
        }
        key0 = key;
        x0 = px;
        y0 = py;
    }
    if (k0 > 0 && over(563., 303., 400., 121.)) {
        const double at = 963. - 80. * t0;
        line(g, at, 303., at, 424., 1., jade);
        digits(g, format("%+.2f ct", e0), 780., 286., 11.5, cream, TextAlign::Right);
        g.align(TextAlign::Left, TextBaseline::Middle);
        fillNote(g, k0, 703., 286.);
    }
}

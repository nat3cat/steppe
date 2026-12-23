// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void background(Canvas& g) const {
    g.linearGradient(50, 0, 1030, 615, 0x211b31, 0x171522);
    g.fillRect(0, 0, 1080, 650);
    // The four moving paths also form the mark on the left.
    g.save();
    g.lineCap(LineCap::Round);
    for (int j = 0; j < 4; ++j) {
        const double a = -.28 + j * pi * .5;
        g.beginPath();
        for (int k = 0; k <= 30; ++k) {
            const double t = k / 30., b = a + t * 3.39, r = 5 + 17 * t;
            if (k == 0)
                g.moveTo(45 + r * cos(b), 35 + r * sin(b));
            else
                g.lineTo(45 + r * cos(b), 35 + r * sin(b));
        }
        g.setStroke(inkFor(j), 3.4);
        g.stroke();
    }
    g.restore();
    g.fillStyle(light);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifItalicFont(39);
    g.fillText("Eddy", 79, 31.5);
    line(g, 22, 619, 1058, 619, .8, hair);
}
void button(Canvas& g, int id, const char* label, bool on, int color) const {
    const BoxArea& b = face.box[id];
    panelFill(g, b.x, b.y, b.w, b.h, 7, on ? color : hover == id ? high : panel);
    caption(g, label, b.mid(), b.centre(), id >= 37 ? 11 : 12, on ? deep : light,
            TextAlign::Center);
}
void switches(Canvas& g, int id) const {
    const BoxArea& b = face.box[id];
    const int n = id == 1 ? 4 : 3;
    const Array<const char*, 10> names = {"Chorus", "Flange", "Phase", "Pulse", "Off",
                                          "Input",  "Key",    "Gain",  "Pan",   "Bipolar"};
    const double step = b.w / n;
    const bool header = id == 1;
    panelFill(g, b.x, b.y, b.w, b.h, 9, hover == id ? high : well);
    for (int i = 0; i < n; ++i) {
        const double x = b.x + step * i;
        const bool on = control(id).index() == i;
        if (on)
            panelFill(g, x + 2, b.y + 2, step - 4, b.h - 4, 7,
                      header    ? inkFor(i)
                      : id == 7 ? purple
                                : gold);
        const int color = on ? deep : light;
        caption(g,
                names[i + (header    ? 0
                           : id == 7 ? 4
                                     : 7)],
                x + step * .5, b.centre(), header ? 14. : 12., color, TextAlign::Center);
    }
}
void shapes(Canvas& g) const {
    const Array<const char*, 6> names = {"Orbit", "Together", "Oppose", "Eight", "Tide", "Steps"};
    for (int j = 0; j < 6; ++j) {
        const BoxArea& b = face.box[31 + j];
        const int accent = hover == 31 + j ? gold : light;
        panelFill(g, b.x, b.y, b.w, b.h, 7, hover == 31 + j ? high : panel);
        caption(g, names[j], b.mid(), b.y + 50, 11., accent, TextAlign::Center);
        Array<double, 2> xy;
        if (j == 5) {
            for (int i = 0; i < points; ++i) {
                shapePoint(5, i, xy);
                const double x = b.mid() - 18. + 3 * i;
                line(g, x, b.y + 22, x, b.y + (xy[0] > 0 ? 10 : 34), 2., xy[0] > 0 ? xInk : yInk);
            }
        } else {
            for (int k = 0; k < points; ++k) {
                shapePoint(j, k, xy);
                const double x = b.mid() + xy[0] * 13., y = b.y + 22 - xy[1] * 13.;
                shapePoint(j, (k + 1) % points, xy);
                line(g, x, y, b.mid() + xy[0] * 13., b.y + 22 - xy[1] * 13., 1.95,
                     (j == 1 || j == 2) ? purple
                     : k < 6            ? xInk
                                        : yInk);
            }
        }
    }
}
void display(Canvas& g, int id, double x, double y, int colour, double size) const {
    const Param& p = control(id);
    if (value.field == id) {
        value.draw(g, x, y, size, colour);
        return;
    }
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.monoFont(size);
    g.fillStyle(colour);
    if (id == 3 && grid.index() == 14)
        g.fillText("—", x, y);
    else if (id == 3)
        g.fillText(format("%.3f Hz", active(id) ? p.value() : speedHz.get()), x, y);
    else if (id == 18 || id == 20)
        g.fillText(format("%.2f oct", p.value()), x, y);
    else if (id == 25 && shade >= 21999.99)
        g.fillText("Open", x, y);
    else if (id == 26 && low <= 20.0001)
        g.fillText("Off", x, y);
    else if (id == 2 && grid.index() < 14)
        fillSync(g, grid.index(), x, y);
    else
        g.fillText(p.text(), x, y);
}
void field(Canvas& g, int id, const char* name, int accent) const {
    const BoxArea& b = face.box[id];
    const bool use = active(id);
    panelFill(g, b.x, b.y, b.w, b.h, 7, !use ? plum : hover == id || focus == id ? high : panel);
    caption(g, name, b.mid(), b.y + .285 * b.h, 11.15, use ? pale : dim, TextAlign::Center);
    display(g, id, b.mid(), b.y + .661 * b.h, use ? light : dim, b.h >= 60 ? 15. : 13.);
    if (id == 2) {
        g.fillStyle(xInk);
        g.beginPath();
        g.moveTo(b.x + b.w - 18, b.y + 13);
        g.lineTo(b.x + b.w - 9, b.y + 13);
        g.lineTo(b.x + b.w - 13.5, b.y + 18);
        g.closePath();
        g.fill();
    } else if (use) {
        const double x = b.x + 11, w = b.w - 22, v = control(id).normalized();
        const double zero = id == 8 || id == 23 || id == 24 ? .5 : id == 29 ? 24. / 42. : 0.;
        line(g, x, b.y + b.h - 4., x + w, b.y + b.h - 4., 1., hair);
        line(g, x + w * zero, b.y + b.h - 4., x + w * v, b.y + b.h - 4., 1.9, accent);
    }
    if (focus == id) {
        g.setStroke(accent, 1.3);
        g.strokeRoundRect(b.x + .7, b.y + .7, b.w - 1.4, b.h - 1.4, 6);
    }
}
void divisionMenu(Canvas& g) const {
    panelFill(g, 488, 303, 342, 170, 12, deep);
    g.setStroke(purple, 1.25);
    g.strokeRoundRect(488, 303, 342, 170, 12);
    for (int i = 0; i < 15; ++i) {
        const double x = 495 + (i % 3) * 109., y = 310 + idiv(i, 3) * 31.;
        if (i == menu || i == grid.index())
            panelFill(g, x + 1, y + 1, 107, 29, 5, i == menu ? xInk : high);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(12.5);
        g.fillStyle(i == menu ? deep : light);
        if (i == 14)
            g.fillText("PARK", x + 54.5, y + 15.5);
        else
            fillSync(g, i, x + 54.5, y + 15.5);
    }
}

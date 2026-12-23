// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Keyboard entry for a drawing. The field number belongs to its editor.
// Zero closes entry. Commit a percent after dividing value() by 100.

struct Entry {
    int field = 0, number = 0, decimal = -1, length = 0;
    bool minus = false, kilo = false;

    void start(int f) {
        field = f;
        number = 0;
        decimal = -1;
        length = 0;
        minus = false;
        kilo = false;
    }
    double value() const {
        const double scale = decimal > 0 ? pow(10.0, decimal) : 1.0;
        return (minus ? -number : number) * (kilo ? 1000.0 : 1.0) / scale;
    }
    bool empty() const { return length == 0 && decimal == -1 && !minus; }
    void type(const Pointer& p, bool negative, bool thousands) {
        if (p.key("Backspace")) {
            if (kilo)
                kilo = false;
            else if (decimal == 0)
                decimal = -1;
            else if (length > 0) {
                number = idiv(number, 10);
                --length;
                if (decimal > 0) --decimal;
            } else
                minus = false;
        } else if (p.digit() >= 0 && decimal < 3 && length < 8 && !kilo) {
            number = number * 10 + p.digit();
            ++length;
            if (decimal >= 0) ++decimal;
        } else if ((p.key(".") || p.key(",")) && decimal < 0 && !kilo) {
            decimal = 0;
        } else if (p.key("-") && negative) {
            minus = !minus;
        } else if (p.key("k") && thousands && length > 0)
            kilo = !kilo;
    }
    void draw(Canvas& g, double x, double y, double font, int color) const {
        const double n = abs(value()) / (kilo ? 1000.0 : 1.0);
        const char* body = decimal < 0    ? format("%.0f", n)
                           : decimal == 0 ? format("%.0f.", n)
                           : decimal == 1 ? format("%.1f", n)
                           : decimal == 2 ? format("%.2f", n)
                                          : format("%.3f", n);
        g.monoFont(font);
        g.align(TextAlign::Left, TextBaseline::Middle);
        const double startX = x - 0.5 * (g.measureText(body) +
                                         ((minus ? 1 : 0) + (kilo ? 1 : 0)) * g.measureText("0"));
        double at = startX;
        g.fillStyle(color);
        if (minus) {
            g.fillText("-", at, y);
            at += g.measureText("-");
        }
        g.fillText(body, at, y);
        at += g.measureText(body);
        if (kilo) {
            g.fillText("k", at, y);
            at += g.measureText("k");
        }
        g.setStroke(color, 1.3);
        g.strokeLine(at + 2, y - font * 0.5, at + 2, y + font * 0.5);
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr double kWidth = 1060.0, kHeight = 640.0;
constexpr double kX = 48.0, kY = 68.0, kW = 936.0, kH = 342.0;
constexpr int kFrequency = 1, kGain = 2, kWidthQ = 3, kRange = 4, kThreshold = 5;
constexpr int kAttack = 6, kRelease = 7, kAmount = 8, kOutput = 9;

double fieldX(int field) {
    if (field == kOutput) return 628.0;
    if (field == kAmount) return 527.0;
    if (field <= kWidthQ) return 210.0 + (field - 1) * 129.0;
    return 612.0 + (field - 4) * 107.0;
}

double fieldY(int field) {
    if (field >= kAmount) return 3.0;
    return field <= kWidthQ ? 498.0 : 526.0;
}

double fieldW(int field) {
    if (field >= kAmount) return 95.0;
    return field <= kWidthQ ? 124.0 : 103.0;
}

double fieldH(int field) {
    if (field >= kAmount) return 50.0;
    return field <= kWidthQ ? 100.0 : 70.0;
}

int hue(int b) {
    const Array<int, 8> colors = {0x7ee5d3, 0xfbaf78, 0x8dbaff, 0xf190ae,
                                  0xb7de72, 0xc3a1fc, 0x76d5ff, 0xf6d873};
    return colors[b & 7];
}

constexpr int kInk = 0xeff4f6, kSoft = 0x9babb8, kFaint = 0x748797;
constexpr int kBorder = 0x283745, kPanel = 0x16212b, kBlack = 0x0a131c;
constexpr int kAqua = 0x7ee5d3, kLemon = 0xdafa8f, kRose = 0xf78c8a;

void caption(Canvas& g, const char* text, double x, double y, double size, int color,
             TextAlign align) {
    g.align(align, TextBaseline::Middle);
    g.fillStyle(color);
    g.boldFont(size);
    g.fillText(text, x, y);
}

void digits(Canvas& g, const char* text, double x, double y, double size, int color,
            TextAlign align) {
    g.align(align, TextBaseline::Middle);
    g.fillStyle(color);
    g.monoFont(size);
    g.fillText(text, x, y);
}

void line(Canvas& g, double x, double y, double x2, double y2, double width, int color) {
    g.setStroke(color, width);
    g.strokeLine(x, y, x2, y2);
}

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
    void type(const Pointer& p) {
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
        } else if (p.key("-") &&
                   (field == kGain || field == kOutput || field == kRange || field == kThreshold)) {
            minus = !minus;
        } else if (p.key("k") && field == kFrequency && length > 0)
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
        line(g, at + 2, y - font * 0.5, at + 2, y + font * 0.5, 1.3, color);
    }
};

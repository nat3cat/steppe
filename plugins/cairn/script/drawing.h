// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kPaper = 0xF5EDDA;
constexpr int kDust = 0xAEC0B9;
constexpr int kMint = 0x81D7C3;
constexpr int kGold = 0xEDBF79;
constexpr int kFlame = 0xFFA373;
constexpr int kInk = 0x0B1719;
constexpr int kRim = 0x425351;

void textAt(Canvas& g, const char* words, double x, double y, int colour, double size, int face = 0,
            int align = 0) {
    g.align(align == 0 ? TextAlign::Left : (align == 1 ? TextAlign::Center : TextAlign::Right),
            TextBaseline::Middle);
    if (face == 1)
        g.boldFont(size);
    else if (face == 2)
        g.monoFont(size);
    else if (face == 3)
        g.serifFont(size);
    else if (face == 4)
        g.serifItalicFont(size);
    else
        g.font(size);
    g.fillStyle(colour);
    g.fillText(words, x, y);
}

void ledge(Canvas& g, double x, double y, double w, double h, double r, int top, int floorColour) {
    g.linearGradient(x, y, x, y + h, top, floorColour);
    g.fillRoundRect(x, y, w, h, r);
    g.setStroke(kRim, 0.82);
    g.strokeRoundRect(x, y, w, h, r);
}

void stones(Canvas& g, double x, double y, double scale, int colour) {
    g.save();
    g.translate(x, y);
    g.scale(scale, scale);
    g.fillStyle(colour);
    g.beginPath();
    g.moveTo(-17, 10);
    g.quadraticCurveTo(-14, 3, -7, 3);
    g.lineTo(10, 4);
    g.quadraticCurveTo(15, 4, 17, 10);
    g.quadraticCurveTo(18, 14, 12, 14);
    g.lineTo(-12, 14);
    g.quadraticCurveTo(-21, 14, -17, 10);
    g.fill();
    g.beginPath();
    g.moveTo(-11, -4);
    g.quadraticCurveTo(-8, -8, 5, -8);
    g.quadraticCurveTo(12, -9, 14, -2);
    g.quadraticCurveTo(16, 2, 8, 1);
    g.lineTo(-9, 0);
    g.quadraticCurveTo(-14, 0, -11, -4);
    g.fill();
    g.beginPath();
    g.moveTo(-6, -14);
    g.quadraticCurveTo(-5, -18, 2, -18);
    g.quadraticCurveTo(7, -18, 8, -13);
    g.quadraticCurveTo(7, -10, 0, -11);
    g.quadraticCurveTo(-8, -11, -6, -14);
    g.fill();
    g.restore();
}

// Nested ellipses make a penumbra below a raised fitting. The centre is
// solid even when a rim is moving.
void shadow(Canvas& g, double x, double y, double w, double h, double spread) {
    g.save();
    g.fillStyle(0x010A0D);
    g.globalAlpha(0.13);
    for (int n = 5; n >= 0; --n) {
        const double b = spread * 0.2 * n;
        g.fillEllipse(x, y, w + b, h + b);
    }
    g.restore();
}

void screw(Canvas& g, double x, double y, double r) {
    g.fillStyle(0x172222);
    g.fillCircle(x + 0.3, y + 0.6, r + 1.1);
    g.linearGradient(x - r, y - r, x + 0.4 * r, y + r, 0xF6EED3, 0x5C6966);
    g.fillCircle(x, y, r);
    g.setStroke(0x3A4642, 0.64);
    g.strokeLine(x - r * 0.6, y + r * 0.3, x + r * 0.6, y - r * 0.3);
}

void diamond(Canvas& g, double x, double y, double w, double h) {
    g.beginPath();
    g.moveTo(x - w, y);
    g.lineTo(x, y - h);
    g.lineTo(x + w, y);
    g.lineTo(x, y + h);
    g.closePath();
    g.fill();
}

void button(Canvas& g, double x, double y, double w, double h, bool active, bool hover,
            int accent) {
    if (active) {
        g.fillStyle(accent);
        g.fillRoundRect(x, y, w, h, 5);
    } else {
        g.linearGradient(x, y, x, y + h, hover ? 0x3B5351 : 0x2B3D3E, hover ? 0x2C4141 : 0x202F31);
        g.fillRoundRect(x, y, w, h, 5);
        g.setStroke(hover ? accent : kRim, 1);
        g.strokeRoundRect(x, y, w, h, 5);
    }
}

void knob(Canvas& g, double x, double y, double r, double value, double start, int accent,
          bool active) {
    g.save();
    g.translate(x, y);
    g.lineCap(LineCap::Round);
    g.fillStyle(0x0D1A1B);
    g.fillCircle(0, 2, r + 2);
    g.setStroke(0x435855, 1.1);
    g.strokeArc(0, 0, r + 3, 0.75 * pi, 2.25 * pi);
    g.setStroke(active ? kPaper : accent, active ? 3.25 : 2.55);
    const double direction = g.dialArc(0, 0, r + 3, value, start);
    g.linearGradient(-r * 0.22, -r, 0.39 * r, r, 0x83918A, 0x152527);
    g.fillCircle(0, 0, r);
    g.fillStyle(0x122022);
    g.fillCircle(0, 0, r - 1.35);
    g.radialGradient(-0.28 * r, -0.58 * r, 0, 1.57 * r, 0x425654, 0x132325);
    g.fillCircle(0, -0.35, r - 2.25);
    g.setStroke(0x62706A, 0.72);
    g.strokeArc(0, 0, r - 2.6, 1.12 * pi, 1.71 * pi);
    g.setStroke(active ? kPaper : 0xDDE0C9, 2.16);
    g.strokeLine(cos(direction) * r * 0.45, sin(direction) * r * 0.45, cos(direction) * (r - 2.6),
                 sin(direction) * (r - 2.6));
    g.restore();
}

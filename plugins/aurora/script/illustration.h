// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The editor's scenery and the four instruments. Coordinates in an
// instrument's own drawing run along its tubing, before the final tilt.

constexpr int kIvory = 0xf4ead3;
constexpr int kLeaf = 0x7edbc2;
constexpr int kGold = 0xf2c278;
constexpr int kBlue = 0x8bbcd7;
constexpr int kMist = 0x9cb7b5;
constexpr int kInk = 0x0b1a21;
constexpr int kLine = 0x29444a;

void horizon(Canvas& g) {
    g.save();
    g.clip(0, 62, 960, 246);
    g.linearGradient(0, 60, 0, 310, 0x08182b, 0x36716a);
    g.fillRect(0, 62, 960, 246);
    g.globalAlpha(0.48);
    g.radialGradient(621, 285, 4, 335, 0xe6a16a, 0x163042);
    g.fillRect(0, 62, 960, 246);
    for (int i = 0; i < 188; ++i) {
        const double x = grainAt(i + 419) * 960.0;
        const double y = 62.0 + grainAt(i + 776) * 185.0;
        g.globalAlpha(0.15 + 0.6 * grainAt(i + 517));
        g.fillStyle(0xfff1ca);
        g.fillCircle(x, y, 0.25 + 0.7 * grainAt(i + 7003));
    }
    // Overlapping veils with an illuminated lower edge.
    for (int layer = 0; layer < 2; ++layer) {
        for (int i = 0; i < 42; ++i) {
            const double t = i / 42.0;
            const double d = 112.0 * t;
            const double y = 62.0 + 9.0 * layer;
            g.beginPath();
            g.moveTo(30, y + 116.0 - 0.45 * d);
            if (layer == 0) {
                g.bezierCurveTo(191, y + 138.0 - d, 292, y + 19.0 - d * 1.2, 421, y + 55.0 - d);
                g.bezierCurveTo(588, y + 103.0 - d, 646, y - 8.0 - d, 852, y - 24.0 - d);
            } else {
                g.bezierCurveTo(248, y - 58.0 - d, 305, y + 3.0 - d, 492, y + 61.0 - d);
                g.bezierCurveTo(639, y + 107.0 - d, 685, y - 13.0 - d, 970, y + 54.0 - d);
            }
            g.lineTo(944, 35);
            g.lineTo(26, 35);
            g.closePath();
            g.fillStyle(layer == 0 ? 0x69e7bb : 0x4c91b6);
            g.globalAlpha(0.034 * sq(1.0 - t));
            g.fill();
        }
    }
    for (int i = 0; i < 290; ++i) {
        const double t = i / 289.0;
        const double x = 119.0 + t * 697.0;
        const double y = 149.0 + 23.0 * sin(9.0 * t + 1.8) - 85.0 * t;
        g.setStroke(0x67ebbf, 0.6 + 2.3 * grainAt(i + 8));
        g.globalAlpha(0.024 + 0.038 * grainAt(i + 11));
        g.strokeLine(x, y + 9.0 * grainAt(i + 138), x + 13.0, y - 78.0);
    }
    g.globalAlpha(1.0);
    for (int i = 0; i < 4; ++i) {
        g.fillStyle(i == 0 ? 0x526567 : (i == 1 ? 0x2c4954 : (i == 2 ? 0x1d373f : 0x102930)));
        g.beginPath();
        g.moveTo(0, 311);
        for (int j = 0; j <= 320; ++j) {
            const double x = j * 3.0;
            const double ridge = abs(sin(0.0105 * x + 2.13 * i));
            const double slopes = abs(sin(0.024 * x - 2.81 * i));
            const double rock = 3.7 * sin(0.094 * x + 2.9 * i) + 4.7 * grainAt(321 * i + j);
            g.lineTo(x, 197.0 + 22.1 * i + 32.0 * ridge + 15.0 * slopes + rock);
        }
        g.lineTo(960, 311);
        g.closePath();
        g.fill();
    }
    // Distant trees leave the slides and keys in silhouette against the sky.
    g.fillStyle(0x0d222b);
    for (int i = 0; i < 173; ++i) {
        const double x = i * 5.6;
        const double h = 4.0 + (4.0 + 19.0 * sq(cos(x * 0.014))) * grainAt(i + 55);
        g.beginPath();
        g.moveTo(x - 0.35 * h, 309);
        g.lineTo(x, 308.0 - h);
        g.lineTo(x + 0.30 * h, 309);
        g.fill();
    }
    g.fillStyle(0x081b25);
    for (int i = 0; i < 32; ++i) {
        g.globalAlpha(0.075 * (1.0 - sq(i / 32.0)));
        g.fillRect(0, 62, 103 + 5 * i, 246);
        g.fillRect(960 - 163 - 4 * i, 62, 163 + 4 * i, 246);
    }
    g.restore();
}

void tube(Canvas& g, double width) {
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    g.setStroke(0x39281e, width + 2.1);
    g.stroke();
    g.setStroke(0x9b5321, width);
    g.stroke();
    g.setStroke(0xe59d44, width * 0.74);
    g.stroke();
    g.setStroke(0xffcf75, width * 0.38);
    g.stroke();
    g.setStroke(0xfff6c9, max(0.7, width * 0.13));
    g.stroke();
}

void brace(Canvas& g, double x, double y, double xx, double yy, double width) {
    g.beginPath();
    g.moveTo(x, y);
    g.lineTo(xx, yy);
    tube(g, width);
}

void ferrule(Canvas& g, double x, double y, double w, double h, bool silver) {
    const int dark = silver ? 0x59646a : 0x81441b;
    const int light = silver ? 0xe4ebdc : 0xffda7c;
    const bool along = w > 1.35 * h;
    if (along)
        g.linearGradient(x, y, x, y + h, light, dark);
    else
        g.linearGradient(x, y, x + w * 0.88, y, dark, light);
    g.fillRoundRect(x, y, w, h, min(2.2, h * 0.31));
    g.setStroke(0x47311d, 0.9);
    g.stroke();
    g.globalAlpha(0.75);
    g.fillStyle(0xfff7de);
    if (along)
        g.fillRoundRect(x + 0.5, y + 0.23 * h, w - 1.0, max(0.65, h * 0.16), 0.6);
    else
        g.fillRoundRect(x + 0.37 * w, y + 0.5, max(0.6, w * 0.135), h - 1.0, 0.6);
    g.globalAlpha(1.0);
}

void mouthpiece(Canvas& g, double x, double y) {
    g.save();
    g.translate(x, y);
    ferrule(g, 13, -4.2, 24, 8.4, true);
    g.linearGradient(0, -10, 0, 10, 0xfff7d3, 0x818d8b);
    g.beginPath();
    g.moveTo(2, -10);
    g.quadraticCurveTo(17, -8, 22, -3.5);
    g.lineTo(22, 3.5);
    g.quadraticCurveTo(17, 8, 2, 10);
    g.closePath();
    g.fill();
    g.setStroke(0x42443e, 1.1);
    g.stroke();
    ferrule(g, -1, -11, 5, 22, true);
    ferrule(g, 32, -6, 6, 12, false);
    g.restore();
}

void piston(Canvas& g, double x, double y, double length, bool down) {
    const double lift = down ? 9.0 : 20.0;
    ferrule(g, x - 3.25, y - lift, 6.5, lift, true);
    ferrule(g, x - 9, y - lift - 3.0, 18, 5, false);
    g.fillStyle(0xfff1ce);
    g.fillEllipse(x, y - lift - 3.0, 7.4, 1.7);
    ferrule(g, x - 8.9, y, 17.8, length, false);
    ferrule(g, x - 10.1, y - 2, 20.2, 7, false);
    ferrule(g, x - 9.4, y + 8, 18.8, 4.2, false);
    ferrule(g, x - 9.8, y + length - 9.5, 19.6, 3.4, false);
    ferrule(g, x - 10.1, y + length - 3.2, 20.2, 7, false);
    g.setStroke(0x965126, 1.0);
    g.strokeLine(x + 6, y + 13, x + 6, y + length - 11);
    for (int i = 0; i < 6; ++i) {
        const double off = x - 7.5 + 3.0 * i;
        g.strokeLine(off, y + 0.5, off, y + 3.0);
        g.strokeLine(off, y + length - 1.8, off, y + length + 1.2);
    }
}

struct BellView {
    int mute = 0;
    double opening = 0.0, pressure = 0.0;
    bool hot = false, bandstand = false;
};

void muteShape(Canvas& g, const BellView& view, double r) {
    const int mute = view.mute;
    if (mute == 0) return;
    g.save();
    g.scale(r / 60.0, r / 60.0);
    if (mute == 3) {
        g.fillStyle(0x4d3021);
        g.fillEllipse(2, 0, 13.0 - 6.0 * view.opening, 53.0 - 31.0 * view.opening);
        g.setStroke(0xbe7540, 1.2);
        g.stroke();
    } else {
        g.linearGradient(0, -29, 0, 31, 0xe1ddca, 0x62636a);
        g.beginPath();
        g.moveTo(-7, -9);
        g.lineTo(23, -29);
        g.quadraticCurveTo(mute == 1 ? 36.0 : 60.0, 0, 23, 29);
        g.lineTo(-7, 9);
        g.closePath();
        g.fill();
        g.setStroke(0x372b25, 1.1);
        g.stroke();
        g.fillStyle(0x737b78);
        g.fillEllipse(23, 0, 7, 29);
        g.setStroke(0xf8ead3, 1.4);
        g.stroke();
        if (mute == 2) {
            const double stem = 12.0 + 19.0 * view.opening;
            ferrule(g, 25, -7, stem, 14, true);
            g.fillStyle(0x322824);
            g.fillEllipse(25.0 + stem, 0, 3.1, 7);
        }
    }
    g.restore();
}

void flare(Canvas& g, double x, double y, double length, double throat, double radius,
           const BellView& view) {
    g.save();
    g.translate(x, y);
    // Strips follow the flare, so a reflection widens towards the rim.
    const Array<int, 16> colour = {0x7e401a, 0xc57e2e, 0xeeb961, 0xf8ce75, 0xffe5a3, 0xfff2c4,
                                   0xfac56b, 0xcd7727, 0x9d4a18, 0x7f3717, 0x994319, 0xca7627,
                                   0xf7b849, 0xffdc7e, 0xbc6b25, 0x6e361c};
    for (int i = 0; i < 16; ++i) {
        const double h1 = i * 0.125 - 1.0, h2 = h1 + 0.128;
        g.fillStyle(colour[i]);
        g.beginPath();
        g.moveTo(0, h1 * throat);
        g.bezierCurveTo(length * 0.55, h1 * throat, length * 0.85, h1 * 0.28 * radius, length,
                        h1 * radius);
        g.lineTo(length, h2 * radius);
        g.bezierCurveTo(length * 0.85, h2 * 0.28 * radius, length * 0.55, h2 * throat, 0,
                        h2 * throat);
        g.closePath();
        g.fill();
        g.setStroke(colour[i], 0.74);
        g.stroke();
    }
    g.translate(length, 0);
    g.fillStyle(0x542713);
    g.fillEllipse(0, 0, radius * 0.243, radius + 2.3);
    g.linearGradient(0, -radius, 0, radius, 0xffedab, 0xf2a531);
    g.fillEllipse(0, 0, radius * 0.235, radius + 1.3);
    g.save();
    g.scale(0.205, 0.97);
    g.radialGradient(-radius * 0.49, -radius * 0.14, 1, radius * 1.47, 0x251613, 0xd48b3b);
    g.fillCircle(0, 0, radius);
    g.setStroke(0x90511e, 1.4);
    g.stroke();
    g.restore();
    if (view.pressure > 0.001) {
        g.globalAlpha(0.5 * view.pressure);
        g.fillStyle(0xffb947);
        g.fillEllipse(0, 0, radius * 0.2, radius * 0.965);
        g.globalAlpha(1.0);
    }
    g.setStroke(view.hot ? kLeaf : 0xffefb3, view.hot ? 2.5 : 1.0);
    g.beginPath();
    g.ellipse(0, 0, radius * 0.225, radius);
    g.stroke();
    muteShape(g, view, radius);
    g.restore();
}

void trumpetPicture(Canvas& g, const BellView& view, int distance) {
    g.save();
    g.translate(15, 15);
    g.rotate(-0.035);
    g.beginPath();
    g.moveTo(287, 87);
    g.lineTo(119, 87);
    g.bezierCurveTo(66, 87, 66, 160, 119, 160);
    g.lineTo(184, 160);
    tube(g, 12.5);
    brace(g, 127, 88, 127, 160, 3.6);
    brace(g, 272, 86, 272, 110, 4.3);
    g.beginPath();
    g.moveTo(28, 109);
    g.lineTo(322, 109);
    g.bezierCurveTo(352, 109, 352, 150, 322, 150);
    g.lineTo(221, 150);
    tube(g, 9.5);
    mouthpiece(g, 3, 109);
    for (int j = 0; j < 2; ++j) {
        ferrule(g, 292.0 + 17.0 * j, 102.5, 6, 13, false);
        ferrule(g, 292.0 + 17.0 * j, 143.5, 6, 13, false);
    }
    g.beginPath();
    g.moveTo(206, 134);
    g.lineTo(279, 134);
    g.bezierCurveTo(300, 134, 300, 171, 279, 171);
    g.lineTo(211, 171);
    tube(g, 8);
    for (int i = 0; i < 3; ++i) piston(g, 166.0 + 26.0 * i, 64, 117, pressed(distance, i));
    g.beginPath();
    g.moveTo(166, 126);
    g.lineTo(133, 126);
    g.bezierCurveTo(117, 126, 117, 148, 133, 148);
    g.lineTo(166, 148);
    tube(g, 8);
    for (int i = 0; i < 3; ++i) {
        const double x = 166.0 + 26.0 * i;
        ferrule(g, x - 10, 105, 20, 7, false);
        ferrule(g, x - 10, 117, 20, 7, false);
    }
    g.setStroke(0xeeb45e, 3.7);
    g.strokeCircle(264, 123, 9.0);
    g.setStroke(0xffedb7, 0.9);
    g.strokeArc(264, 123, 9.4, pi, 2.0 * pi);
    brace(g, 334, 145, 340, 163, 2.6);
    flare(g, 261, 87, 200, 6.6, 66, view);
    ferrule(g, 260, 79, 8, 16, false);
    g.restore();
}

void trombonePicture(Canvas& g, const BellView& view, int distance) {
    g.save();
    g.translate(9, 29);
    g.rotate(-0.03);
    const double slide = -42.0 + 11.0 * distance;
    g.beginPath();
    g.moveTo(211, 60);
    g.lineTo(56, 60);
    g.bezierCurveTo(1, 60, 1, 139, 56, 139);
    g.lineTo(149, 139);
    tube(g, 12.6);
    brace(g, 57, 60, 57, 139, 6.7);
    g.fillStyle(0xa76427);
    g.fillCircle(57, 99, view.bandstand ? 12 : 16);
    g.setStroke(0xffce70, 2.6);
    g.stroke();
    g.strokeCircle(57, 99, view.bandstand ? 7 : 10);
    ferrule(g, 80, 52, 12, 16, false);
    ferrule(g, 80, 131, 12, 16, false);
    brace(g, 151, 60, 151, 167, 4.5);
    g.beginPath();
    g.moveTo(116, 119);
    g.lineTo(474.0 + slide, 119);
    g.bezierCurveTo(507.0 + slide, 119, 507.0 + slide, 167, 474.0 + slide, 167);
    g.lineTo(151, 167);
    g.lineTo(151, 138);
    tube(g, view.bandstand ? 7.0 : 8.4);
    mouthpiece(g, 103, 119);
    for (int i = 0; i < 2; ++i) {
        const double y = 119.0 + 48.0 * i;
        ferrule(g, 147, y - 6.1, 9, 12.2, false);
        ferrule(g, 235.0 + slide, y - 6.1, 57, 12.2, false);
        ferrule(g, 290.0 + slide, y - 7, 7, 14, true);
        ferrule(g, 448.0 + slide, y - 5.4, 14, 10.8, false);
    }
    brace(g, 251.0 + slide, 119, 251.0 + slide, 167, 5.6);
    if (!view.bandstand) brace(g, 280.0 + slide, 119, 280.0 + slide, 167, 3.4);
    flare(g, 183, 60, view.bandstand ? 155 : 170, 7.3, view.bandstand ? 49 : 61, view);
    ferrule(g, 182, 51, 9, 18, false);
    g.restore();
}

void hornPicture(Canvas& g, const BellView& view, int distance) {
    g.save();
    g.translate(72, 2);
    g.beginPath();
    g.moveTo(147, 61);
    g.bezierCurveTo(274, 0, 317, 207, 190, 209);
    g.bezierCurveTo(59, 212, 52, 47, 176, 28);
    g.bezierCurveTo(228, 20, 265, 67, 296, 81);
    tube(g, 14.0);
    g.save();
    g.translate(224, 34);
    g.rotate(0.42);
    flare(g, 0, 0, 136, 7.7, 73, view);
    g.restore();
    for (int i = 0; i < 3; ++i) {
        const double r = 77.0 - 12.7 * i;
        const double x = 181.0 + cos(-0.54) * r;
        const double y = 119.0 + sin(-0.54) * r;
        g.beginPath();
        g.moveTo(183.0 + 17.0 * i, 88.0 + 9.0 * i);
        g.bezierCurveTo(223, 55.0 + 12.0 * i, x - 15, y - 23, x, y);
        g.arc(181, 119, r, -0.54, 4.92);
        g.bezierCurveTo(230, 63.0 + 12.0 * i, 217, 87.0 + 11.0 * i, 198, 110.0 + 9.0 * i);
        tube(g, 8.4);
    }
    brace(g, 107, 91, 132, 104, 4.3);
    brace(g, 156, 169, 148, 189, 3.3);
    brace(g, 192, 170, 199, 196, 3.3);
    g.beginPath();
    g.moveTo(221, 79);
    g.bezierCurveTo(251, 91, 256, 25, 279, 46);
    g.bezierCurveTo(309, 72, 255, 112, 240, 142);
    tube(g, 7.8);
    g.beginPath();
    g.moveTo(28, 76);
    g.bezierCurveTo(72, 76, 86, 93, 88, 143);
    g.bezierCurveTo(90, 253, 269, 240, 280, 137);
    g.bezierCurveTo(289, 64, 233, 49, 185, 83);
    tube(g, 7.8);
    mouthpiece(g, 6, 76);
    for (int i = 0; i < 3; ++i) {
        const double x = 156.0 + 23.0 * i;
        const double y = 132.0 - 12.0 * i;
        g.beginPath();
        g.moveTo(x - 5, y + 1);
        g.lineTo(x - 9, y + 18);
        g.bezierCurveTo(x - 14, y + 40, x + 19, y + 40, x + 16, y + 19);
        g.lineTo(x + 9, y);
        tube(g, 6.2);
        g.radialGradient(x - 3, y - 5, 1, 14, 0xffdd88, 0x8d4517);
        g.fillCircle(x, y, 12.2);
        g.setStroke(0x4d321c, 1.1);
        g.stroke();
        g.setStroke(0xffdf8c, 1.4);
        g.strokeCircle(x, y, 9.1);
        const double lift = pressed(distance, i) ? 25.0 : 34.0;
        brace(g, x, y, x - 19, y - lift, 3.7);
        ferrule(g, x - 28, y - lift - 4.0, 17, 8, true);
    }
    g.restore();
}

void tubaPicture(Canvas& g, const BellView& view, int distance) {
    g.save();
    if (view.mute == 1 || view.mute == 2) {
        g.translate(52, 55);
        g.scale(0.78, 0.78);
    }
    g.translate(74, 10);
    g.rotate(-0.02);
    g.beginPath();
    g.moveTo(160, 105);
    g.lineTo(160, 152);
    g.bezierCurveTo(160, 236, 301, 228, 301, 150);
    g.lineTo(301, 101);
    g.bezierCurveTo(301, 52, 247, 57, 247, 102);
    g.lineTo(247, 158);
    tube(g, 21);
    g.beginPath();
    g.moveTo(181, 101);
    g.lineTo(181, 153);
    g.bezierCurveTo(181, 211, 279, 208, 279, 149);
    g.lineTo(279, 102);
    tube(g, 13.3);
    g.beginPath();
    g.moveTo(279, 102);
    g.bezierCurveTo(277, 77, 258, 74, 245, 87);
    tube(g, 12.2);
    g.save();
    g.translate(160, 111);
    g.rotate(-1.76);
    flare(g, 0, 0, 97, 14.3, 75, view);
    g.restore();
    g.beginPath();
    g.moveTo(84, 87);
    g.lineTo(112, 87);
    g.bezierCurveTo(155, 87, 100, 152, 177, 152);
    g.lineTo(210, 152);
    tube(g, 8.3);
    mouthpiece(g, 55, 87);
    g.beginPath();
    g.moveTo(199, 108);
    g.lineTo(199, 160);
    g.bezierCurveTo(199, 185, 258, 180, 258, 154);
    g.lineTo(258, 90);
    tube(g, 9.2);
    for (int i = 0; i < 3; ++i) {
        const double x = 198.0 + i * 22.0;
        piston(g, x, 67, 81, pressed(distance, i));
    }
    brace(g, 190, 101, 251, 101, 5.4);
    brace(g, 190, 125, 251, 125, 5.4);
    ferrule(g, 285, 140, 30, 7, false);
    g.restore();
}

void controlRing(Canvas& g, double x, double y, double radius, double value, double from,
                 int colour, bool hot, bool main) {
    const double rim = radius * 1.19;
    g.save();
    g.lineCap(LineCap::Round);
    g.fillStyle(0x081318);
    g.fillCircle(x, y + 2.5, radius * 1.09);
    g.linearGradient(x, y - radius, x + 5, y + radius, 0x4c6264, 0x081317);
    g.fillCircle(x, y, radius * 1.06);
    g.setStroke(0x3d5455, main ? 3.8 : 2.7);
    g.strokeArc(x, y, rim, 0.75 * pi, 2.25 * pi);
    if (main) {
        for (int i = 0; i <= 50; ++i) {
            const double a = pi * (0.75 + 0.03 * i);
            const double length = i % 5 == 0 ? 7.0 : 3.0;
            const double t = rim + 5.0;
            g.setStroke(i / 50.0 <= value ? kGold : 0x627a76, i % 5 == 0 ? 1.35 : 0.7);
            g.strokeLine(x + t * cos(a), y + t * sin(a), x + (t + length) * cos(a),
                         y + (t + length) * sin(a));
        }
    }
    g.setStroke(hot ? kIvory : colour, main ? 4.5 : 2.9);
    const double angle = g.dialArc(x, y, rim, value, from);
    const double c = cos(angle), s = sin(angle);
    g.linearGradient(x, y - radius, x, y + radius, main ? 0xffe9b0 : 0x779092,
                     main ? 0x78532b : 0x263338);
    g.fillCircle(x, y, radius);
    g.linearGradient(x, y - radius, x + 4, y + radius, hot ? 0x436064 : 0x32474b, 0x13252d);
    g.fillCircle(x, y, radius * (main ? 0.92 : 0.95));
    g.setStroke(0x112127, 0.8);
    g.strokeCircle(x, y, radius * 0.85);
    g.radialGradient(x - 0.31 * radius, y - 0.49 * radius, 1, 1.38 * radius,
                     hot ? 0x526c6e : 0x40575b, 0x1a2c33);
    g.fillCircle(x, y, 0.82 * radius);
    if (main) {
        g.setStroke(0x56706a, 0.8);
        g.strokeCircle(x, y, 0.73 * radius);
        g.radialGradient(x, y - 19, 1, 60, 0x264449, 0x0f2029);
        g.fillCircle(x, y, 0.71 * radius);
    }
    const double a = radius * (main ? 0.78 : 0.34);
    g.setStroke(hot ? kIvory : colour, main ? 4.8 : 2.45);
    g.strokeLine(x + a * c, y + a * s, x + radius * 0.95 * c, y + radius * 0.95 * s);
    g.restore();
}

void mark(Canvas& g, double x, double y) {
    g.save();
    g.translate(x, y);
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 7; ++i) {
        const double h = 5.2 + 10.5 * sq(sin(0.20 + 0.78 * i));
        const double z = i * 4.2;
        g.setStroke(i < 4 ? kLeaf : kGold, 1.95);
        g.strokeLine(z, 3.0 - h, z + 3.0, h - 3.0);
    }
    g.restore();
}

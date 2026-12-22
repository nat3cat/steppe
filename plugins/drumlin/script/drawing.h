// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Drumlin's editor: the stave kit on its rug. Included inside Drumlin, after
// editor.h.

// The same, flattened: light or shade lying on the floor.
void pool(Canvas& g, double x, double y, double rx, double ry, int colour, double strength,
          int steps) {
    g.save();
    g.translate(x, y);
    g.scale(1.0, ry / rx);
    glow(g, 0.0, 0.0, rx, colour, strength, steps);
    g.restore();
}

// Half an ellipse as line segments: the half toward the viewer (or, with
// a negative ry, away), from the left round to the right or back again.
void halfRing(Canvas& g, double cx, double cy, double rx, double ry, bool leftToRight, bool start) {
    const int n = 20;
    for (int i = 0; i <= n; ++i) {
        const double t = static_cast<double>(i) / n;
        const double a = pi * (leftToRight ? 1.0 - t : t);
        const double x = cx + rx * cos(a);
        const double y = cy + ry * sin(a);
        if (i == 0 && start)
            g.moveTo(x, y);
        else
            g.lineTo(x, y);
    }
}

// A band round the near half of a cylinder, between two heights.
void bandPath(Canvas& g, double cx, double y0, double y1, double rx, double ry) {
    g.beginPath();
    halfRing(g, cx, y0, rx, ry, true, true);
    halfRing(g, cx, y1, rx, ry, false, false);
    g.closePath();
}

// A dark chrome tube with a lit line along it.
void tube(Canvas& g, double x0, double y0, double x1, double y1, double w) {
    g.lineCap(LineCap::Round);
    g.strokeStyle(0x0a0a0b);
    g.globalAlpha(0.55);
    g.lineWidth(w + 1.6);
    g.strokeLine(x0 + 1.2, y0 + 1.6, x1 + 1.2, y1 + 1.6);
    g.globalAlpha(1.0);
    g.setStroke(0x3b3d42, w);
    g.strokeLine(x0, y0, x1, y1);
    g.strokeStyle(0xaeb2b8);
    g.globalAlpha(0.55);
    g.lineWidth(max(0.6, w * 0.28));
    g.strokeLine(x0 - w * 0.2, y0, x1 - w * 0.2, y1);
    g.globalAlpha(1.0);
    g.lineCap(LineCap::Butt);
}

// A stand's three feet.
void tripod(Canvas& g, double x, double y, double reach) {
    tube(g, x, y - reach * 0.5, x - reach, y + reach * 0.34, 2.2);
    tube(g, x, y - reach * 0.5, x + reach, y + reach * 0.3, 2.2);
    tube(g, x, y - reach * 0.5, x + reach * 0.16, y - reach * 0.86, 2.0);
    g.fillStyle(0x0c0c0d);
    g.beginPath();
    g.circle(x - reach, y + reach * 0.34, 2.4);
    g.circle(x + reach, y + reach * 0.3, 2.4);
    g.fill();
}

// --- The room: the floor, the rug and the lamp ------------------------------------------

// The rug's weave runs u across and v from its far edge to its near
// one, narrower far away.
double rugDepth(double v) const { return v <= 0.0 ? v : pow(v, 1.15); }
double rugX(double u, double v) const {
    return lerp(lerp(176.0, 1024.0, u), lerp(36.0, 1164.0, u), rugDepth(v));
}
double rugY(double v) const { return lerp(96.0, 470.0, rugDepth(v)); }
void rugQuad(Canvas& g, double u0, double v0, double u1, double v1) {
    g.moveTo(rugX(u0, v0), rugY(v0));
    g.lineTo(rugX(u1, v0), rugY(v0));
    g.lineTo(rugX(u1, v1), rugY(v1));
    g.lineTo(rugX(u0, v1), rugY(v1));
    g.closePath();
}
void rugDiamond(Canvas& g, double u, double v, double du, double dv) {
    g.moveTo(rugX(u, v - dv), rugY(v - dv));
    g.lineTo(rugX(u + du, v), rugY(v));
    g.lineTo(rugX(u, v + dv), rugY(v + dv));
    g.lineTo(rugX(u - du, v), rugY(v));
    g.closePath();
}

void drawFloor(Canvas& g) {
    const double top = kStageTop, h = kStageBottom - kStageTop;
    // The far wall, lost in the dark, and the boards coming toward the
    // stool.
    g.linearGradient(0, top, 0, top + 70.0, 0x070606, 0x120d09);
    g.fillRect(0, top, kEdW, 70.0);
    const int rows = 13;
    for (int i = 0; i < rows; ++i) {
        const double y0 = top + 44.0 + (h - 44.0) * pow(static_cast<double>(i) / rows, 1.3);
        const double y1 = top + 44.0 + (h - 44.0) * pow(static_cast<double>(i + 1) / rows, 1.3);
        const double depth = static_cast<double>(i) / rows;
        const int wood = blend(0x341a0e, 0x6e3c1c, 0.25 + 0.6 * grainAt(i + 11));
        g.linearGradient(0, y0, 0, y1, blend(0x0d0705, wood, 0.35 + 0.65 * depth),
                         blend(0x0d0705, wood, 0.25 + 0.6 * depth));
        g.fillRect(0, y0, kEdW, y1 - y0 - 0.7);
        // The boards' ends.
        g.fillStyle(0x080504);
        g.globalAlpha(0.55);
        g.beginPath();
        for (int j = 0; j < 5; ++j) g.rect(grainAt(i * 7 + j + 31) * kEdW, y0, 0.9, y1 - y0 - 0.7);
        g.fill();
        g.globalAlpha(1.0);
    }
}

void drawRug(Canvas& g) {
    // Its shadow line on the boards, and the fringe at both ends.
    g.fillStyle(0x000000);
    g.globalAlpha(0.45);
    g.beginPath();
    rugQuad(g, -0.006, -0.02, 1.006, 1.012);
    g.fill();
    g.globalAlpha(1.0);
    g.setStroke(0xd9c8a0, 0.9);
    g.globalAlpha(0.75);
    g.beginPath();
    for (int i = 0; i <= 150; ++i) {
        const double u = static_cast<double>(i) / 150.0;
        const double lean = (grainAt(i + 211) - 0.5) * 2.4;
        g.moveTo(rugX(u, 0.0), rugY(0.0));
        g.lineTo(rugX(u, 0.0) + lean * 0.5, rugY(0.0) - 3.2);
        g.moveTo(rugX(u, 1.0), rugY(1.0));
        g.lineTo(rugX(u, 1.0) + lean, rugY(1.0) + 5.0);
    }
    g.stroke();
    g.globalAlpha(1.0);
    // The selvedge, the borders and the field.
    g.fillStyle(0x2c0b10);
    g.beginPath();
    rugQuad(g, 0.0, 0.0, 1.0, 1.0);
    g.fill();
    g.fillStyle(0xb98a3e);
    g.beginPath();
    rugQuad(g, 0.008, 0.022, 0.992, 0.978);
    g.fill();
    g.fillStyle(0x4a1116);
    g.beginPath();
    rugQuad(g, 0.012, 0.034, 0.988, 0.966);
    g.fill();
    g.fillStyle(0xc79a4c);
    g.beginPath();
    rugQuad(g, 0.05, 0.152, 0.95, 0.848);
    g.fill();
    g.fillStyle(0x1b2230);
    g.beginPath();
    rugQuad(g, 0.0535, 0.163, 0.9465, 0.837);
    g.fill();
    g.fillStyle(0x7d1b20);
    g.beginPath();
    rugQuad(g, 0.0575, 0.176, 0.9425, 0.824);
    g.fill();
    // The main border: ochre lozenges with crimson hearts between cream
    // points, along all four sides.
    const double bu = 0.031, bv = 0.093;
    for (int pass = 0; pass < 3; ++pass) {
        g.fillStyle(pass == 0 ? 0xc48f40 : (pass == 1 ? 0x8a2a22 : 0xe2d2aa));
        g.beginPath();
        for (int i = 0; i < 44; ++i) {
            const double u = 0.07 + 0.86 * (i + 0.5) / 44.0;
            for (int side = 0; side < 2; ++side) {
                const double v = side == 0 ? bv : 1.0 - bv;
                if (pass == 0) rugDiamond(g, u, v, 0.0082, 0.04);
                if (pass == 1) rugDiamond(g, u, v, 0.0036, 0.018);
                if (pass == 2) rugDiamond(g, u + 0.43 / 44.0, v, 0.0018, 0.012);
            }
        }
        for (int i = 0; i < 9; ++i) {
            const double v = 0.2 + 0.6 * (i + 0.5) / 9.0;
            for (int side = 0; side < 2; ++side) {
                const double u = side == 0 ? bu : 1.0 - bu;
                if (pass == 0) rugDiamond(g, u, v, 0.0112, 0.029);
                if (pass == 1) rugDiamond(g, u, v, 0.005, 0.013);
                if (pass == 2) rugDiamond(g, u, v + 0.3 / 9.0, 0.0026, 0.007);
            }
        }
        g.fill();
    }
    // The corners' rosettes.
    for (int pass = 0; pass < 2; ++pass) {
        g.fillStyle(pass == 0 ? 0xe2d2aa : 0x1b2230);
        g.beginPath();
        for (int corner = 0; corner < 4; ++corner) {
            const double u = corner % 2 == 0 ? bu : 1.0 - bu;
            const double v = corner < 2 ? bv : 1.0 - bv;
            rugDiamond(g, u, v, pass == 0 ? 0.014 : 0.008, pass == 0 ? 0.046 : 0.026);
        }
        g.fill();
    }
    // The field: a lattice of terracotta and midnight lozenges with
    // ochre seeds, and the medallion under the kick.
    for (int pass = 0; pass < 3; ++pass) {
        g.fillStyle(pass == 0 ? 0xa5502c : (pass == 1 ? 0x232a3a : 0xd2a252));
        g.beginPath();
        for (int row = 0; row < 7; ++row) {
            const double v = 0.222 + 0.556 * row / 6.0;
            for (int col = 0; col < 25; ++col) {
                const double u = 0.085 + 0.83 * (col + (row % 2 == 0 ? 0.0 : 0.5)) / 24.5;
                const bool odd = (row + col) % 2 == 1;
                if (pass == 0 && !odd) rugDiamond(g, u, v, 0.0105, 0.036);
                if (pass == 1 && odd) rugDiamond(g, u, v, 0.0105, 0.036);
                if (pass == 2) rugDiamond(g, u, v, 0.0032, 0.011);
            }
        }
        g.fill();
    }
    const Array<int, 6> medal = {0xc79a4c, 0x1b2230, 0x97402a, 0xc79a4c, 0x6a161b, 0xdcc892};
    const Array<double, 6> medalAt = {1.0, 0.965, 0.9, 0.56, 0.52, 0.16};
    for (int ring = 0; ring < 6; ++ring) {
        g.fillStyle(medal[ring]);
        g.beginPath();
        rugDiamond(g, 0.5, 0.52, 0.2 * medalAt[ring], 0.28 * medalAt[ring]);
        g.fill();
    }
    // The pile: fine weft lines, and wear where the feet go.
    g.fillStyle(0x000000);
    g.globalAlpha(0.1);
    g.beginPath();
    for (int i = 1; i < 60; ++i) {
        const double v = i / 60.0;
        g.rect(rugX(0.0, v), rugY(v), rugX(1.0, v) - rugX(0.0, v), 0.6);
    }
    g.fill();
    g.globalAlpha(1.0);
    pool(g, 420.0, 440.0, 150.0, 34.0, 0x1a0c08, 0.2, 8);
}

// The lamp's pool on the rug, and the dark at the room's edges.
void drawLight(Canvas& g) {
    pool(g, 600.0, 300.0, 560.0, 250.0, 0xffb060, 0.26, 16);
    pool(g, 600.0, 330.0, 300.0, 130.0, 0xffd08a, 0.1, 10);
}
void drawVignette(Canvas& g) {
    const double top = kStageTop, h = kStageBottom - kStageTop;
    g.fillStyle(0x040302);
    // (Steps too faint to change a dark pixel's every channel would
    // tint it; these are few and strong enough not to.)
    g.globalAlpha(0.04);
    for (int i = 0; i < 20; ++i) {
        const double reach = 240.0 * pow(1.0 - i / 20.0, 1.5);
        g.fillRect(0, top, reach, h);
        g.fillRect(kEdW - reach, top, reach, h);
    }
    for (int i = 0; i < 12; ++i) {
        g.fillRect(0, top, kEdW, 56.0 * (1.0 - i / 12.0));
        g.fillRect(0, kStageBottom - 28.0 * (1.0 - i / 12.0), kEdW, 28.0 * (1.0 - i / 12.0));
    }
    g.globalAlpha(1.0);
}

// --- The drums ----------------------------------------------------------------------------

// A shell's wood: 0 the green staves, 1 honey birch (the first snare,
// with dark inlays in its seams), 2 dark birch (the second).
int woodDark(int wood) const { return wood == 0 ? 0x061a0c : (wood == 1 ? 0x5a3210 : 0x1d0d07); }
int woodMid(int wood) const { return wood == 0 ? 0x175c2f : (wood == 1 ? 0xc0823a : 0x4d2415); }
int woodLit(int wood) const { return wood == 0 ? 0x4aa85c : (wood == 1 ? 0xf2c57c : 0x8a4a2c); }

// One stave's colour at angle `a` round the shell (pi the left, 0 the
// right), under a lamp up and to the left.
int staveColour(int wood, double a, int seed) const {
    const double lit = pow(max(0.0, cos(a - 0.62 * pi)), 1.4);
    const double vary = (grainAt(seed) - 0.5) * 0.16;
    const double b = clamp(0.1 + 0.9 * lit + vary, 0.0, 1.0);
    return b < 0.5 ? blend(woodDark(wood), woodMid(wood), b * 2.0)
                   : blend(woodMid(wood), woodLit(wood), (b - 0.5) * 1.5);
}

// A hoop's dark wood, lit from above.
void hoopFill(Canvas& g, double y0, double y1) {
    g.linearGradient(0, y0, 0, y1, 0x8a4326, 0x3a160c);
}

// The rope: crossed pairs between two hoops, each pair drawn in to a
// knot at its waist. Points are given by a (the angle round the shell)
// on the two hoops' rings.
void lacing(Canvas& g, double cx, double topY, double topRx, double topRy, double bottomY,
            double bottomRx, double bottomRy, int pairs, double lit) {
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 2 && lit <= 0.01) break;
        const double off = pass == 0 ? 1.2 : 0.0;
        g.strokeStyle(pass == 0 ? 0x000000 : (pass == 1 ? kRope : kBrassLit));
        g.globalAlpha(pass == 0 ? 0.42 : (pass == 1 ? 0.95 : clamp(lit, 0.0, 1.0) * 0.8));
        g.lineWidth(pass == 0 ? 1.9 : (pass == 1 ? 1.15 : 2.0));
        g.lineJoin(LineJoin::Round);
        g.beginPath();
        for (int k = 0; k < pairs; ++k) {
            const double a0 = pi * (1.0 - (k + 0.08) / pairs);
            const double a1 = pi * (1.0 - (k + 0.92) / pairs);
            const double am = 0.5 * (a0 + a1);
            const double tx0 = cx + topRx * cos(a0), ty0 = topY + topRy * sin(a0);
            const double tx1 = cx + topRx * cos(a1), ty1 = topY + topRy * sin(a1);
            const double bx0 = cx + bottomRx * cos(a0), by0 = bottomY + bottomRy * sin(a0);
            const double bx1 = cx + bottomRx * cos(a1), by1 = bottomY + bottomRy * sin(a1);
            const double kx = cx + 0.5 * (topRx + bottomRx) * cos(am);
            const double ky = 0.5 * (topY + topRy * sin(am) + bottomY + bottomRy * sin(am));
            const double waist = 0.07 * (by0 + by1 - ty0 - ty1) * 0.5;
            g.moveTo(tx0 + off, ty0 + off);
            g.lineTo(kx + off, ky - waist + off);
            g.lineTo(tx1 + off, ty1 + off);
            g.moveTo(bx0 + off, by0 + off);
            g.lineTo(kx + off, ky + waist + off);
            g.lineTo(bx1 + off, by1 + off);
            g.moveTo(kx + off, ky - waist + off);
            g.lineTo(kx + off, ky + waist + off);
        }
        g.stroke();
    }
    g.globalAlpha(1.0);
    // The knots, and the rope's turns through the hoops.
    g.fillStyle(0xfff6de);
    g.beginPath();
    for (int k = 0; k < pairs; ++k) {
        const double a0 = pi * (1.0 - (k + 0.08) / pairs);
        const double a1 = pi * (1.0 - (k + 0.92) / pairs);
        const double am = 0.5 * (a0 + a1);
        const double kx = cx + 0.5 * (topRx + bottomRx) * cos(am);
        const double ky = 0.5 * (topY + topRy * sin(am) + bottomY + bottomRy * sin(am));
        g.circle(kx, ky, 1.7);
        g.circle(cx + topRx * cos(a0), topY + topRy * sin(a0), 1.1);
        g.circle(cx + topRx * cos(a1), topY + topRy * sin(a1), 1.1);
        g.circle(cx + bottomRx * cos(a0), bottomY + bottomRy * sin(a0), 1.1);
        g.circle(cx + bottomRx * cos(a1), bottomY + bottomRy * sin(a1), 1.1);
    }
    g.fill();
    g.lineJoin(LineJoin::Miter);
}

// A coated head in its hoop, in the head's own plane (the caller has
// flattened the canvas): the hoop's top, the collar, the cream skin with
// the sticks' wear, and its light while it rings.
void headDisc(Canvas& g, int o, double r, double wear) {
    const double e = liveEnergy(o);
    g.linearGradient(0, -r - 4.0, 0, r + 4.0, 0x9a4e2c, 0x4a1e10);
    g.fillCircle(0, 0, r + 3.4);
    g.strokeStyle(0xd58a58);
    g.globalAlpha(0.5);
    g.lineWidth(0.8);
    g.strokeArc(0, 0, r + 2.9, 1.02 * pi, 1.7 * pi);
    g.globalAlpha(1.0);
    g.fillStyle(0xb9ab8a);
    g.fillCircle(0, 0, r);
    g.radialGradient(-0.3 * r, -0.36 * r, 0.1 * r, 1.25 * r, 0xfbf5e4, 0xd6c8a6);
    g.fillCircle(0, 0, r - 2.2);
    // Where the sticks land.
    glow(g, 0.0, 0.0, wear * r, 0x6e5f48, 0.11, 7);
    g.strokeStyle(0x8f8061);
    g.globalAlpha(0.3);
    g.lineWidth(0.6);
    g.strokeCircle(0, 0, r - 5.5);
    g.globalAlpha(1.0);
    if (e > 0.004) {
        g.fillStyle(kAmber);
        g.globalAlpha(0.34 * e);
        g.fillCircle(0, 0, r - 2.2);
        // A ripple running out as the drum dies away.
        g.setStroke(0xfff0c4, 1.3);
        for (int ring = 0; ring < 2; ++ring) {
            const double at = clamp(1.0 - e * (ring == 0 ? 0.9 : 0.55), 0.06, 1.0);
            g.globalAlpha(0.75 * e);
            g.strokeCircle(0, 0, (r - 4.0) * at);
        }
        g.globalAlpha(1.0);
    }
}

// What marks a piece out, in its own plane: the zone under the pointer,
// a rim for the piece under it, and a gold ring for the chosen group's.
void marks(Canvas& g, int o, double r) {
    const bool held = dragging == 2 || dragging == 4;
    const bool hot = held ? heldPiece == o : (hotPiece == o && !hotPedal);
    if (pieceGroup[o] == selGroup) {
        g.strokeStyle(kAmber);
        g.globalAlpha(0.2);
        g.lineWidth(6.0);
        g.strokeCircle(0, 0, r + 5.0);
        g.strokeStyle(kBrassLit);
        g.globalAlpha(0.85);
        g.lineWidth(1.1);
        g.strokeCircle(0, 0, r + 5.0);
        g.globalAlpha(1.0);
    }
    if (!hot) return;
    if (!held && hotInner >= 0.0 && hotOuter > hotInner && hotOuter - hotInner < 0.99) {
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.16);
        g.lineWidth((hotOuter - hotInner) * r);
        g.strokeCircle(0, 0, 0.5 * (hotOuter + hotInner) * r);
        g.globalAlpha(0.5);
        g.lineWidth(0.7);
        g.strokeCircle(0, 0, hotOuter * r);
        if (hotInner > 0.0) {
            g.strokeCircle(0, 0, hotInner * r);
        }
    }
    if (!held && o == kKick && (hotInner == -1.0 || hotInner == -2.0)) {
        // The kick's two beaters: the upper part of the head, or the rest.
        const double cut = asin(0.3);
        g.fillStyle(0xffffff);
        g.globalAlpha(0.13);
        g.beginPath();
        if (hotInner == -2.0)
            g.arc(0, 0, r - 2.0, pi + cut, twoPi - cut);
        else
            g.arc(0, 0, r - 2.0, -cut, pi + cut);
        g.closePath();
        g.fill();
    }
    g.strokeStyle(0xffffff);
    g.globalAlpha(0.9);
    g.lineWidth(1.3);
    g.strokeCircle(0, 0, r + 1.6);
    g.globalAlpha(1.0);
}

// An upright drum: its shadow, the staves round the near side under the
// lamp, the two hoops, the rope, and the head.
void drawDrum(Canvas& g, int o, int wood, int staves, int pairs) {
    const double cx = pieceX[o], cy = pieceY[o];
    const double rx = pieceR[o], ry = rx * pieceFlat[o];
    const double h = pieceDepth[o];
    const double bx = rx * 0.955, by = ry * 0.955;
    const double e = liveEnergy(o);
    const double hoop = h > 50.0 ? 7.0 : 5.5;
    pool(g, cx + 12.0, cy + h + by * 0.7 + 4.0, rx * 1.3, ry * 1.0, 0x000000, 0.42, 9);
    // The staves.
    for (int i = 0; i < staves; ++i) {
        const double a0 = pi * (1.0 - static_cast<double>(i) / staves);
        const double a1 = pi * (1.0 - static_cast<double>(i + 1) / staves);
        const int colour = staveColour(wood, 0.5 * (a0 + a1), o * 31 + i);
        g.linearGradient(0, cy, 0, cy + h + by, blend(colour, woodLit(wood), 0.16),
                         blend(colour, woodDark(wood), 0.42));
        g.beginPath();
        g.moveTo(cx + rx * cos(a0), cy + ry * sin(a0));
        g.lineTo(cx + rx * cos(a1), cy + ry * sin(a1));
        g.lineTo(cx + bx * cos(a1), cy + h + by * sin(a1));
        g.lineTo(cx + bx * cos(a0), cy + h + by * sin(a0));
        g.closePath();
        g.fill();
    }
    // Their seams (the first snare's are dark inlays), and the grain.
    g.strokeStyle(wood == 1 ? 0x4a1c10 : 0x030a05);
    g.globalAlpha(wood == 1 ? 0.9 : 0.5);
    g.lineWidth(wood == 1 ? 2.0 : 0.7);
    g.beginPath();
    for (int i = 1; i < staves; ++i) {
        const double a = pi * (1.0 - static_cast<double>(i) / staves);
        g.moveTo(cx + rx * cos(a), cy + ry * sin(a));
        g.lineTo(cx + bx * cos(a), cy + h + by * sin(a));
    }
    g.stroke();
    g.strokeStyle(woodLit(wood));
    g.globalAlpha(0.16);
    g.lineWidth(0.6);
    g.beginPath();
    for (int i = 0; i < staves * 2; ++i) {
        const double a = pi * (1.0 - (i + 0.2 + 0.6 * grainAt(o * 53 + i)) / (staves * 2.0));
        const double t0 = 0.1 + 0.3 * grainAt(o * 59 + i);
        const double t1 = t0 + 0.25 + 0.3 * grainAt(o * 61 + i);
        g.moveTo(cx + lerp(rx, bx, t0) * cos(a), cy + h * t0 + lerp(ry, by, t0) * sin(a));
        g.lineTo(cx + lerp(rx, bx, t1) * cos(a), cy + h * t1 + lerp(ry, by, t1) * sin(a));
    }
    g.stroke();
    g.globalAlpha(1.0);
    // The bottom hoop, then the top one's face.
    hoopFill(g, cy + h - hoop, cy + h + by);
    bandPath(g, cx, cy + h - hoop, cy + h, bx + 1.6, by + 0.8);
    g.fill();
    hoopFill(g, cy, cy + ry + hoop);
    bandPath(g, cx, cy, cy + hoop, rx + 2.2, ry + 1.2);
    g.fill();
    g.strokeStyle(0xd58a58);
    g.globalAlpha(0.45);
    g.lineWidth(0.7);
    g.beginPath();
    halfRing(g, cx, cy + h - hoop + 0.6, bx + 1.4, by + 0.7, true, true);
    g.stroke();
    g.strokeStyle(0x000000);
    g.globalAlpha(0.5);
    g.lineWidth(1.0);
    g.beginPath();
    halfRing(g, cx, cy + hoop + 0.6, rx + 1.2, ry + 0.6, true, true);
    g.stroke();
    g.globalAlpha(1.0);
    lacing(g, cx, cy + hoop * 0.55, rx + 2.4, ry + 1.3, cy + h - hoop * 0.5, bx + 1.9, by + 1.0,
           pairs, e);
    // The head.
    g.save();
    g.translate(cx, cy);
    g.scale(1.0, pieceFlat[o]);
    headDisc(g, o, rx - 1.0, o == kSnare1 || o == kSnare2 ? 0.5 : 0.42);
    marks(g, o, rx + 2.4);
    g.restore();
}

// A snare's wires, seen under its bottom hoop: silver ends that shimmer
// as the bed rattles, and the strainer's lever on the shell, up with
// the wires on and dropped with them thrown off.
void drawWires(Canvas& g, int o, double amount, double rattle) {
    const double cx = pieceX[o], cy = pieceY[o] + pieceDepth[o];
    const double bx = pieceR[o] * 0.955, by = bx * pieceFlat[o];
    const bool on = amount > 0.0;
    if (on) {
        if (rattle > 0.01) pool(g, cx, cy + by + 3.0, bx * 0.9, 9.0, 0xdfe9f4, 0.3 * rattle, 7);
        g.strokeStyle(blend(0x9aa3ad, 0xffffff, rattle));
        g.globalAlpha(0.8 + 0.2 * rattle);
        g.lineWidth(1.1);
        g.beginPath();
        for (int i = 0; i < 15; ++i) {
            const double a = pi * (0.5 + (i - 7.0) * 0.045);
            const double x = cx + bx * cos(a), y = cy + by * sin(a);
            g.moveTo(x, y + 1.0);
            g.lineTo(x, y + 5.4 + 2.2 * rattle * grainAt(i + 5));
        }
        g.stroke();
        g.globalAlpha(1.0);
    }
    // The strainer, on the right of the shell.
    const double a = 0.2 * pi;
    const double sx = pieceX[o] + pieceR[o] * 0.98 * cos(a);
    const double sy = pieceY[o] + pieceR[o] * pieceFlat[o] * sin(a) + pieceDepth[o] * 0.5;
    g.linearGradient(0, sy - 7.0, 0, sy + 7.0, 0xb9bcc2, 0x44464b);
    g.fillRoundRect(sx - 3.2, sy - 6.0, 6.4, 12.0, 1.5);
    g.lineCap(LineCap::Round);
    g.setStroke(on ? 0xe6eaef : 0x7b7f86, 2.0);
    g.beginPath();
    g.moveTo(sx, sy - 2.0);
    if (on)
        g.lineTo(sx + 1.5, sy - 11.0);
    else
        g.lineTo(sx + 8.5, sy + 4.0);
    g.stroke();
    g.lineCap(LineCap::Butt);
    g.fillStyle(on ? blend(0xcfd6de, 0xffffff, rattle) : 0x3a2a22);
    g.fillCircle(sx, sy + 3.2, 1.3);
}

// Three chrome legs under a drum, to the floor.
void drawLegs(Canvas& g, int o, double reach) {
    const double cx = pieceX[o];
    const double floorY = pieceY[o] + pieceDepth[o] + pieceR[o] * pieceFlat[o];
    const double from = pieceY[o] + pieceDepth[o] * 0.45;
    const double rx = pieceR[o];
    tube(g, cx - rx * 0.9, from + 4.0, cx - rx * 0.9 - reach, floorY + reach * 0.55, 2.4);
    tube(g, cx + rx * 0.9, from + 4.0, cx + rx * 0.9 + reach, floorY + reach * 0.55, 2.4);
    g.fillStyle(0x0b0b0c);
    g.beginPath();
    g.circle(cx - rx * 0.9 - reach, floorY + reach * 0.55, 2.8);
    g.circle(cx + rx * 0.9 + reach, floorY + reach * 0.55, 2.8);
    g.fill();
}

// The kick, lying toward the stool: the top of its shell running away,
// roped between its two hoops, the head facing the drummer, and the
// pedal with its beater.
void drawKick(Canvas& g) {
    const int o = kKick;
    const double cx = pieceX[o], cy = pieceY[o];
    const double rx = pieceR[o], ry = rx * pieceFlat[o];
    const double fy = cy - kKickLength;
    const double fx = rx * 0.88, fry = ry * 0.88;
    const double e = liveEnergy(o);
    pool(g, cx + 10.0, cy + ry * 0.55, rx * 1.5, ry * 0.95, 0x000000, 0.5, 10);
    // The spurs.
    tube(g, cx - rx * 0.88, cy - kKickLength * 0.72, cx - rx * 1.2, cy - kKickLength * 0.3, 2.6);
    tube(g, cx + rx * 0.88, cy - kKickLength * 0.72, cx + rx * 1.2, cy - kKickLength * 0.3, 2.6);
    // The staves, from the far hoop to the near one over the top.
    const int staves = 18;
    for (int i = 0; i < staves; ++i) {
        const double a0 = pi * (1.0 - static_cast<double>(i) / staves);
        const double a1 = pi * (1.0 - static_cast<double>(i + 1) / staves);
        const int colour = staveColour(0, 0.5 * (a0 + a1), i + 3);
        g.linearGradient(0, fy - fry, 0, cy, blend(colour, woodDark(0), 0.3),
                         blend(colour, woodLit(0), 0.12));
        g.beginPath();
        g.moveTo(cx + fx * cos(a0), fy - fry * sin(a0));
        g.lineTo(cx + fx * cos(a1), fy - fry * sin(a1));
        g.lineTo(cx + rx * cos(a1), cy - ry * sin(a1));
        g.lineTo(cx + rx * cos(a0), cy - ry * sin(a0));
        g.closePath();
        g.fill();
    }
    g.strokeStyle(0x030a05);
    g.globalAlpha(0.5);
    g.lineWidth(0.7);
    g.beginPath();
    for (int i = 1; i < staves; ++i) {
        const double a = pi * (1.0 - static_cast<double>(i) / staves);
        g.moveTo(cx + fx * cos(a), fy - fry * sin(a));
        g.lineTo(cx + rx * cos(a), cy - ry * sin(a));
    }
    g.stroke();
    // The lamp along the top of the shell.
    g.strokeStyle(0xd8ffc0);
    g.globalAlpha(0.1);
    g.lineWidth(9.0);
    g.strokeLine(cx - fx * 0.36, fy - fry * 0.93, cx - rx * 0.36, cy - ry * 0.93);
    g.globalAlpha(1.0);
    // The far hoop and the near one's edge, as bands over the top.
    for (int end = 0; end < 2; ++end) {
        const double y = end == 0 ? fy : cy;
        const double hx = end == 0 ? fx + 1.5 : rx + 3.0;
        const double hy = end == 0 ? fry + 1.0 : ry + 2.0;
        const double thick = end == 0 ? 6.0 : 8.0;
        hoopFill(g, y - hy - thick, y);
        g.beginPath();
        halfRing(g, cx, y - thick, hx, -hy, true, true);
        halfRing(g, cx, y, hx, -hy, false, false);
        g.closePath();
        g.fill();
        g.strokeStyle(0xd58a58);
        g.globalAlpha(0.5);
        g.lineWidth(0.8);
        g.beginPath();
        halfRing(g, cx, y - thick + 0.6, hx - 0.4, -hy, true, true);
        g.stroke();
        g.globalAlpha(1.0);
    }
    lacing(g, cx, fy - 1.0, fx + 2.2, -(fry + 1.6), cy - 8.0, rx + 3.4, -(ry + 2.6), 7, e);
    // The head, with the beater's mark.
    g.save();
    g.translate(cx, cy);
    g.scale(1.0, pieceFlat[o]);
    headDisc(g, o, rx - 1.0, 0.36);
    marks(g, o, rx + 2.4);
    g.restore();
    // The pedal: its plate on the rug, the board, the cam and the beater,
    // which lies back at rest and meets the head as the drum sounds.
    const double py = cy + ry;
    g.fillStyle(0x000000);
    g.globalAlpha(0.45);
    g.fillRoundRect(cx - 12.0, py + 2.0, 30.0, 37.0, 4.0);
    g.globalAlpha(1.0);
    g.linearGradient(cx - 13.0, 0, cx + 13.0, 0, 0x7d8188, 0x2c2e32);
    g.beginPath();
    g.moveTo(cx - 8.0, py - 3.0);
    g.lineTo(cx + 8.0, py - 3.0);
    g.lineTo(cx + 12.5, py + 35.0);
    g.lineTo(cx - 12.5, py + 35.0);
    g.closePath();
    g.fill();
    g.strokeStyle(0x15161a);
    g.globalAlpha(0.6);
    g.lineWidth(1.0);
    g.beginPath();
    for (int i = 0; i < 7; ++i) {
        const double t = (i + 1.0) / 9.0;
        g.moveTo(cx - 6.0 - 4.0 * t, py + 35.0 * t);
        g.lineTo(cx + 6.0 + 4.0 * t, py + 35.0 * t);
    }
    g.stroke();
    g.globalAlpha(1.0);
    g.fillStyle(0x191a1d);
    g.fillRoundRect(cx - 13.5, py + 28.0, 27.0, 9.0, 2.5);
    const double by = cy + 30.0 - 20.0 * clamp(e * 1.6, 0.0, 1.0);
    tube(g, cx, py - 2.0, cx, by + 6.0, 2.4);
    g.fillStyle(0x000000);
    g.globalAlpha(0.35);
    g.fillEllipse(cx + 3.0, by + 4.0, 9.0, 8.0);
    g.globalAlpha(1.0);
    g.linearGradient(cx - 8.0, 0, cx + 8.0, 0, 0xf4ecd8, 0x9c8f76);
    g.fillRoundRect(cx - 7.5, by - 8.0, 15.0, 15.0, 5.0);
    g.strokeStyle(0x5b5140);
    g.globalAlpha(0.5);
    g.lineWidth(0.7);
    g.stroke();
    g.globalAlpha(1.0);
    g.linearGradient(0, py - 8.0, 0, py + 2.0, 0xb9bcc2, 0x3b3d42);
    g.fillRoundRect(cx - 9.0, py - 7.0, 18.0, 8.0, 2.0);
}

// The toms' mount on the kick: a post and a bar, with the arms that the
// splash and the accent bell hang from.
void drawMount(Canvas& g) {
    tube(g, 600.0, 296.0, 600.0, 232.0, 4.0);
    tube(g, 498.0, 240.0, 708.0, 240.0, 3.4);
    tube(g, 540.0, 238.0, 530.0, 104.0, 2.2);
    tube(g, 660.0, 238.0, 668.0, 102.0, 2.2);
}

// The cowbell on its clamp, its mouth toward the stool.
void drawCowbell(Canvas& g) {
    const int o = kCowbell;
    const double x = pieceX[o], y = pieceY[o];
    const double e = liveEnergy(o);
    const bool held = dragging == 2 || dragging == 4;
    const bool hot = held ? heldPiece == o : hotPiece == o;
    tube(g, x - 8.0, y - 4.0, x - 30.0, y - 12.0, 2.4);
    g.save();
    g.translate(x, y);
    g.rotate(0.2);
    g.fillStyle(0x000000);
    g.globalAlpha(0.4);
    g.fillRoundRect(-15.0, -7.0, 36.0, 22.0, 3.0);
    g.globalAlpha(1.0);
    g.linearGradient(0, -11.0, 0, 12.0, 0xd9b869, 0x6a4a1c);
    g.beginPath();
    g.moveTo(-17.0, -6.5);
    g.lineTo(17.0, -10.5);
    g.lineTo(19.0, 11.0);
    g.lineTo(-17.0, 6.5);
    g.closePath();
    g.fill();
    g.strokeStyle(pieceGroup[o] == selGroup ? kBrassLit : 0x3a2608);
    g.globalAlpha(pieceGroup[o] == selGroup ? 0.9 : 0.6);
    g.lineWidth(pieceGroup[o] == selGroup ? 1.2 : 0.8);
    g.stroke();
    g.globalAlpha(1.0);
    // Its mouth, and the light along its upper edge.
    g.fillStyle(0x1c1206);
    g.fillEllipse(18.0, 0.3, 3.4, 10.4);
    g.strokeStyle(0xfff0c0);
    g.globalAlpha(0.6);
    g.lineWidth(0.9);
    g.strokeLine(-16.0, -5.6, 16.5, -9.5);
    if (e > 0.004) {
        g.fillStyle(kBrassLit);
        g.globalAlpha(0.5 * e);
        g.beginPath();
        g.moveTo(-17.0, -6.5);
        g.lineTo(17.0, -10.5);
        g.lineTo(19.0, 11.0);
        g.lineTo(-17.0, 6.5);
        g.closePath();
        g.fill();
    }
    if (hot) {
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.9);
        g.lineWidth(1.3);
        g.strokeRoundRect(-20.0, -13.5, 42.0, 27.5, 4.0);
    }
    g.globalAlpha(1.0);
    g.restore();
}

// --- The cymbals --------------------------------------------------------------------------

int bronzeLit(int kind) const {
    return kind == 0 ? 0xf6dc92 : (kind == 1 ? 0xc7a25c : (kind == 2 ? 0xecc277 : 0xf3d684));
}
int bronzeDeep(int kind) const {
    return kind == 0 ? 0xa47628 : (kind == 1 ? 0x67481c : (kind == 2 ? 0x8e5a22 : 0xa9822f));
}

// The stands: a tube up from three feet and a boom to the plate's
// middle. Drawn before the drums, which hide what stands behind them.
void drawStands(Canvas& g) {
    for (int o = kRide1; o <= kChina2; ++o) {
        if (standX[o] <= 0.0) continue;
        const double bx = standX[o], by = standY[o];
        const double elbow = min(by - 46.0, pieceY[o] + 64.0);
        tripod(g, bx, by, 17.0);
        tube(g, bx, by - 8.0, bx, elbow, 3.6);
        tube(g, bx, elbow, pieceX[o], pieceY[o] + 2.0, 2.6);
        g.fillStyle(0x17181a);
        g.fillCircle(bx, elbow, 3.6);
    }
    // The hi-hat's, from its pedal, and the snares' and the floor tom's.
    tripod(g, pieceX[kHat], kPedalToe - 2.0, 20.0);
    tube(g, pieceX[kHat], kPedalToe - 8.0, pieceX[kHat], pieceY[kHat] + 4.0, 3.8);
    drawLegs(g, kSnare1, 10.0);
    drawLegs(g, kSnare2, 10.0);
    drawLegs(g, kTomFloor, 6.0);
}

// One plate, in its own plane (the caller has leaned and flattened the
// canvas): its edge, the bronze under the lamp, the lathe's grooves, the
// hammer's marks, two cones of light, and the bell.
void plate(Canvas& g, int o, double r, bool under) {
    const int kind = pieceBronze[o];
    const int lit = bronzeLit(kind), deep = bronzeDeep(kind);
    const double bell = pieceBell[o] * r;
    const double thick = 1.7 / pieceFlat[o];
    g.fillStyle(0x3a2710);
    g.fillCircle(0, thick, r);
    g.radialGradient(-0.2 * r, -0.3 * r, 0.12 * r, 1.2 * r, blend(lit, deep, 0.25), deep);
    g.fillCircle(0, 0, r);
    if (under) {
        g.strokeStyle(lit);
        g.globalAlpha(0.5);
        g.lineWidth(0.9);
        g.strokeArc(0, 0, r - 0.5, 0.05 * pi, 0.95 * pi);
        g.globalAlpha(1.0);
        return;
    }
    // The grooves: dark and light rings, unevenly spaced.
    const int rings = r > 40.0 ? 15 : 9;
    for (int pass = 0; pass < 2; ++pass) {
        g.strokeStyle(pass == 0 ? 0x2a1904 : 0xfff3c6);
        g.globalAlpha(pass == 0 ? (kind == 1 ? 0.3 : 0.2) : 0.17);
        g.lineWidth(pass == 0 ? 0.9 : 0.6);
        for (int j = 0; j < rings; ++j) {
            const double at = (j + 0.25 + 0.5 * grainAt(o * 17 + j) + pass * 0.4) / rings;
            g.strokeCircle(0, 0, bell + (r - bell) * clamp(at, 0.02, 0.985));
        }
    }
    // The hammer's marks.
    const int dents = r > 40.0 ? (kind == 1 ? 70 : 44) : 16;
    for (int pass = 0; pass < 2; ++pass) {
        g.fillStyle(pass == 0 ? 0x2a1904 : 0xfff3c6);
        g.globalAlpha(pass == 0 ? 0.16 : 0.2);
        g.beginPath();
        for (int j = 0; j < dents; ++j) {
            const double at = bell + (r - bell) * (0.08 + 0.86 * grainAt(o * 29 + j));
            const double a = twoPi * grainAt(o * 37 + j * 3);
            const double size = 0.9 + 1.3 * grainAt(o * 41 + j);
            g.circle(at * cos(a) + (pass == 0 ? 0.0 : -0.5), at * sin(a) + (pass == 0 ? 0.0 : -0.8),
                     pass == 0 ? size : size * 0.55);
        }
        g.fill();
    }
    // The lamp's two cones across the plate, and the shade beside them.
    g.fillStyle(0x1e1203);
    g.globalAlpha(0.13);
    for (int side = 0; side < 2; ++side) {
        g.beginPath();
        g.moveTo(0, 0);
        g.arc(0, 0, r * 0.985, -0.62 + side * pi, 0.1 + side * pi);
        g.closePath();
        g.fill();
    }
    g.fillStyle(0xfff6d2);
    for (int side = 0; side < 2; ++side) {
        const double phi = -2.05 + side * pi;
        const double weight = side == 0 ? 1.0 : 0.62;
        g.globalAlpha(0.15 * weight);
        g.beginPath();
        g.moveTo(0, 0);
        g.arc(0, 0, r * 0.985, phi - 0.3, phi + 0.3);
        g.closePath();
        g.fill();
        g.globalAlpha(0.2 * weight);
        g.beginPath();
        g.moveTo(0, 0);
        g.arc(0, 0, r * 0.985, phi - 0.14, phi + 0.14);
        g.closePath();
        g.fill();
        g.globalAlpha(0.3 * weight);
        g.beginPath();
        g.moveTo(0, 0);
        g.arc(0, 0, r * 0.985, phi - 0.045, phi + 0.045);
        g.closePath();
        g.fill();
    }
    g.globalAlpha(1.0);
    if (kind == 2) {
        // A china's flange turns up: shaded where it rises, with a
        // bright fold and a lit far edge.
        g.strokeStyle(0x3a2208);
        g.globalAlpha(0.42);
        g.lineWidth(0.17 * r);
        g.strokeArc(0, 0, 0.9 * r, -0.08 * pi, 1.08 * pi);
        g.strokeStyle(0xfff3c6);
        g.globalAlpha(0.28);
        g.strokeArc(0, 0, 0.9 * r, 1.14 * pi, 1.86 * pi);
        g.globalAlpha(0.85);
        g.lineWidth(1.1);
        g.strokeCircle(0, 0, 0.805 * r);
        g.globalAlpha(1.0);
    }
    // The edge's light.
    g.strokeStyle(lit);
    g.globalAlpha(0.75);
    g.lineWidth(1.0);
    g.strokeCircle(0, 0, r - 0.5);
    g.strokeStyle(0xfffbe6);
    g.globalAlpha(0.8);
    g.lineWidth(1.2);
    g.strokeArc(0, 0, r - 0.6, 1.08 * pi, 1.5 * pi);
    g.globalAlpha(1.0);
    // The bell: its foot's shade, and the dome (a china's has a flat
    // top), raised toward the lamp.
    const double rise = bell * 0.3 / pieceFlat[o];
    g.fillStyle(0x1e1203);
    g.globalAlpha(0.4);
    g.fillCircle(0.06 * bell, 0.1 * bell, bell * 1.07);
    g.globalAlpha(1.0);
    g.radialGradient(-0.32 * bell, -rise - 0.36 * bell, 0.08 * bell, 1.25 * bell,
                     blend(lit, 0xffffff, 0.35), deep);
    g.fillCircle(0, -rise * 0.5, bell);
    if (kind == 2) {
        g.linearGradient(0, -rise - bell, 0, -rise + bell, blend(lit, 0xffffff, 0.3),
                         blend(lit, deep, 0.6));
        g.fillCircle(0, -rise, bell * 0.72);
    }
    g.fillStyle(0xffffff);
    g.globalAlpha(0.5);
    g.fillCircle(-0.34 * bell, -rise * 0.5 - 0.4 * bell, bell * 0.2);
    g.globalAlpha(1.0);
}

// The felt and the wing nut on a plate's middle.
void wingNut(Canvas& g, double y) {
    g.fillStyle(0x0b0b0c);
    g.fillEllipse(0, y, 4.6, 2.6);
    g.lineCap(LineCap::Round);
    g.setStroke(0xc5c9cf, 1.5);
    g.strokeLine(-4.2, y - 3.4, 4.2, y - 1.8);
    g.lineCap(LineCap::Butt);
    g.fillStyle(0xeef0f3);
    g.fillCircle(0, y - 2.6, 1.5);
}

// A cymbal on its stand: it tips and shines as it rings, and a hand on
// it darkens it.
void drawCymbal(Canvas& g, int o) {
    const double e = clamp(liveEnergy(o), 0.0, 1.0);
    const double r = pieceR[o];
    const double way = o % 2 == 0 ? 1.0 : -1.0;
    const bool damped =
        dragging == 4 && heldPiece >= 0 && chokes(o) && handSet(o) == handSet(heldPiece);
    // Its shade on what lies below.
    pool(g, pieceX[o] + 14.0, pieceY[o] + 22.0, r * 0.95, r * pieceFlat[o] * 0.9, 0x000000, 0.22,
         7);
    g.save();
    g.translate(pieceX[o], pieceY[o]);
    g.rotate(pieceLean[o] + 0.035 * e * way);
    g.scale(1.0, pieceFlat[o] * (1.0 + 0.1 * e * way));
    plate(g, o, r, false);
    if (e > 0.004) {
        g.fillStyle(kBrassLit);
        g.globalAlpha(0.3 * e);
        g.fillCircle(0, 0, r);
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.5 * e);
        g.lineWidth(1.4);
        g.strokeCircle(0, 0, r * clamp(1.0 - 0.6 * e, 0.3, 1.0));
        g.globalAlpha(1.0);
    }
    if (damped) {
        g.fillStyle(0x0a0603);
        g.globalAlpha(0.45);
        g.fillCircle(0, 0, r);
        g.globalAlpha(1.0);
    }
    marks(g, o, r);
    g.restore();
    g.save();
    g.translate(pieceX[o], pieceY[o]);
    wingNut(g, -pieceBell[o] * r * 0.3 - 1.5);
    g.restore();
    if (damped && o == heldPiece) drawHand(g, pieceX[o], pieceY[o] + r * pieceFlat[o] * 0.86);
}

// The hand that chokes a cymbal: a palm on its near edge and four
// fingers over it.
void drawHand(Canvas& g, double x, double y) {
    g.lineCap(LineCap::Round);
    for (int pass = 0; pass < 2; ++pass) {
        g.strokeStyle(pass == 0 ? 0x000000 : 0xe9c9a4);
        g.fillStyle(pass == 0 ? 0x000000 : 0xe9c9a4);
        g.globalAlpha(pass == 0 ? 0.4 : 1.0);
        const double off = pass == 0 ? 1.6 : 0.0;
        g.lineWidth(4.2);
        g.beginPath();
        for (int f = 0; f < 4; ++f) {
            g.moveTo(x - 7.5 + f * 5.0 + off, y + 2.0 + off);
            g.lineTo(x - 9.5 + f * 5.6 + off, y - 11.0 - (f == 1 || f == 2 ? 3.0 : 0.0) + off);
        }
        g.moveTo(x + 9.0 + off, y + 5.0 + off);
        g.lineTo(x + 15.0 + off, y - 1.0 + off);
        g.stroke();
        g.fillEllipse(x + off, y + 6.0 + off, 10.5, 7.0);
    }
    g.globalAlpha(1.0);
    g.lineCap(LineCap::Butt);
}

// The hi-hat: the bottom plate, the top one above it by as much as the
// pedal is up, and the rod and clutch through both.
void drawHat(Canvas& g) {
    const int o = kHat;
    const double e = clamp(liveEnergy(o), 0.0, 1.0);
    const double r = pieceR[o];
    const double up = pedalUp();
    const double gap = 2.0 + 16.0 * up;
    pool(g, pieceX[o] + 12.0, pieceY[o] + 24.0, r * 0.95, r * pieceFlat[o] * 0.9, 0x000000, 0.25,
         7);
    g.save();
    g.translate(pieceX[o], pieceY[o] + 3.0);
    g.rotate(pieceLean[o]);
    g.scale(1.0, pieceFlat[o]);
    plate(g, o, r - 0.5, true);
    g.restore();
    // The dark between the plates.
    if (gap > 3.0) {
        g.save();
        g.translate(pieceX[o], pieceY[o] + 2.0 - gap * 0.4);
        g.rotate(pieceLean[o]);
        g.scale(1.0, pieceFlat[o]);
        g.fillStyle(0x070504);
        g.globalAlpha(0.55);
        g.fillCircle(0, 0, r - 2.0);
        g.globalAlpha(1.0);
        g.restore();
    }
    g.save();
    g.translate(pieceX[o], pieceY[o] + 3.0 - gap);
    g.rotate(pieceLean[o] + 0.03 * e);
    g.scale(1.0, pieceFlat[o] * (1.0 + 0.07 * e));
    plate(g, o, r, false);
    if (e > 0.004) {
        g.fillStyle(kBrassLit);
        g.globalAlpha(0.3 * e);
        g.fillCircle(0, 0, r);
        g.strokeStyle(0xffffff);
        g.globalAlpha(0.5 * e);
        g.lineWidth(1.4);
        g.strokeCircle(0, 0, r * clamp(1.0 - 0.6 * e, 0.3, 1.0));
        g.globalAlpha(1.0);
    }
    marks(g, o, r);
    g.restore();
    // The rod and the clutch.
    const double top = pieceY[o] + 3.0 - gap - pieceBell[o] * r * 0.3;
    tube(g, pieceX[o], top, pieceX[o], top - 24.0, 2.0);
    g.linearGradient(pieceX[o] - 4.0, 0, pieceX[o] + 4.0, 0, 0xd0d4da, 0x4a4c51);
    g.fillRoundRect(pieceX[o] - 3.6, top - 7.0, 7.2, 7.0, 1.5);
    g.fillStyle(0x0b0b0c);
    g.fillEllipse(pieceX[o], top, 4.6, 2.4);
}

// The hi-hat's pedal: hinged at the heel, its toe as high as the pedal
// is up, over its shadow on the rug.
void drawHatPedal(Canvas& g) {
    const double up = pedalUp();
    const double toe = kPedalToe - 15.0 * up;
    const double x = kPedalX;
    const bool hot = dragging == 3 || (dragging == 0 && hotPiece == kHat && hotPedal);
    // The link from the stand's foot, and the base plate.
    tube(g, pieceX[kHat], kPedalToe - 6.0, x, kPedalToe + 2.0, 2.6);
    g.fillStyle(0x000000);
    g.globalAlpha(0.5);
    g.beginPath();
    g.moveTo(x - 9.0, kPedalToe + 3.0);
    g.lineTo(x + 13.0, kPedalToe + 3.0);
    g.lineTo(x + 17.0, kPedalHeel + 5.0);
    g.lineTo(x - 12.0, kPedalHeel + 5.0);
    g.closePath();
    g.fill();
    g.globalAlpha(1.0);
    g.fillStyle(0x191a1d);
    g.fillRoundRect(x - 13.5, kPedalHeel - 9.0, 27.0, 13.0, 3.0);
    // The board.
    g.linearGradient(x - 12.0, 0, x + 12.0, 0, 0x9da1a8, 0x34363b);
    g.beginPath();
    g.moveTo(x - 8.0, toe);
    g.lineTo(x + 8.0, toe);
    g.lineTo(x + 11.5, kPedalHeel - 7.0);
    g.lineTo(x - 11.5, kPedalHeel - 7.0);
    g.closePath();
    g.fill();
    if (hot || selGroup == 3) {
        g.strokeStyle(hot ? 0xffffff : kBrassLit);
        g.globalAlpha(hot ? 0.9 : 0.7);
        g.lineWidth(hot ? 1.3 : 1.0);
        g.stroke();
        g.globalAlpha(1.0);
    }
    g.strokeStyle(0x121316);
    g.globalAlpha(0.65);
    g.lineWidth(1.0);
    g.beginPath();
    for (int i = 0; i < 8; ++i) {
        const double t = (i + 1.0) / 10.0;
        const double y = lerp(toe, kPedalHeel - 7.0, t);
        g.moveTo(x - 6.0 - 3.0 * t, y);
        g.lineTo(x + 6.0 + 3.0 * t, y);
    }
    g.stroke();
    g.globalAlpha(1.0);
    // The toe's lit edge, and the chain up to the rod.
    g.fillStyle(0xe4e7eb);
    g.fillRect(x - 8.0, toe, 16.0, 1.6);
    g.strokeStyle(0xaeb2b8);
    g.globalAlpha(0.8);
    g.lineWidth(1.2);
    g.strokeLine(x - 1.0, toe, pieceX[kHat], kPedalToe - 12.0 - 4.0 * up);
    g.globalAlpha(1.0);
}

// A pair of sticks left on the rug.
void drawSticks(Canvas& g) {
    for (int k = 0; k < 2; ++k) {
        const double x0 = 968.0 + k * 9.0, y0 = 446.0 - k * 7.0;
        const double x1 = 1104.0 + k * 3.0, y1 = 414.0 - k * 4.0;
        g.lineCap(LineCap::Round);
        g.strokeStyle(0x000000);
        g.globalAlpha(0.4);
        g.lineWidth(4.4);
        g.strokeLine(x0 + 2.0, y0 + 3.0, x1 + 2.0, y1 + 3.0);
        g.globalAlpha(1.0);
        g.setStroke(0xc9a56c, 3.6);
        g.strokeLine(x0, y0, x1, y1);
        g.strokeStyle(0xf3ddb0);
        g.globalAlpha(0.7);
        g.lineWidth(1.0);
        g.strokeLine(x0, y0 - 0.9, x1, y1 - 0.9);
        g.globalAlpha(1.0);
        g.fillStyle(0xd9b87e);
        g.fillEllipse(x1 + 2.0, y1 - 0.5, 3.4, 2.4);
        g.lineCap(LineCap::Butt);
    }
}

// The whole kit, from the far side to the near.
void drawKit(Canvas& g) {
    drawStands(g);
    drawKick(g);
    drawMount(g);
    drawDrum(g, kTomMid, 0, 13, 5);
    drawDrum(g, kTomHigh, 0, 12, 5);
    drawDrum(g, kTomLow, 0, 14, 5);
    drawCowbell(g);
    drawDrum(g, kTomFloor, 0, 16, 6);
    drawDrum(g, kSnare2, 2, 16, 7);
    drawWires(g, kSnare2, snare2Wires.value(), clamp(liveWires(1), 0.0, 1.0));
    drawDrum(g, kSnare1, 1, 16, 7);
    drawWires(g, kSnare1, snareWires.value(), clamp(liveWires(0), 0.0, 1.0));
    drawHatPedal(g);
    drawSticks(g);
    const Array<int, 9> order = {kBell,   kSplash, kCrash1, kCrash2, kRide2,
                                 kChina2, kChina1, kRide1,  kCrash3};
    for (int j = 0; j < 9; ++j) {
        if (order[j] == kRide1) drawHat(g);
        drawCymbal(g, order[j]);
    }
}

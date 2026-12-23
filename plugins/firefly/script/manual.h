// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void whiteKey(Canvas& g, double x, double w, double strength, bool hover) {
    const double dip = strength > 0.02 ? 3.4 : 0.0;
    const double top = 351.0 + dip;
    const double front = 471.8 + dip;
    g.linearGradient(0, front, 0, 483, 0x897762, 0xdbcbab);
    g.fillRoundRect(x, 436, w, 46.5, 2.3);
    g.linearGradient(0, 394, 0, front, 0xe9ddbf, 0xfff4d9);
    g.fillRoundRect(x, top, w, front - top, 2.15);
    g.linearGradient(0, top, 0, 394, 0x7f705c, 0xe9ddbf);
    g.fillRect(x + 0.15, top, w - 0.3, 394 - top);

    g.setStroke(0xfffbe4, 0.76);
    g.globalAlpha(0.55);
    g.strokeLine(x + 0.85, top + 14, x + 0.85, front - 2.3);
    g.globalAlpha(0.90);
    g.setStroke(0xb6a785, 0.80);
    g.strokeLine(x + w - 0.66, top + 0.7, x + w - 0.66, front - 2);
    g.globalAlpha(1.0);
    if (strength > 0.0 || hover) {
        g.globalAlpha(max(hover ? 0.23 : 0.0, min(0.72, 1.2 * sqrt(strength))));
        g.linearGradient(0, top, 0, front, 0xca7329, 0xffc55f);
        g.fillRoundRect(x, top, w, front - top, 1.6);
        g.globalAlpha(1.0);
    }
    hairline(g, x + 1.7, x + w - 1.8, front - 1.6, 0xfffbe1, 0.92);
    hairline(g, x + 1.9, x + w - 2.0, front - 0.3, 0xb89c6c, 0.75);
}

void blackKey(Canvas& g, double x, double w, double strength, bool hover) {
    const double bottom = strength > 0.02 ? 431.0 : 428.0;
    const double top = 350.5;
    g.globalAlpha(0.13);
    g.fillStyle(0x221a11);
    for (int j = 0; j < 6; ++j)
        g.fillRoundRect(x + 0.92 * j, top + 2.0, w + 1.0, bottom - top + j, 2.5);
    g.globalAlpha(1.0);
    g.linearGradient(x, 0.0, x + w, 0.0, 0x34342f, 0x0a0b09);
    g.fillRoundRect(x, top, w, bottom - top, 2.1);
    g.linearGradient(0.0, top, 0.0, bottom - 9.0, 0x0b0c0c, 0x363635);
    g.fillRoundRect(x + 1.45, top + 0.2, w - 3.3, bottom - top - 10, 1.7);
    g.linearGradient(0.0, top + 8.0, 0.0, bottom - 12.5, 0x141511, 0x2f302e);
    g.fillRoundRect(x + 2.8, top + 2.5, w - 5.6, bottom - top - 15, 1.1);
    g.setStroke(0x51534b, 0.86);
    g.strokeLine(x + 1.2, top + 6.5, x + 1.2, bottom - 12.0);
    g.linearGradient(0, bottom - 10, 0, bottom, 0x262624, 0x080906);
    g.fillRoundRect(x + 0.85, bottom - 10.8, w - 1.7, 9.9, 1.4);
    hairline(g, x + 1.9, x + w - 2.3, bottom - 11.1, 0xaba693, 0.66);
    if (strength > 0.0 || hover) {
        g.globalAlpha(max(hover ? 0.31 : 0.0, min(0.83, 1.13 * sqrt(strength))));
        g.linearGradient(0, top, 0, bottom - 10, 0x492d15, 0xffab32);
        g.fillRoundRect(x + 1.45, top + 0.2, w - 3.3, bottom - top - 10, 1.7);
        g.globalAlpha(1.0);
    }
}

void manual(Canvas& g, const PianoKeys& keys, const Array<double, kKeys>& lit, int hover) {
    for (int j = 0; j < kKeys; ++j) {
        if (keys.black[j]) continue;
        const double w = keys.right[j] - keys.left[j];
        whiteKey(g, keys.left[j] + 0.48, w - 0.96, lit[j], j == hover);
    }
    for (int j = 0; j < kKeys; ++j)
        if (keys.black[j])
            blackKey(g, keys.left[j], keys.right[j] - keys.left[j], lit[j], j == hover);

    g.globalAlpha(0.36);
    g.linearGradient(0, 351, 0, 362, 0x0a0807, 0x281c10);
    g.fillRect(29, 351, 942, 4);
    g.globalAlpha(1.0);
    for (int j = 0; j < kKeys; ++j) {
        if (lit[j] <= 0.012) continue;
        const double cx = 0.5 * (keys.left[j] + keys.right[j]);
        glow(g, cx, 348.0, 14.0, 0xffb850, 0.68 * sqrt(lit[j]), 19);
        g.fillStyle(0xffda87);
        g.globalAlpha(min(1.0, sqrt(lit[j]) * 2.4));
        g.fillRoundRect(cx - 4.3, 347, 8.6, 2.8, 0.9);
        g.globalAlpha(1.0);
    }
}

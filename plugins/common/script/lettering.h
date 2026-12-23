// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Labels, tabular numbers and rules in a script's own colours.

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

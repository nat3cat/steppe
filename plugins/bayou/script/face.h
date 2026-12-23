// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void draw(Canvas& g) {
    g.fillStyle(bark);
    g.fillRect(0., 0., 1148., 664.);
    topper(g);
    switchSet(g, 50);
    drawRack(g, 0);
    drawRack(g, 1);
    winding(g);
    rockerBox(g);
    strip(g);
    keys(g);
    if (guide) instructions(g);
    status(g);
}

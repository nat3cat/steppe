// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void draw(Canvas& g) {
    shell(g);
    brand(g);
    for (int i = 1; i <= 5; ++i) switches(g, i);
    for (int i = 0; i < 2; ++i) {
        orbitText(g, i);
        strip(g, i);
        machine(g, i);
    }
    for (int j = 0; j < 12; ++j) pot(g, j);
    if (guide) instructions(g);
    hints(g);
}

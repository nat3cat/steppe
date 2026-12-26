// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void draw(Canvas& g) {
    readScreen();
    g.linearGradient(0., 0., 0., 650., 0x1c2e29, casework);
    g.fillRect(0, 0, 1008, 650);
    header(g);
    g.fillStyle(ink);
    g.fillRoundRect(18., 68., 972., 376., 14.);
    g.linearGradient(0., 68., 0., 444., 0x122f29, well);
    g.fillRoundRect(21., 71., 966., 370., 11.);
    if (guide)
        help(g);
    else {
        gauge(g);
        signal(g);
        line(g, 42., 266.5, 966., 266.5, 1., rule);
        if (temper)
            sheet(g);
        else {
            stripes(g);
            drift(g);
        }
    }
    inputs(g);
    courses(g);
    keyboard(g);
    options(g);
}

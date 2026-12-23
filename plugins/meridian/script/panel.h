// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void draw(Canvas& g) {
    // The cursor stays with the selected event as the timeline scrolls.
    if (screen.index() == 2 &&
        (recent != sessionId.get() || stamp > position.get() || position.get() - stamp >= window()))
        locked = false;
    updatePlots();
    frame(g);
    if (screen.index() == 1)
        stereoField(g);
    else if (screen.index() == 2)
        history(g);
    else
        spectrum(g);
    summary(g);
    metrics(g);
    footer(g);
}

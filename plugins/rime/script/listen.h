// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void listen(Canvas& g) {
    lay();
    g.monoFont(11.5);
    g.fillStyle(0x90adc3);
    centre(g);
    hairline(g, 16, 941, 540, 0x486782, 0.69);
    const int id = dragging >= 0 ? dragging : hover;
    const char* help = "Drag the surface to play   ·   Alt to listen in place";
    if (id == kPlate)
        help = "Drag to play   ·   ← → Point   ·   ↑ ↓ Pressure   ·   Alt holds both";
    else if (id == kPitch)
        help = "Tuned   ·   The main vibration follows the keyboard";
    else if (id == kPitch + 1)
        help = "Natural   ·   C4 sounds the original surface";
    else if (id == kPitch + 2)
        help = "Fixed   ·   All keys sound the same surface";
    else if (id >= kSurface && id < kTool)
        help = "Shift + 1–4   ·   Choose the surface for the next note";
    else if (id >= kTool && id < kPlate)
        help = "1–4   ·   Choose how to start the next note";
    else if (id == kPiano || id == kListen)
        help = "Play near the front for a harder attack   ·   Scroll to change the audition key";
    else if (id >= 0 && !active(id))
        help = "Choose a bow, rubber tip or scraper to draw a stroke";
    else if (id == kReturn)
        help = "R   ·   Turn the tool around at the end of each stroke";
    else if (id == 0)
        help = "Slow down to grip the surface   ·   Speed up to slip";
    else if (id == 1)
        help = "Spread the contact points or lengthen a scrape";
    else if (id == 2)
        help = "Set the rise time, length of one scrape or time between turns";
    else if (id == 3)
        help = "Movement of the hand and the suspended surface";
    else if (id == 4)
        help = "Tilt the contact to bring out the upper modes";
    else if (id == 5)
        help = "Add the sound of the tool moving against the surface";
    else if (id == kFlex)
        help = "Bend the surface and let its vibrations drive each other";
    else if (id == kRing)
        help = "Lengthen or shorten the resonance of the whole body";
    else if (id == kCatch)
        help = "Catch the edge on release   ·   Set to zero for a free decay";
    else if (id == kSpace)
        help = "Move from the direct microphone pair to the surrounding room";
    else if (id == kPoint || id == kPressure)
        help = "Drag a ruler without playing   ·   Home resets both";
    else if (id >= kTuning && id <= kOutput)
        help = "Shift for fine adjustment   ·   Double-click to reset";

    g.font(11.6);
    const double length = g.measureText(help);
    g.fillStyle(0x142130);
    g.fillRect(480 - length * 0.5 - 14, 531, length + 28, 19);
    g.fillStyle(id >= 0 ? 0xc7e9f8 : 0xa5bdcf);
    g.fillText(help, 480, 540);
    const bool down = held >= 0;
    g.linearGradient(0, 557, 0, 610, down ? 0x2d5168 : 0x24394d, 0x101a27);
    g.fillRoundRect(16, 556, 155, 53, 7);
    g.setStroke(down || hot(kListen) ? 0x97d8ee : 0x40596c, 1);
    g.strokeRoundRect(16, 556, 155, 53, 7);
    g.fillStyle(down ? 0xffc886 : 0x8ecde6);
    if (down)
        g.fillRoundRect(33, 576, 11, 13, 1.5);
    else {
        g.beginPath();
        g.moveTo(33, 574);
        g.lineTo(33, 591);
        g.lineTo(46, 582.5);
        g.closePath();
        g.fill();
    }
    g.font(13.3);
    left(g);
    g.fillStyle(0xdef1fc);
    g.fillText("Audition", 56, 582.5);
    g.monoFont(14);
    g.fillStyle(0xffcc84);
    centre(g);
    fillNote(g, aimed < 0 ? chosen : 36 + aimed, 140, 582.5);

    g.fillStyle(0x040b14);
    g.fillRoundRect(189, 551, 756, 64, 5);
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < piano.count; ++i) {
            const bool black = piano.black[i];
            if (black != (pass == 1)) continue;
            const int key = i + 36;
            const double x = piano.left[i];
            const double width = piano.right[i] - x;
            const double h = black ? piano.blackLength : piano.bottom - piano.top;
            const double y = piano.top;
            double strength = 0.0;
            for (int v = 0; v < kPolyphony; ++v)
                if (keys[v] % 128 == key) strength = max(strength, light[v]);
            const double amount = key == held ? 1.0 : (i == aimed ? 0.44 : strength);
            const int top = blend(black ? 0x1c2430 : 0x384957, 0x317e9c, amount);
            const int front = blend(black ? 0x080f1a : 0x647389, 0x71caef, amount);
            g.fillStyle(black ? 0x030611 : 0x35485a);
            g.fillRoundRect(x + 0.65, y, width - 1.3, h, 1.91);
            g.linearGradient(x, y, x, y + h * 0.81, top, front);
            g.fillRoundRect(x + 0.65, y, width - 1.3, h - 2.1, 1.71);
            if (black) {
                g.fillStyle(0x415164);
                g.fillRoundRect(x + 1.6, y + h - 5.6, width - 3.2, 2.6, 0.99);
            } else if (key % 12 == 0) {
                g.monoFont(10.2);
                g.fillStyle(amount > 0.28 ? 0x071725 : 0xf0f7ff);
                fillNote(g, key, x + width * 0.5, y + h - 11.0);
            }
            if (chosen == key) {
                g.fillStyle(0x5d3a13);
                g.fillCircle(x + 0.5 * width, y + h - 20, 3.45);
                g.fillStyle(0xffc478);
                g.fillCircle(x + 0.5 * width, y + h - 20, 2.61);
            }
        }
    }
}

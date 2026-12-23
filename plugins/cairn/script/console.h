// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The faders give the upper 33 dB most of the travel. Tick positions,
// pointer tracking and the signal meter have the same two slopes.
double faderY(double db) const {
    const double position = db < -24 ? 0.31 * (db + 72.0) / 48.0 : 0.31 + 0.69 * (db + 24.0) / 33.0;
    return 414.0 - 166.0 * clamp(position, 0.0, 1.0);
}

double faderDb(double y) const {
    const double position = clamp((414.0 - y) / 166.0, 0.0, 1.0);
    return position < 0.31 ? 48.0 * position / 0.31 - 72.0 : 33.0 * (position - 0.31) / 0.69 - 24.0;
}

void fader(Canvas& g, int strip, double x, int colour) {
    const auto& p = channelLevel(strip);
    const double v = faderY(p.value());
    const int id = kFader + strip;
    const bool hot = hover == id || dragging == id;
    const Array<int, 9> ticks = {9, 0, -6, -12, -18, -24, -36, -48, -72};
    for (int i = 0; i < 9; ++i) {
        const double y = faderY(ticks[i]);
        g.setStroke(i == 1 ? colour : kRim, 1.0);
        g.strokeLine(x + 34, y, x + 75, y);
        textAt(g, i == 8 ? "off" : format("%d", ticks[i]), x + 29, y, i == 1 ? colour : kDust, 9.5,
               2, 2);
    }
    g.fillStyle(0x0C1618);
    g.fillRoundRect(x + 49, 243, 11, 176, 5);
    g.setStroke(0x384A48, 0.81);
    g.strokeRoundRect(x + 49, 243, 11, 176, 5);
    g.fillStyle(kInk);
    g.fillRoundRect(x + 84, 246, 10, 170, 2);
    const double peak = faderY(gainToDb(levels[strip]));
    g.linearGradient(x, 413, x, 269, 0x3D8475, kMint);
    if (peak < 414.0) g.fillRect(x + 85.5, peak, 7, 414.0 - peak);
    if (peak < faderY(0.0)) {
        g.fillStyle(kFlame);
        g.fillRect(x + 85.5, peak, 7, faderY(0.0) - peak);
    }
    g.setStroke(kInk, 0.62);
    for (int n = 0; n < 42; ++n) g.strokeLine(x + 84, 248 + n * 4, x + 94, 248 + n * 4);
    g.fillStyle(0x0C1618);
    g.fillRoundRect(x + 34, v - 11, 41, 28, 4);
    g.linearGradient(x, v - 12, x, v + 12, hot ? kPaper : 0xC6CBBE, 0x6D7A75);
    g.fillRoundRect(x + 35, v - 12, 39, 24, 3.1);
    g.setStroke(kPaper, 0.94);
    g.strokeLine(x + 37, v - 10.5, x + 72, v - 10.5);
    g.setStroke(0x707C74, 1.1);
    for (int n = -2; n <= 2; ++n) g.strokeLine(x + 41, v + n * 3.3, x + 68, v + n * 3.3);
    g.setStroke(0x1C302F, 2.4);
    g.strokeLine(x + 35, v, x + 74, v);
    g.setStroke(hot ? kPaper : colour, 1.04);
    g.strokeLine(x + 36, v, x + 73, v);
    textAt(g, p.text(), x + 58, 441, hot ? kPaper : colour, 12, 2, 1);
}

void consoleView(Canvas& g) {
    const Array<const char*, 8> names = {"Kick",  "Snare",   "Toms",   "Hat",
                                         "Rides", "Crashes", "Colour", "Room"};
    const Array<const char*, 3> routes = {"Mix", "Both", "Out"};
    for (int s = 0; s < 8; ++s) {
        const double x = 20 + 124 * s;
        const int colour = s < 3 ? kFlame : (s == 7 ? kMint : kGold);
        ledge(g, x, 78, 116, 410, 7, 0x283D3D, 0x1C2D2F);
        g.fillStyle(colour);
        g.fillRoundRect(x + 10, 90, 4, 17, 1.5);
        textAt(g, names[s], x + 21, 99, kPaper, 15.4, 1);
        const int monitor = channelMonitor(s).index();
        for (int j = 0; j < 2; ++j) {
            const double u = x + 10 + 50 * j;
            const bool on = monitor == 2 - j;
            button(g, u, 119, 46, 25, on, hover == kListen + s * 2 + j, j == 0 ? kFlame : kMint);
            textAt(g, j == 0 ? "Mute" : "Solo", u + 23, 131.5, on ? kInk : kPaper, 11.2, 1, 1);
        }
        const double location = s == 7 ? x + 58 : x + 31;
        const auto& pan = channelPan(s);
        textAt(g, "Pan", location, 162, kDust, 11, 1, 1);
        knob(g, location, 189, 14.25, pan.normalized(), 0.5, kMint,
             hover == kPan + s || dragging == kPan + s);
        const int pos = roundToInt(100.0 * pan);
        textAt(g, pos == 0 ? "C" : (pos < 0 ? format("L%d", -pos) : format("R%d", pos)), location,
               218, kPaper, 10.8, 2, 1);
        if (s < 7) {
            const auto& send = channelSend(s);
            textAt(g, "Send", x + 85, 162, kDust, 11, 1, 1);
            knob(g, x + 85, 189, 14.25, send.normalized(), 0.0, kGold,
                 hover == kSend + s || dragging == kSend + s);
            textAt(g, send <= -72 ? "off" : format("%.1f", send.value()), x + 85, 218, kPaper, 10.8,
                   2, 1);
        }
        g.setStroke(kRim, 1.0);
        g.strokeLine(x + 9, 232, x + 107, 232);
        fader(g, s, x, colour);
        g.fillStyle(kInk);
        g.fillRoundRect(x + 5, 456, 106, 26, 5.5);
        for (int j = 0; j < 3; ++j) {
            const bool chosen = channelOut(s).index() == j;
            const double u = x + 7 + 34 * j;
            if (chosen || hover == kOutput + s * 3 + j) {
                g.fillStyle(chosen ? colour : kRim);
                g.fillRoundRect(u, 458, 34, 22, 4);
            }
            textAt(g, routes[j], u + 17, 469, chosen ? kInk : kDust, 10.4, 1, 1);
        }
    }
    textAt(g, "Mix feeds the main pair. Out feeds the named stereo pair before Glue and Output.",
           20, 507, kDust, 11.7);
    textAt(g, "Shift-click an output to set all eight.", 1003, 507, kGold, 11.6, 1, 2);
}

int consoleHit(const Pointer& p) const {
    for (int s = 0; s < 8; ++s) {
        const double x = 20 + 124 * s;
        if (!p.over(x, 78, 116, 410)) continue;
        for (int j = 0; j < 2; ++j) {
            if (p.over(x + 10 + 50 * j, 119, 46, 25)) return kListen + s * 2 + j;
        }
        if (p.over(x + 4, 148, 108, 82)) {
            return (s < 7 && p.x() >= x + 58 ? kSend : kPan) + s;
        }
        if (p.over(x + 4, 234, 108, 218)) return kFader + s;
        for (int j = 0; j < 3; ++j) {
            if (p.over(x + 7 + 34 * j, 456, 34, 26)) return kOutput + s * 3 + j;
        }
    }
    return -1;
}

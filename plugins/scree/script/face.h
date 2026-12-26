// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void button(Canvas& g, double a, double b, double w, double h, const char* title, bool selected,
            int tint) const {
    const bool hover = over(a, b, w, h);
    g.fillStyle(selected ? hover ? blend(tint, 0xffffff, .12) : tint : hover ? 0x53434c : 0x392f38);
    g.fillRoundRect(a, b, w - 3, h, 5);
    if (selected) {
        g.setStroke(blend(tint, 0xffeddb, .49), 1.15);
        g.strokeRoundRect(a + .5, b + .5, w - 4, h - 1, 4.5);
    }
    caption(g, title, a + .5 * (w - 3), b + .5 * h, 12.6, selected ? 0xfffbf2 : 0xe0d2d2,
            TextAlign::Center);
}
void darkButton(Canvas& g, double a, double b, double w, double h, const char* title,
                bool active) const {
    const bool hover = over(a, b, w, h);
    g.fillStyle(active ? 0xf8ba8c : hover ? 0x534953 : 0x403840);
    g.fillRoundRect(a, b, w - 3, h, 4);
    caption(g, title, a + .5 * (w - 3), b + .5 * h, 12, active ? 0x302326 : 0xf0e3db,
            TextAlign::Center);
}
void ridge(Canvas& g, double a, double b, double w, double h, int c) const {
    g.fillStyle(c);
    g.beginPath();
    g.moveTo(a, b);
    g.lineTo(a + .55 * w, b - h);
    g.lineTo(a + w, b);
    g.closePath();
    g.fill();
}
void header(Canvas& g) const {
    g.linearGradient(0, 0, 0, 636, 0x211920, 0x1b181f);
    g.fillRect(0, 0, 1060, 638);
    g.fillStyle(0xf2ae65);
    g.fillCircle(56, 21, 9);
    ridge(g, 17, 48, 44, 36, 0xc8a4b0);
    ridge(g, 32, 48, 29, 36, 0xe06339);
    ridge(g, 43, 48, 29, 20, 0x944438);
    line(g, 25, 39, 49, 39, 2, 0x201a21);
    line(g, 22, 44, 42, 44, 2, 0x201a21);
    g.fillStyle(0xf3e1d9);
    g.serifFont(31);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Scree", 79, 31);
    const Array<const char*, 4> modes = {"Tame", "De-ess", "Make room", "Hush"};
    const Array<const char*, 4> taps = {"Result", "Removed", "Dry", "Key"};
    for (int i = 0; i < 4; ++i) {
        button(g, 177 + i * 112, 12, 112, 40, modes[i], mode.index() == i, 0xac4523);
        button(g, 672 + i * 93, 12, 93, 40, taps[i], listen.index() == i,
               i == 0 ? 0x745469 : 0xa64a30);
    }
}
void adjuster(Canvas& g, int i, double a, double b, double w) const {
    const auto& control = field(i);
    const bool hot = under() == i || grab == i || entry.field == i;
    const int tint = i == 1 || i == 2 ? 0xffa775 : 0xd8a5be;
    if (hot) {
        g.fillStyle(0x483640);
        g.fillRoundRect(a - 8, b + 2, w + 16, 62, 6);
    }
    caption(g, i == 2 && mode.index() == 3 ? "Floor" : control.name(), a, b + 20, 13.5, 0xeee4df,
            TextAlign::Left);
    if (entry.field == i && !entry.empty())
        entry.draw(g, a + w - 53, b + 20, 15, tint);
    else
        digits(g, control.text(), a + w, b + 20, 15, tint, TextAlign::Right);
    const double v = b + 45.0;
    const double u = a + control.normalized() * w;
    g.fillStyle(0x5e4a58);
    g.fillRoundRect(a, v - 3, w, 6, 2);
    g.fillStyle(blend(tint, 0x492634, 0.23));
    g.fillRoundRect(a, v - 3, max(0.0, u - a), 6, 2);
    for (int j = 0; j <= 20; ++j) {
        const double t = a + w * j * .05;
        line(g, t, v + 6, t, v + (j % 5 ? 8 : 11), 1, j % 5 ? 0x6a5864 : 0x96818c);
    }
    g.fillStyle(0x201a21);
    g.fillRoundRect(u - 6, v - 10, 12, 22, 3);
    g.linearGradient(u, v - 10, u, v + 10, hot ? 0xffd7b9 : 0xecdbd9, hot ? 0xf6a269 : 0xb494a3);
    g.fillRoundRect(u - 5, v - 10, 10, 20, 2);
    line(g, u, v - 6, u, v + 6, 1.2, hot ? 0x73361c : 0x392839);
}
void displayPeak(Canvas& g) const {
    g.fillStyle(0x29212a);
    g.fillRoundRect(790, 64, 252, 95, 8);
    caption(g, "REDUCTION", 808, 84, 11.8, 0xdfcdd2, TextAlign::Left);
    digits(g, format("%.1f dB", page.high), 1024, 86, 19.5, 0xffbf96, TextAlign::Right);
    for (int j = 0; j < 36; ++j) {
        const double a = 808 + j * 6;
        g.fillStyle(j < page.high ? blend(0xf7c48b, 0xed603f, j / 26.0) : 0x5a4951);
        g.fillRoundRect(a, 107, 4.5, 18, 1.3);
    }
    for (int j = 0; j <= 36; j += 6)
        digits(g, format("%d", j), 808 + j * 6, 139, 10.7, 0xd6c7c4, TextAlign::Center);
}
void special(Canvas& g) const {
    if (mode.index() == 3) {
        button(g, 805, 311, 143, 37, coloured() ? "Retake print" : "Print noise", possible(),
               0x255e62);
        button(g, 950, 311, 77, 37, "Flat", false, 0x255e62);
        const char* message = recorded && coloured() ? "Saved in the patch"
                              : coloured()           ? "Measured noise colour"
                              : possible()           ? "Take a print of the room"
                                                     : "Play some background noise";
        caption(g, message, 808, 361, 11.8, 0xcbb8c1, TextAlign::Left);
    } else {
        caption(g, page.key ? "External key" : "Key disconnected", 808, 324, 13.3, 0xecddd9,
                TextAlign::Left);
        digits(g, page.key && page.detector > -120 ? format("%.1f dB", page.detector) : "—", 1024,
               324, 14, 0x88d5d4, TextAlign::Right);
        g.fillStyle(0x5b4a54);
        g.fillRoundRect(808, 342, 216, 12, 3);
        g.fillStyle(0x5ba6a6);
        g.fillRoundRect(808, 342, 216 * clamp((page.detector + 72) / 72.0, 0.0, 1.0), 12, 3);
        const double u = 808 + 216 * clamp((threshold + 72) / 72.0, 0.0, 1.0);
        line(g, u, 338, u, 358, 1.5, 0xfef5f3);
        g.fillStyle(0xc5b5bf);
        g.font(13.3);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillText(page.key ? "Listen to Removed to check" : "Send a track to the sidechain", 808,
                   388);
        g.fillText(page.key ? "the space you made." : "to clear space for its notes.", 808, 409);
    }
}
void controls(Canvas& g) const {
    g.fillStyle(0x362b34);
    g.fillRoundRect(790, 64, 252, 388, 8);
    g.fillRoundRect(18, 463, 1024, 73, 7);
    displayPeak(g);
    for (int j = 0; j < 4; ++j) {
        if (slot(j + 1)) adjuster(g, slot(j + 1), 808, 166 + j * 68, 216);
        if (j) line(g, 18 + 256 * j, 474, 18 + 256 * j, 525, 1, 0x5c4957);
        adjuster(g, j + 5, 36 + 256 * j, 466, 220);
    }
    if (mode.index() >= 2) special(g);
    const Array<const char*, 5> places = {"Stereo", "Mid", "Side", "Left", "Right"};
    const Array<const char*, 4> sizes = {"Short", "Medium", "Long", "Deep"};
    caption(g, "PROCESS", 20, 571, 11.7, 0xc1adb3, TextAlign::Left);
    caption(g, "WINDOW", 489, 571, 11.7, 0xc1adb3, TextAlign::Left);
    for (int i = 0; i < 5; ++i)
        button(g, 104 + i * 71, 551, 71, 40, places[i], place.index() == i, 0x745469);
    for (int i = 0; i < 4; ++i)
        button(g, 571 + i * 77, 551, 77, 40, sizes[i], size.index() == i, 0x745469);
    caption(g, "LATENCY", 910, 571, 11.5, 0xc1adb3, TextAlign::Left);
    digits(g, page.step > 0.0 ? format("%.1f ms", 1250.0 / page.step) : "—", 1040, 571, 13,
           0xf0dce0, TextAlign::Right);
}

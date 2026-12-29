// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void stepLabel(Canvas& g, int v, double a, double b, double size, int col) const {
    const Array<const char*, 9> marks = {"0", "1", "2", "3", "4", "5", "6", "7", "8"};
    digits(g, marks[v], a, b, size, col, TextAlign::Center);
}
void display(Canvas& g, int bank) const {
    const double a = rack(bank);
    const int col = light(bank);
    plate(g, a + 106., 81., 184., 34., 5., dark);
    const bool edit = digitsFor == bank;
    if (edit || hover == 62 + bank) frame(g, a + 106., 81., 184., 34., 5., col);
    for (int j = 0; j < 9; ++j) {
        const double at = a + 119.5 + j * 19.2;
        const int v = edit ? newBars[j] : pull(bank, j).index();
        const bool lit = edit ? j == place : selected(pullID(bank, j));
        if (lit) plate(g, at - 8., 85., 17., 26., 3., col);
        stepLabel(g, v, at, 98., 20., lit ? dark : edit && j >= place ? steel : col);
    }
}
void handle(Canvas& g, int bank, int i) const {
    const double a = rankX(bank, i);
    const int index = pullID(bank, i);
    const bool hot = selected(index);
    const int col = light(bank);
    const int amountHere = digitsFor == bank ? newBars[i] : pull(bank, i).index();
    const double stop = barY(amountHere);
    const int offset = pull(2, i).index();
    const Array<const char*, 9> feet = {"16'", "5 1/3'", "8'",     "4'", "2 2/3'",
                                        "2'",  "1 3/5'", "1 1/3'", "1'"};
    const bool alt = offset != stepOf(i) || page == 2;
    const char* title = alt ? format("%+d", offset) : feet[i];
    caption(g, title, a, 136.,
            alt                                      ? 13.
            : (i == 1 || i == 4 || i == 6 || i == 7) ? 11.5
                                                     : 14.,
            hot   ? cream
            : alt ? col
                  : bone,
            TextAlign::Center);
    plate(g, a - 18., 152., 36., 187., 3., hot ? 0x253b34 : 0x17221f);
    plate(g, a - 13., 154., 26., 184., 2., dark);
    if (amountHere > 0) {
        g.linearGradient(a - 11., 0., a + 11., 0., 0x817759, 0xcbbb8e);
        g.fillRect(a - 10., 154., 20., stop - 154.);
        line(g, a - 9.5, 154., a - 9.5, stop, 1., cream);
        line(g, a + 8.5, 154., a + 8.5, stop, 1., 0x7a7861);
    }
    for (int j = 0; j <= 8; ++j) {
        const double y0 = barY(j);
        const bool filled = j < amountHere;
        const int edge = filled ? 0x7b7660 : hot ? steel : dull;
        line(g, a - 16., y0, a - 13., y0, 1., edge);
        line(g, a + 13., y0, a + 16., y0, 1., edge);
        if (j == amountHere) continue;
        stepLabel(g, j, a, y0, 10.6, filled ? 0x0a1410 : hot ? steel : dull);
    }
    const bool first = i < 2;
    const bool black = i == 4 || i == 6 || i == 7;
    const int top = first ? 0xb45e37 : black ? 0x35443f : 0xe9d9b3;
    const int base = first ? 0x78341f : black ? 0x142522 : 0xba9e69;
    plate(g, a - 20., stop - 12., 40., 32., 4., 0x0a1211);
    plate(g, a - 19., stop - 12., 38., 28., 4., blend(base, dark, .25));
    g.linearGradient(0., stop - 12., 0., stop + 11., top, base);
    g.fillRoundRect(a - 19., stop - 12., 38., 24., 4.);
    line(g, a - 16., stop - 10., a + 16., stop - 10., 1.4, blend(top, cream, .52));
    for (int j = -1; j <= 1; j += 2) {
        for (int k = 0; k < 2; ++k) {
            const double at = a + j * (11. + 4. * k);
            line(g, at, stop - 5., at, stop + 7., 1., blend(base, dark, .4));
            line(g, at + 1., stop - 5., at + 1., stop + 7., 1., blend(base, cream, .34));
        }
    }
    stepLabel(g, amountHere, a, stop + .5, 15.9, black || first ? cream : dark);
    if (hot) {
        g.setStroke(col, 1.7);
        g.strokeRoundRect(a - 19., stop - 13., 38., 30., 4.);
    }
}
void drawRack(Canvas& g, int bank) const {
    const double a = rack(bank);
    const int col = light(bank);
    g.linearGradient(0., 77., 0., 351., 0x28463e, bark);
    g.fillRoundRect(a, 76., 408., 271., 6.);
    frame(g, a, 76., 408., 271., 6., 0x4c6c5d);
    const bool live =
        routing.index() != 0 || (bank == 0 ? blendAB.value() < 1. : blendAB.value() > 0.);
    plate(g, a + 8., 82., 91., 32., 4., hover == 60 + bank ? cream : live ? col : bark);
    caption(g, bank == 0 ? "A" : "B", a + 25., 98., 18., live || hover == 60 + bank ? dark : col,
            TextAlign::Center);
    const char* name = routing.index() == 0   ? "Listen"
                       : routing.index() == 1 ? (bank == 0 ? "Upper" : "Lower")
                                              : (bank == 0 ? "Ch 1" : "Ch 2");
    caption(g, name, a + 64., 98., 12.1, live || hover == 60 + bank ? dark : col,
            TextAlign::Center);
    display(g, bank);
    plate(g, a + 297., 82., 54., 32., 4., hover == 64 + bank ? teal : green);
    plate(g, a + 355., 82., 45., 32., 4., hover == 66 + bank ? teal : green);
    caption(g, bank == 0 ? "To B" : "To A", a + 324., 98., 12.5, cream, TextAlign::Center);
    caption(g, "Zero", a + 377., 98., 12.3, cream, TextAlign::Center);
    for (int i = 0; i < 9; ++i) handle(g, bank, i);
}
void winding(Canvas& g) const {
    for (int j = 0; j < kWheels; ++j) {
        const double a = 22. + 9. * j;
        const double v = energy[j];
        const int color = v >= 2. ? honey : v > 0. ? mint : j % 12 == 0 ? steel : dull;
        const double h = v > 0. ? 9. : j % 12 == 0 ? 7. : 3.;
        plate(g, a, 358. - h * .5, j % 12 == 0 ? 6. : 5., h, 1., color);
    }
}
void keys(Canvas& g) {
    layKeys();
    Array<int, nKeys> modes;
    for (int j = 0; j < nKeys; ++j) modes[j] = -1;
    for (int j = 0; j < kPlayers; ++j) {
        const int code = pressed[j] - 1;
        if (code < 0) continue;
        const int note = code % 128 - lowKey;
        if (note >= 0 && note < nKeys) modes[note] = idiv(code, 128);
    }
    if (holding >= 0)
        modes[holding] =
            routing.index() == 0
                ? 0
                : (routing.index() == 1 && lowKey + holding <= splitKey.index() ? 2 : 1);
    const int splitAt = splitKey.index();
    const bool split = routing.index() == 1;
    plate(g, 14., 519., 1120., 109., 4., dark);
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < nKeys; ++i) {
            if (keyboard.black[i] != (pass == 1)) continue;
            const double a = keyboard.left[i] + .5, w = keyboard.right[i] - a - .5;
            const double mid = a + w * .5;
            const int note = i + lowKey, mode = modes[i];
            const bool on = mode >= 0;
            const int col = mode == 0 ? blend(honey, mint, blendAB) : mode == 2 ? mint : honey;
            const int hcol = note <= splitAt ? mint : honey;
            if (!pass) {
                plate(g, a, 524., w, 100., 2., on ? col : 0x3a4840);
                g.linearGradient(0., 524., 0., 622., on ? blend(col, bark, .28) : 0x506258,
                                 on ? col : 0x687362);
                g.fillRoundRect(a, 524., w, on ? 99. : 94., 2.);
                if (note % 12 == 0 || (split && note == splitAt)) {
                    g.align(TextAlign::Center, TextBaseline::Middle);
                    g.monoFont(10.4);
                    g.fillStyle(on ? bark : cream);
                    fillNote(g, note, mid, 605.);
                }
            } else {
                plate(g, a - 1.5, 524., w + 3., 64., 3., 0x17221f);
                g.linearGradient(0., 524., 0., 582., dark, on ? col : 0x212a26);
                g.fillRoundRect(a, 524., w, on ? 61. : 57., 2.);
                line(g, a + 1., 581., a + w - 1., 581., 1., on ? col : 0x575c4c);
            }
            if (split) plate(g, mid - 3., pass ? 573. : 615., 6., 3., 1., hcol);
        }
    }
    g.linearGradient(0., 521., 0., 532., 0x242119, 0x302a26);
    g.globalAlpha(.23);
    g.fillRect(18., 524., 1112., 7.);
    g.globalAlpha(1.);
    line(g, 18., 522., 1130., 522., 2.5, 0x93422c);
}

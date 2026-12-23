// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double when(int age) const { return 758 - 689.0 * age / (window() - 1); }
double heightAt(double db) const { return 116.0 + clamp((3.0 - db) / 54.0, -.03, 1.03) * 239.0; }
void historyCurve(Canvas& g, int row, int color, double weight) const {
    g.setStroke(color, weight);
    g.beginPath();
    bool drawing = false;
    for (int i = 0; i < fillCount(); ++i) {
        const double db = timeline[tick(i) + row];
        if (db <= -120.0) {
            drawing = false;
            continue;
        }
        const double v = heightAt(db + (row == 5 ? matchDb : 0.0));
        const double u = when(i);
        if (drawing)
            g.lineTo(u, v);
        else
            g.moveTo(u, v);
        drawing = true;
    }
    g.stroke();
}
void history(Canvas& g) const {
    const bool watch = inspecting();
    const int age = locked ? roundToInt(position.get() - stamp) : roundToInt(secAt(x) * 10.0);
    if (watch) {
        digits(g, format("−%.1f s", age * .1), 318, 86, 12.6, 0xb6c7e1, TextAlign::Right);
        if (age < fillCount()) {
            const int k = tick(age);
            digits(g, format("M %.1f", timeline[k]), 407, 86, 12.4, 0x9dc2e5, TextAlign::Right);
            digits(g, format("S %.1f", timeline[k + 1]), 482, 86, 12.4, 0xe7f0f7, TextAlign::Right);
            digits(g, format("P %.1f", timeline[k + 3]), 569, 86, 12.4, 0xffc59e, TextAlign::Right);
        }
    } else {
        caption(g, "Momentary", 242, 86, 11.7, 0x93b6da, TextAlign::Left);
        caption(g, "Short", 332, 86, 11.7, 0xecf1fa, TextAlign::Left);
        caption(g, "Integrated", 387, 86, 11.7, 0xcbe994, TextAlign::Left);
        caption(g, "Peak", 484, 86, 11.7, 0xecad89, TextAlign::Left);
    }
    for (int j = 0; j < 9; ++j) {
        const double v = heightAt(-6 * j);
        line(g, 69, v, 758, v, 1, 0x283349);
        digits(g, j ? format("−%d", 6 * j) : "0", 57, v, 11, 0xa5b6cc, TextAlign::Right);
    }
    g.fillStyle(0x141d30);
    g.fillRect(69, 390, 689, 54);
    line(g, 69, 417, 758, 417, 1, 0x35435f);
    digits(g, "+1", 57, 395, 11, 0x92a7c3, TextAlign::Right);
    caption(g, "CORR", 57, 417, 10.4, 0xc0cbe5, TextAlign::Right);
    digits(g, "−1", 57, 439, 11, 0x92a7c3, TextAlign::Right);
    const int hop = scale.index() == 0 ? 30 : scale.index() == 1 ? 100 : 600;
    for (int j = 0; j <= window(); j += hop) {
        const double u = when(j);
        line(g, u, 116, u, 355, 1, 0x202b42);
        line(g, u, 390, u, 444, 1, 0x253450);
        digits(g,
               !j           ? "now"
               : hop == 600 ? format("−%dm", idiv(j, 600))
                            : format("−%ds", idiv(j, 10)),
               u, 372, 11.0, 0xa3b5d0, TextAlign::Center);
    }
    g.save();
    g.clip(69, 116, 689, 239);
    for (int j = 0; j < 56; ++j)
        line(g, 69 + j * 12.5, heightAt(aim), 75 + j * 12.5, heightAt(aim), 1.1, 0x90af7f);
    historyCurve(g, 3, 0xd59673, 1.1);
    historyCurve(g, 0, 0x6588b0, 1.3);
    if (haveB && !snapshot) historyCurve(g, 5, 0xb49afe, 1.55);
    if (snapshot && saved[2] > -120.0) {
        const double v = heightAt(saved[2] + matchDb);
        line(g, 69, v, 758, v, 1.7, 0xbba5ff);
    }
    historyCurve(g, 1, 0xf5f9ff, 1.9);
    historyCurve(g, 2, 0xcdf38b, 1.7);
    g.restore();
    const double bar = 689.0 / window();
    for (int j = 0; j < fillCount(); ++j) {
        const double v = timeline[tick(j) + 4];
        const double u = when(j);
        line(g, u, 417, u, 417 - v * 26.0, max(.9, bar), v < 0.0 ? 0xf5a077 : 0x76a9c7);
    }
    if (watch) {
        const double u = when(age);
        line(g, u, 116, u, 355, 1, 0xd6eea1);
        line(g, u, 390, u, 444, 1, 0xd6eea1);
    }
}

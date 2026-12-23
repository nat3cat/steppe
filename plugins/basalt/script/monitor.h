// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double yFor(double db) const { return curveY + 3.28 * (12. - db); }
void strokeLaw(Canvas& g, const Array<double, kBins>& curve, int ink, double width) const {
    g.setStroke(ink, width);
    g.beginPath();
    for (int i = 0; i < kBins; ++i) {
        const double x = floorHz + i;
        if (i == 0)
            g.moveTo(x, yFor(curve[i]));
        else
            g.lineTo(x, yFor(curve[i]));
    }
    g.stroke();
}

void response(Canvas& g) const {
    const Region& b = face.box[32];
    slab(g, b.x, b.y, b.w, b.h, 5, well);
    const Array<double, 8> hz = {50., 100., 200., 500., 1000., 2000., 5000., 10000.};
    for (double f : hz) {
        if (f >= plot.hzHigh) break;
        const double x = floorHz + plot.column(f);
        line(g, x, curveY, x, yFor(-36.), 1., ash);
        digits(g, f >= 1000. ? format("%.0fk", f * .001) : format("%.0f", f), x, 455, 11., mute,
               TextAlign::Center);
    }
    for (int i = -3; i <= 1; ++i) {
        const double y = yFor(i * 12.);
        line(g, floorHz, y, floorHz + kBins, y, 1., i ? ash : iron);
        digits(g, format("%.0f", i * 12.), 726., y, 10.6, mute, TextAlign::Right);
    }
    g.save();
    g.clip(floorHz, curveY, kBins + 1, 158.);
    g.lineJoin(LineJoin::Round);
    g.globalAlpha(.86);
    if (reference) strokeLaw(g, saved, 0x9695e1, 1.8);
    strokeLaw(g, plot.right, aqua, listen.index() == 2 ? 2.6 : 1.35);
    strokeLaw(g, plot.left, amber, listen.index() == 1 ? 2.6 : 1.35);
    g.globalAlpha(1.);
    strokeLaw(g, plot.sum, paper, 2.15);
    g.restore();
    if (hover == 32) {
        const int j = clamp(roundToInt(cursorX - floorHz), 0, kBins - 1);
        const double x = floorHz + j;
        line(g, x, curveY, x, yFor(-36.), 1., 0x969788);
        const double pos = clamp(yFor(plot.sum[j]), curveY, yFor(-36.));
        disk(g, x, pos, 4.4, well);
        disk(g, x, pos, 3.1, paper);
        const double dx = x < 910. ? 977. : 738.;
        slab(g, dx, 295., 96, 95., 4, ash);
        digits(g, format("%.0f Hz", plot.freq(j)), dx + 48, 308, 12., paper, TextAlign::Center);
        for (int k = 0; k < 3; ++k) {
            const int shade = k == 2 ? paper : inkFor(k);
            const double db = k == 0 ? plot.left[j] : k == 1 ? plot.right[j] : plot.sum[j];
            const double y = 331 + 21 * k;
            caption(g, k == 0 ? "A" : k == 1 ? "B" : "Σ", dx + 12, y, 12., shade, TextAlign::Left);
            digits(g, db <= -60. ? "< −60" : format("%+.2f", db), dx + 85, y, 12.1, shade,
                   TextAlign::Right);
        }
    }
}

void readout(Canvas& g) const {
    const Region& b = face.box[36];
    const int p = pointerAt.get();
    double ab = 0., aa = 0., bb = 0., top = .001;
    for (int i = 0; i < 512; ++i) {
        const double a = fromA[i], s = fromB[i];
        ab += a * s;
        aa += a * a;
        bb += s * s;
        top = max(top, max(abs(a), abs(s)));
    }
    const double scale = 21. / max(.035, top);
    const double dot = ab / sqrt(max(1.e-18, aa * bb));
    slab(g, b.x, b.y, b.w, b.h, 4, well);
    line(g, 710, b.centre(), 1031, b.centre(), 1, coat);
    for (int j = 0; j < 2; ++j) {
        g.setStroke(inkFor(j), 1.25);
        g.beginPath();
        for (int i = 0; i < 322; ++i) {
            const int k = (p - 322 + i) & 511;
            const double x = 710 + i, y = b.centre() - scale * (j == 0 ? fromA[k] : fromB[k]);
            if (i == 0)
                g.moveTo(x, y);
            else
                g.lineTo(x, y);
        }
        g.stroke();
    }
    const bool loud = aa * bb > 1.e-12;
    digits(g, "A · B", 1073, b.centre() - 10., 11., mute, TextAlign::Center);
    digits(g, loud ? format("%+.2f", dot) : "—", 1073., b.centre() + 9., 14.,
           dot < 0. ? amber : aqua, TextAlign::Center);
}

void small(Canvas& g, int id, const char* name) const {
    const Region& b = face.box[id];
    const bool lit = hot(id);
    const bool paperCone = id <= 14;
    const int tint = paperCone ? straw : id < 19 ? amber : aqua;
    slab(g, b.x, b.y, b.w, b.h, 4, lit ? coat : ash);
    caption(g, name, b.mid(), b.y + 11., 11.8, lit ? cream : mute, TextAlign::Center);
    valueText(g, id, b.mid(), b.y + 28., 13.2, tint);
    const double v = control(id).normalized(), w = b.w - 16.;
    const double y = b.y + b.h - 4., x = b.x + 8.;
    line(g, x, y, x + w, y, 2., charcoal);
    line(g, x + (angle(id) ? .5 : 0.) * w, y, x + v * w, y, 2., tint);
}
double railX(int id) const { return id == 25 ? 810. : 792.; }
double railW(int id) const { return id == 25 ? 197. : 233.; }
void fader(Canvas& g, int id) const {
    const Region& b = face.box[id];
    const double x = railX(id), y = b.centre(), w = railW(id);
    const double v = control(id).normalized();
    const bool pair = id == 25;
    slab(g, b.x, b.y, b.w, b.h, 4, hot(id) ? coat : ash);
    caption(g, pair ? "Blend" : "Spread", 714, y, 13.3, paper, TextAlign::Left);
    line(g, x, y, x + w, y, 5., well);
    for (int i = 0; i < 11; ++i) {
        const double u = x + i * .1 * w;
        const bool mid = i == 5;
        line(g, u, y - 10., u, y - (mid ? 4. : 7.), 1., mid ? cream : 0x687275);
    }
    if (pair) {
        caption(g, "A", x - 16, y, 13., amber, TextAlign::Center);
        caption(g, "B", x + w + 16, y, 13., aqua, TextAlign::Center);
        line(g, x, y, x + w * v, y, 4., amber);
        line(g, x + w * v, y, x + w, y, 4., aqua);
    } else
        line(g, x + w * .5, y, x + w * v, y, 4., v < .5 ? aqua : amber);
    slab(g, x + v * w - 5, y - 10., 10., 20., 3, paper);
    line(g, x + v * w, y - 4., x + v * w, y + 4., 1.5, iron);
    valueText(g, id, 1072., y, 13., paper);
}

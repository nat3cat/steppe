// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Hit regions are also the measurements the editor draws from. The values
// can be dragged like dials, independent of the points and fader handles.
constexpr int kMix = 0;
constexpr int kDecay = 1;
constexpr int kSize = 2;
constexpr int kArrival = 3;
constexpr int kGap = 4;
constexpr int kLate = 5;
constexpr int kWidth = 6;
constexpr int kTrim = 7;
constexpr int kBassTime = 8;
constexpr int kBassCorner = 9;
constexpr int kAirTime = 10;
constexpr int kAirCorner = 11;
constexpr int kLowCut = 12;
constexpr int kHighCut = 13;
constexpr int kDiffusion = 14;
constexpr int kRise = 15;
constexpr int kMotion = 16;
constexpr int kSpeed = 17;
constexpr int kDuck = 18;
constexpr int kRecovery = 19;
constexpr int kHold = 20;
constexpr int kHandles = 21;
constexpr int kLight = kHandles;
constexpr int kBassPoint = kHandles + 1;
constexpr int kAirPoint = kHandles + 2;

constexpr double kViewX = 18.0;
constexpr double kViewY = 64.0;
constexpr double kWest = 75.0;
constexpr double kEast = 592.0;
constexpr double kNorth = 88.0;
constexpr double kSouth = 299.0;
constexpr double kPlotX = 76.0;
constexpr double kPlotY = 442.0;
constexpr double kPlotW = 520.0;
constexpr double kPlotH = 91.0;

// The top octave of a long tail feels the small loss in bendTap on
// repeated passes. Estimate it without tracing or measuring the audio.
struct BendLoss {
    double third = 0.0, fourth = 0.0, fifth = 0.0;

    void estimate(double depth) {
        if (depth == 0.0) return;
        // For a uniform fractional part t, E[(t(1-t))^n] = n!^2/(2n+1)!.
        // A short excursion may stay close to integers. Average the two
        // current phases there and blend into the wide-excursion limit.
        double m2 = 1.0 / 30.0, m3 = 1.0 / 140.0, m4 = 1.0 / 630.0, m5 = 1.0 / 2772.0;
        if (depth < 6.0) {
            double s2 = 0.0, s3 = 0.0, s4 = 0.0, s5 = 0.0;
            Array<double, 12> slow;
            for (int j = 0; j < 12; ++j) slow[j] = kSlowShare * cos(pi * (j + 0.5) / 12.0);
            for (int i = 0; i < 16; ++i) {
                const double fast = kFastShare * cos(pi * (i + 0.5) / 16.0);
                for (int j = 0; j < 12; ++j) {
                    const double x = depth * (fast + slow[j]);
                    const double t = x - floor(x), q = t * (1.0 - t);
                    s2 += q * q;
                    s3 += q * q * q;
                    s4 += q * q * q * q;
                    s5 += q * q * q * q * q;
                }
            }
            const double weight = min(1.0, (6.0 - depth) * 0.5) / 192.0;
            m2 += weight * (s2 - 192.0 * m2);
            m3 += weight * (s3 - 192.0 * m3);
            m4 += weight * (s4 - 192.0 * m4);
            m5 += weight * (s5 - 192.0 * m5);
        }
        // 1 - |H|² of the six coefficients, in powers of sin²(w/2).
        // Only one flight in each trio has a fractional read.
        third = (32.0 * m2 + 232.0 * m3) / 27.0;
        fourth = (16.0 * m2 + 32.0 * m3 + 156.0 * m4) / 27.0;
        fifth = (224.0 * m4 + 400.0 * m5) / 27.0;
    }

    double power(double warped) const {
        const double s = warped * warped / (1.0 + warped * warped);
        return 1.0 - s * s * s * (third + s * (fourth + s * fifth));
    }
};

struct Place {
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
    double start = 0.0, line = 0.0, width = 0.0;

    void box(double left, double top, double wide, double tall) {
        x = left;
        y = top;
        w = wide;
        h = tall;
    }
    void bar(double left, double centre, double wide, double startGap, double endGap) {
        box(left, centre - 16.0, wide, 32.0);
        start = left + startGap;
        line = centre;
        width = wide - startGap - endGap;
    }
    void stack(double left, double top) {
        box(left, top, 126, 47);
        start = left + 3.5;
        line = top + 32;
        width = w - 7;
    }
    bool over(const Pointer& p) const { return p.over(x, y, w, h); }
    bool onTrack(const Pointer& p) const {
        return width > 0 && p.over(start - 5, line - 10, width + 10, 21);
    }
    int endpoint(const Pointer& p) const {
        const double cx = x + 0.5 * w, py = y + 0.5 * h + 47.0;
        if (p.over(cx - 47, py, 38, 21)) return -1;
        if (p.over(cx + 9, py, 38, 21)) return 1;
        return 0;
    }
};

void lettering(Canvas& g, double pt, int colour, TextAlign edge) {
    g.boldFont(pt);
    g.fillStyle(colour);
    g.align(edge, TextBaseline::Middle);
}

void digits(Canvas& g, double pt, int colour, TextAlign edge) {
    g.monoFont(pt);
    g.fillStyle(colour);
    g.align(edge, TextBaseline::Middle);
}

void stone(Canvas& g, double x, double y, double w, double h) {
    g.fillStyle(0x061015);
    g.fillRoundRect(x, y + 2.0, w, h, 9);
    g.linearGradient(x, y, x, y + h, 0x192b33, 0x122029);
    g.fillRoundRect(x, y, w, h, 9);
    g.setStroke(0x304651, 1.0);
    g.stroke();
}

void logo(Canvas& g) {
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 3; ++i) {
        const double r = 16.0 - 4.8 * i;
        g.setStroke(blend(kIce, 0x3e7d85, 0.25 * i), 1.9);
        g.beginPath();
        g.moveTo(36 - r, 44 - i);
        g.lineTo(36 - r, 31.0);
        g.bezierCurveTo(36 - r, 31.0 - 1.46 * r, 36 + r, 31.0 - 1.46 * r, 36 + r, 31);
        g.lineTo(36 + r, 40 + 2.0 * i);
        g.stroke();
    }
    g.fillStyle(kAmber);
    g.fillCircle(36, 35, 3);
    g.setStroke(kAmber, 1.5);
    g.strokeLine(33, 41, 39, 41);
    g.fillStyle(kParchment);
    g.serifFont(32);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Cavern", 64, 30);
    lettering(g, 10.0, kAsh, TextAlign::Left);
    g.fillText("STEREO REVERB", 190, 35);
}

void levelBar(Canvas& g, double x, double y, double w, double value, int colour) {
    const double full = clamp(1.0 + value / 54.0, 0.0, 1.0) * w;
    g.fillStyle(kAbyss);
    g.fillRoundRect(x, y, w, 4.5, 1);
    if (full > 0.1) {
        g.linearGradient(x, y, x + w, y, blend(colour, kAbyss, 0.47), colour);
        g.fillRoundRect(x, y, full, 4.5, 1);
    }
    g.fillStyle(value > 0.0 ? 0xff8974 : kShale);
    g.fillRoundRect(x + w + 3, y, 3, 4.5, 1);
}

void pairMeter(Canvas& g, const char* label, double x, double l, double r) {
    lettering(g, 10, kAsh, TextAlign::Right);
    g.fillText(label, x - 10.0, 31.0);
    levelBar(g, x, 25, 110, l, kIce);
    levelBar(g, x, 33, 110, r, kIce);
    g.fillStyle(kShale);
    for (int i = 1; i < 9; ++i) g.fillRect(x + 110.0 * i / 9.0, 40, 1, i % 3 == 0 ? 4 : 2);
}

void holdSwitch(Canvas& g, const Place& p, bool on, bool lit) {
    const double x = p.x, y = p.y;
    g.fillStyle(on ? kIce : (lit ? 0x27444b : 0x192c34));
    g.fillRoundRect(x, y, p.w, p.h, 6);
    g.setStroke(on || lit ? kIce : 0x41565e, 1.0);
    g.stroke();
    const int ink = on ? kAbyss : kIce;
    g.setStroke(ink, 1.4);
    for (int i = 0; i < 3; ++i) {
        const double a = (i + 0.5) * pi / 3.0;
        const double dx = 7.0 * cos(a), dy = 7.0 * sin(a);
        g.strokeLine(x + 22 - dx, y + 16 - dy, x + 22 + dx, y + 16 + dy);
    }
    g.strokeCircle(x + 22, y + 16, 4.2);
    lettering(g, 11, on ? kAbyss : kParchment, TextAlign::Left);
    if (on)
        g.fillText("HELD", x + 39, y + 16.5);
    else
        g.fillText("HOLD", x + 39, y + 16.5);
}

void mixDial(Canvas& g, const Place& p, double amount, bool lit, int endpoint) {
    const double cx = p.x + 0.5 * p.w, cy = p.y + 0.5 * p.h;
    const double from = pi * 0.75, sweep = pi * 1.5;
    const double at = from + clamp(amount, 0.0, 1.0) * sweep;
    g.fillStyle(0x101a21);
    g.fillCircle(cx, cy + 3, 57);
    g.setStroke(0x31414b, 1.0);
    g.stroke();
    for (int i = 0; i <= 50; ++i) {
        const double angle = from + sweep * i / 50.0;
        const double reach = i % 5 == 0 ? 67.0 : 64.0;
        const double x = cos(angle), y = sin(angle);
        g.setStroke(angle <= at ? kAmber : 0x53717b, i % 5 == 0 ? 1.6 : 0.8);
        g.strokeLine(cx + x * 61, cy + y * 61, cx + x * reach, cy + y * reach);
    }
    g.lineCap(LineCap::Round);
    g.setStroke(0x09161d, 7.0);
    g.strokeArc(cx, cy, 54.0, from, from + sweep);
    if (amount > 0.001) {
        g.setStroke(kAmber, 4.4);
        g.strokeArc(cx, cy, 54.0, from, at);
    }
    g.radialGradient(cx, cy - 21, 1, 76, lit ? 0x435962 : 0x344851, 0x132027);
    g.fillCircle(cx, cy, 47.0);
    g.setStroke(lit ? 0xc6d3ce : 0x506772, 1.25);
    g.stroke();
    g.setStroke(0x22343c, 1.0);
    g.strokeCircle(cx, cy, 44.5);
    g.fillStyle(kAmber);
    g.fillCircle(cx + 54.0 * cos(at), cy + 54.0 * sin(at), 4.0);
    lettering(g, 10.5, kAsh, TextAlign::Center);
    g.fillText("MIX", cx, cy - 15.0);
    const double percent = 100.0 * amount;
    if (abs(percent - roundToInt(percent)) < 0.00001) {
        digits(g, 24.0, kParchment, TextAlign::Center);
        g.fillText(format("%.0f%%", percent), cx, cy + 10.0);
    } else {
        digits(g, 21.0, kParchment, TextAlign::Center);
        if (percent < 0.1)
            g.fillText("<0.1%", cx, cy + 10.0);
        else if (percent > 99.9)
            g.fillText(">99.9%", cx, cy + 10.0);
        else
            g.fillText(format("%.1f%%", percent), cx, cy + 10.0);
    }
    if (endpoint != 0) {
        g.fillStyle(0x32444b);
        g.fillRoundRect(cx + endpoint * 28 - 19, cy + 48, 38, 18, 4);
    }
    lettering(g, 9.5, endpoint == -1 || amount == 0.0 ? kAmber : kAsh, TextAlign::Center);
    g.fillText("DRY", cx - 28, cy + 57.5);
    g.fillStyle(endpoint == 1 || amount == 1.0 ? kAmber : kAsh);
    g.fillText("WET", cx + 28, cy + 57.5);
}

void fader(Canvas& g, const Place& p, const Param& knob, double pivot, int colour, bool lit,
           bool dim, bool fineHz) {
    const bool stacked = p.h > 40;
    const double labelY = p.y + (stacked ? 11.0 : 16.0);
    const double x = p.start, y = p.line, w = p.width;
    const double thumb = x + w * knob.normalized();
    if (dim) g.globalAlpha(0.50);
    g.font(12.5);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(lit ? colour : kParchment);
    g.fillText(knob.name(), p.x, labelY);
    digits(g, 12, lit ? kParchment : colour, TextAlign::Right);
    if (fineHz)
        g.fillText(format("%.3f Hz", knob.value()), p.x + p.w, labelY);
    else
        g.fillText(knob.text(), p.x + p.w, labelY);
    g.setStroke(0x061219, 4.7);
    g.strokeLine(x, y + 0.3, x + w, y + 0.3);
    g.setStroke(0x435860, 1.3);
    g.strokeLine(x, y, x + w, y);
    if (pivot > 0 && pivot < 1) {
        g.setStroke(kAsh, 1.1);
        g.strokeLine(x + pivot * w, y - 4.5, x + pivot * w, y + 4.5);
    }
    g.setStroke(colour, 2.0);
    if (abs(thumb - x - pivot * w) > 0.1) g.strokeLine(x + pivot * w, y, thumb, y);
    g.fillStyle(0x060e12);
    g.fillRoundRect(thumb - 4.5, y - 7.0, 9.0, 15.0, 2.5);
    g.linearGradient(thumb, y - 6.5, thumb, y + 6.5, lit ? 0xffffff : kParchment,
                     blend(colour, kAsh, 0.55));
    g.fillRoundRect(thumb - 3.4, y - 6, 6.8, 12, 1.8);
    g.fillStyle(kShale);
    g.fillRect(thumb - 2.1, y - 0.7, 4.2, 1.4);
    g.globalAlpha(1.0);
}

void crosshair(Canvas& g, double x, double y, int ink, bool lit) {
    g.fillStyle(0x0a151a);
    g.fillCircle(x, y, 6.2);
    g.setStroke(ink, 1.7);
    g.stroke();
    g.fillStyle(ink);
    g.fillCircle(x, y, lit ? 4.4 : 2.6);
}

void guide(Canvas& g, double x, double y, double w, double h, int colour) {
    const double length = max(abs(w), abs(h));
    if (length < 2.0) return;
    g.setStroke(colour, 0.7);
    for (double d = 0.0; d < length; d += 6.0) {
        const double begin = d / length, end = min(1.0, (d + 2.4) / length);
        g.strokeLine(x + begin * w, y + begin * h, x + end * w, y + end * h);
    }
}

void marker(Canvas& g, double x, double y, bool lit, bool frozen) {
    const int colour = frozen ? 0xc5fffc : 0xfff8db;
    g.globalAlpha(0.72);
    guide(g, kWest, y, x - kWest, 0.0, kParchment);
    guide(g, x, y, 0.0, kSouth - y + 9.0, kParchment);
    g.globalAlpha(1);
    g.fillStyle(0x09222b);
    g.fillCircle(x, y, 11);
    g.fillStyle(colour);
    g.fillCircle(x, y, 8.6);
    g.setStroke(0x17313a, 1.3);
    g.strokeCircle(x, y, 15.0);
    if (lit) {
        g.setStroke(colour, 1.5);
        g.strokeCircle(x, y, 17.0);
    }
    for (int i = 0; i < 4; ++i) {
        const double a = i * pi * 0.5, dx = cos(a), dy = sin(a);
        g.setStroke(0x102b36, 1.6);
        g.strokeLine(x + 13 * dx, y + 13 * dy, x + 20 * dx, y + 20 * dy);
    }
}

// Keep an unfinished value in the editor. A partial entry such as "1."
// must not turn into a sequence of automation events.
struct Entry {
    int number = 0, places = -1, count = 0, id = -1;
    bool negative = false;

    void begin(int which) {
        number = 0;
        places = -1;
        count = 0;
        negative = false;
        id = which;
    }

    void key(const Pointer& p) {
        if (p.key("Backspace")) {
            if (places == 0)
                places = -1;
            else if (count > 0) {
                --count;
                number = number / 10;
                if (places > 0) --places;
            } else
                id = -1;
        } else if (p.key(".") || p.key(",")) {
            if (places < 0) places = 0;
        } else if (p.key("-") && id == kTrim)
            negative = !negative;
        else if (p.digit() >= 0 && count < 8 && places < 4) {
            number = 10 * number + p.digit();
            ++count;
            if (places >= 0) ++places;
        }
    }

    double value() const { return (negative ? -1.0 : 1.0) * number / pow(10.0, max(places, 0)); }

    bool percentValue() const {
        return id == kMix || id == kLate || id == kWidth || id == kBassTime || id == kAirTime ||
               id == kDiffusion || id == kMotion;
    }

    double plain() const {
        if (percentValue()) return 0.01 * value();
        if (id == kDecay) return 1000.0 * value();
        return value();
    }

    void display(Canvas& g, const Param& param) const {
        lettering(g, 12.5, kParchment, TextAlign::Left);
        g.fillText(param.name(), 23, 623);
        g.fillStyle(0x162b33);
        g.fillRoundRect(116, 611, 143, 24, 4);
        digits(g, 13.5, kAmber, TextAlign::Right);
        if (places < 0)
            g.fillText(format("%.0f", value()), 208, 623);
        else if (places == 0)
            g.fillText(format("%.0f.", value()), 208, 623);
        else if (places == 1)
            g.fillText(format("%.1f", value()), 208, 623);
        else if (places == 2)
            g.fillText(format("%.2f", value()), 208, 623);
        else if (places == 3)
            g.fillText(format("%.3f", value()), 208, 623);
        else
            g.fillText(format("%.4f", value()), 208, 623);
        g.textAlign(TextAlign::Left);
        if (percentValue())
            g.fillText("%", 220, 623);
        else if (id == kSize)
            g.fillText("m", 220, 623);
        else if (id == kDecay)
            g.fillText("s", 220, 623);
        else if (id == kGap || id == kRise || id == kRecovery || id == kArrival)
            g.fillText("ms", 220, 623);
        else if (id == kDuck || id == kTrim)
            g.fillText("dB", 220, 623);
        else
            g.fillText("Hz", 220, 623);
        g.font(12);
        g.fillStyle(kAsh);
        g.fillText("Enter to apply    Escape to cancel", 275, 623);
    }
};

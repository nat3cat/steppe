// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What Coppice, Marram and Pollard share: the output's ceiling, and what their
// editors are made of (knobs and buttons laid out as lists, the envelope's
// picture, the voice readout). Included in a script's namespace, after
// palette_earth.h, fastTanh() and lfoWave().

// The output's last word: untouched below -1 dBFS, then bent smoothly toward
// full scale.
double ceiling(double x) {
    const double t = 0.891250938;
    const double a = abs(x);
    if (a <= t) return x;
    const double y = t + (1.0 - t) * fastTanh((a - t) / (1.0 - t));
    return x < 0.0 ? -y : y;
}

// How a button looks, and what lights it.
constexpr int bChoice = 0;    // its parameter holds its value
constexpr int bToggle = 1;    // its parameter is on
constexpr int bSmallTab = 2;  // its tab is open
constexpr int bShape = 3;     // an LFO shape's icon, lit as bChoice is

struct Dial {
    int code = 0;  // what it edits
    double x = 0.0;
    double y = 0.0;
    double r = 0.0;
    int colour = 0;
    bool live = true;  // false: dimmed, as its setting does not apply
};

struct Button {
    int code = 0;
    int value = 0;
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
    int style = bChoice;
    int colour = 0;
    bool live = true;
};

// The knobs and buttons an editor shows now, where they are and what they edit.
struct Controls {
    Array<Dial, 64> dials;
    Array<Button, 96> buttons;
    int dialCount = 0;
    int buttonCount = 0;

    void clear() {
        dialCount = 0;
        buttonCount = 0;
    }

    void dial(int code, double x, double y, double r, int colour, bool live = true) {
        if (dialCount >= 64) return;
        Dial& d = dials[dialCount];
        d.code = code;
        d.x = x;
        d.y = y;
        d.r = r;
        d.colour = colour;
        d.live = live;
        ++dialCount;
    }

    void button(int code, int value, double x, double y, double w, double h, int style,
                int colour) {
        if (buttonCount >= 96) return;
        Button& b = buttons[buttonCount];
        b.code = code;
        b.value = value;
        b.x = x;
        b.y = y;
        b.w = w;
        b.h = h;
        b.style = style;
        b.colour = colour;
        b.live = true;
        ++buttonCount;
    }

    // n buttons for `code`'s values first .. first + n - 1, across w.
    void row(int code, int first, int n, double x, double y, double w, double h, int colour) {
        const double gap = 5.0;
        const double each = (w - gap * (n - 1)) / n;
        for (int k = 0; k < n; ++k)
            button(code, first + k, x + k * (each + gap), y, each, h, bChoice, colour);
    }

    // Dims the buttons placed since `first` was the count.
    void dimSince(int first) {
        for (int k = first; k < buttonCount; ++k) buttons[k].live = false;
    }

    // The knob within `reach` of a point, and the button at it; -1 for none.
    int dialAt(double x, double y, double reach = 6.0) const {
        for (int k = 0; k < dialCount; ++k) {
            const Dial& d = dials[k];
            const double dx = x - d.x, dy = y - d.y, r = d.r + reach;
            if (d.live && dx * dx + dy * dy <= r * r) return k;
        }
        return -1;
    }
    int buttonAt(double x, double y) const {
        for (int k = 0; k < buttonCount; ++k) {
            const Button& b = buttons[k];
            if (b.live && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return k;
        }
        return -1;
    }
};

// A knob's arc from 7 to 5 o'clock, lit between two positions on it, 0 to 1:
// from `from` (0.5 for a bipolar one) to its value.
void dialFace(Canvas& g, const Dial& d, double value, double from, bool hot) {
    const double start = 0.75 * pi, sweep = 1.5 * pi;
    g.lineCap(LineCap::Round);
    g.setStroke(kInk, d.r > 16 ? 5.0 : 4.0);
    g.strokeArc(d.x, d.y, d.r, start, start + sweep);
    g.setStroke(d.colour, d.r > 16 ? 3.6 : 3.0);
    const double at = g.dialArc(d.x, d.y, d.r, value, from);
    g.radialGradient(d.x, d.y - d.r * 0.25, 2, d.r - 3, hot ? kKnobHot : kKnobLight, kKnobDark);
    g.fillCircle(d.x, d.y, d.r - 5.5);
    g.setStroke(Theme::text, 1.8);
    g.strokeLine(d.x + cos(at) * (d.r - 12), d.y + sin(at) * (d.r - 12), d.x + cos(at) * (d.r - 7),
                 d.y + sin(at) * (d.r - 7));
}

// A button's face, and the style its text takes.
void buttonFace(Canvas& g, const Button& b, bool lit, bool hot) {
    g.buttonFace(b.x, b.y, b.w, b.h, min(b.h * 0.5, 11.0),
                 lit ? b.colour : (hot ? kRaisedHot : Theme::raised), !lit,
                 lit ? kInk : (hot ? Theme::text : Theme::textMuted), 9);
}

// A bShape button: a cycle of its LFO shape.
void drawShapeButton(Canvas& g, const Button& b, bool lit, bool hot) {
    g.fillStyle(lit ? 0x3A2F3F : (hot ? kRaisedHot : Theme::raised));
    g.fillRoundRect(b.x, b.y, b.w, b.h, 6);
    g.setStroke(lit ? b.colour : Theme::line, 1);
    g.stroke();
    const double x = b.x + 8, w = b.w - 16, middle = b.y + 4 + (b.h - 8) * 0.5;
    const double tall = (b.h - 8) * 0.4;
    g.setStroke(lit ? b.colour : (hot ? Theme::text : Theme::textFaint), 1.4);
    g.lineJoin(LineJoin::Round);
    g.beginPath();
    for (int i = 0; i <= 24; ++i) {
        const double t = i / 24.0;
        // The two random shapes run through three cycles.
        const int cycle = b.value >= 5 ? floorToInt(t * 3.0) : 0;
        const double v = lfoWave(b.value, b.value == 5 ? 0.0 : t * 0.999, cycle, 3);
        if (i == 0)
            g.moveTo(x + t * w, middle - v * tall);
        else
            g.lineTo(x + t * w, middle - v * tall);
    }
    g.stroke();
}

// How many voices sound, of how many, centred on x.
void drawVoices(Canvas& g, double x, int sounding, int most) {
    g.label("VOICES", x, 24, TextAlign::Center);
    g.fillStyle(Theme::text);
    g.monoFont(13);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillText(format("%d / %d", sounding, most), x, 42);
}

// An envelope's picture, with a handle where each of its attack, decay and
// release ends. The stages' widths grow with the log of their times.
struct EnvelopePicture {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
    double foot = 8.0;    // silence is this far above the bottom,
    double head = 10.0;   // full level this far under the top
    double attack = 0.0;  // ms
    double decay = 0.0;
    double sustain = 0.0;
    double release = 0.0;

    double stageWidth(double ms) const { return 10.0 + 22.0 * log2(1.0 + ms / 5.0); }
    double levelY(double level) const { return y + h - foot - (h - foot - head) * level; }

    // Handle k: 0 the attack's end, 1 the decay's, 2 the release's.
    double handleX(int k) const {
        const double total = stageWidth(attack) + stageWidth(decay) + stageWidth(release);
        const double s = min(1.0, (w - 16 - w * 0.16) / total);
        double at = x + 8 + stageWidth(attack) * s;
        if (k == 0) return at;
        at += stageWidth(decay) * s;
        if (k == 1) return at;
        return at + w * 0.16 + stageWidth(release) * s;
    }
    double handleY(int k) const { return levelY(k == 0 ? 1.0 : k == 1 ? sustain : 0.0); }

    // The handle nearest a point, at most 20 pixels off; -1 for none.
    int handleAt(double px, double py) const {
        int best = -1;
        double closest = 400.0;
        for (int k = 0; k < 3; ++k) {
            const double dx = px - handleX(k), dy = py - handleY(k);
            const double d = dx * dx + dy * dy;
            if (d < closest) {
                closest = d;
                best = k;
            }
        }
        return best;
    }

    // `held` is the handle being dragged, -1 for none; (px, py) is the
    // pointer while it drags nothing.
    void draw(Canvas& g, int colour, int held, double px, double py) const {
        const double x0 = x + 8, xa = handleX(0), xd = handleX(1);
        const double xs = xd + w * 0.16, xr = handleX(2);
        g.beginPath();
        g.moveTo(x0, levelY(0.0));
        g.lineTo(xa, levelY(1.0));
        for (int i = 1; i <= 24; ++i) {
            const double t = i / 24.0;
            g.lineTo(xa + (xd - xa) * t,
                     levelY(sustain + (1.0 - sustain) * (1.0 - t) * (1.0 - t) * (1.0 - t)));
        }
        g.lineTo(xs, levelY(sustain));
        for (int i = 1; i <= 24; ++i) {
            const double t = i / 24.0;
            g.lineTo(xs + (xr - xs) * t, levelY(sustain * (1.0 - t) * (1.0 - t) * (1.0 - t)));
        }
        g.lineTo(x0, levelY(0.0));
        g.closePath();
        g.fillStyle(colour);
        g.globalAlpha(0.12);
        g.fill();
        g.globalAlpha(1.0);
        g.setStroke(colour, 1.8);
        g.lineJoin(LineJoin::Round);
        g.stroke();
        for (int k = 0; k < 3; ++k) {
            const double hx = handleX(k), hy = handleY(k);
            const bool hot =
                held == k || (px >= hx - 9 && px < hx + 9 && py >= hy - 9 && py < hy + 9);
            g.fillStyle(kInk);
            g.fillCircle(hx, hy, hot ? 6 : 5);
            g.setStroke(colour, 1.8);
            g.stroke();
        }
    }

    // Where a note is that is in `stage` (1 attack to 4 release) at `level`.
    void drawNote(Canvas& g, int stage, double level) const {
        if (stage <= 0) return;
        const double at = clamp(level, 0.0, 1.0);
        const double x0 = x + 8, xa = handleX(0), xd = handleX(1);
        const double xs = xd + w * 0.16, xr = handleX(2);
        double nx = xd;
        if (stage == 1) nx = x0 + (xa - x0) * at;
        if (stage == 2)
            nx = xa +
                 (xd - xa) * clamp(1.0 - cbrt((at - sustain) / max(1.0 - sustain, 1e-6)), 0.0, 1.0);
        if (stage == 3) nx = xd + 0.5 * (xs - xd);
        if (stage == 4) nx = xs + (xr - xs) * clamp(1.0 - cbrt(at / max(sustain, 1e-6)), 0.0, 1.0);
        g.fillStyle(kLinen);
        g.fillCircle(nx, levelY(at), 3.5);
    }
};

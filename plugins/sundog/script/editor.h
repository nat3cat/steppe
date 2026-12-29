// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Surface surface;
Entry entry;
int hover = 0, drag = 0, focus = 0, option = -1, slot = -1;
int brush = -1, selected = -1, playing = -1, handle = 0;
double prior = 0.0, position = 0.0;
bool moved = false, erase = false, canUndo = false;
Array<double, kRays> saved;

void editor(Editor& e) {
    e.size(1104, 696);
    e.keyInput();
    e.routes(635, 411, 447, 122);
    surface.layout();
}

const Param& control(int i) const {
    if (i == 1) return level;
    if (i == 2) return duty;
    if (i == 3) return sub;
    if (i == 4) return scatter;
    if (i == 5) return halo;
    if (i == 6) return interval;
    if (i == 7) return stiff;
    if (i == 8) return detune;
    if (i == 9) return spread;
    if (i == 10) return cutoff;
    if (i == 11) return resonance;
    if (i == 12) return follow;
    if (i == 13) return depth;
    if (i == 14) return touch;
    if (i == 15) return pitch;
    if (i == 16) return fine;
    if (i == 17) return travel;
    if (i == 18) return turn;
    if (i == 19) return speed;
    if (i == 20) return reach;
    if (i == 21) return attack;
    if (i == 22) return decay;
    if (i == 23) return sustain;
    if (i == 24) return release;
    if (i == 25) return rise;
    if (i == 26) return fall;
    if (i == 27) return hold;
    if (i == 28) return fade;
    if (i == 29) return glide;
    if (i == 30) return bend;
    if (i == 31) return velocity;
    if (i == 32) return lfoRate;
    if (i == 33) return vibrato;
    if (i == 34) return ensemble;
    if (i == 35) return space;
    if (i == 36) return time;
    if (i == 37) return output;
    if (i == 38) return core;
    if (i == 39) return mode;
    if (i == 40) return lfoWave;
    if (i == 41) return play;
    if (i == 42) return sync;
    if (i == 43) return bendA;
    if (i == 44) return bendD;
    if (i == 45) return bendR;
    if (i == 46) return bendRise;
    if (i == 47) return bendFall;
    if (i == 48) return bendFade;
    return output;
}

bool percentField(int i) const {
    return (i <= 9 && i != 6 && i != 8) || i == 11 || i == 12 || i == 17 || i == 18 || i == 23 ||
           i == 27 || i == 31 || i == 34 || i == 35;
}
bool live(int i) const {
    if (i == 2) return core.index() == 3;
    if (i >= 10 && i <= 14) return mode.index() != 3;
    if (i == 19) return sync.index() == 0;
    if (i == 29) return play.index() != 0;
    return true;
}

void read(Canvas& g, int i, double x, double y, int ink, double font = 11.5) const {
    if (entry.field == i) {
        g.fillStyle(night);
        g.fillRoundRect(x - 38, y - 10, 76, 20, 3);
        entry.draw(g, x, y, font, gold);
        return;
    }
    const Param& p = control(i);
    if (!live(i)) {
        digits(g, "—", x, y, font, dim, TextAlign::Center);
        return;
    }
    const double n = p;
    const char* str = percentField(i)                ? format("%.0f%%", n * 100.0)
                      : i == 6                       ? format("%.3f", n)
                      : i == 8 || i == 16 || i == 33 ? format("%.1f ct", n)
                      : i == 15                      ? format("%.2f st", n)
                      : i == 13 || i == 14           ? format("%.2f oct", n)
                      : i == 30                      ? format("%.0f", n)
                      : i == 20                      ? format("%.0f", n)
                      : i == 10 ? (n >= 1000 ? format("%.2f k", n * .001) : format("%.0f Hz", n))
                      : i == 19 || i == 32 ? format("%.2f Hz", n)
                      : i == 37            ? (n <= -48.0 ? "-inf" : format("%.1f dB", n))
                      : n >= 1000          ? format("%.2f s", n * .001)
                      : n < 10             ? format("%.2f ms", n)
                                           : format("%.0f ms", n);
    digits(g, str, x, y, font, i == hover || i == drag || i == focus ? paper : ink,
           TextAlign::Center);
}

void chip(Canvas& g, int i, const char* name, int ink) const {
    const Field& f = surface.box[i];
    const bool lit = i == hover || i == drag || i == focus;
    g.fillStyle(lit ? rule : (i == 17 || i == 18 ? 0x30253F : night));
    g.fillRoundRect(f.x, f.y, f.w, f.h, 5);
    caption(g, name, f.x + 10, f.mid(), 10.4, live(i) ? shade : dim, TextAlign::Left);
    read(g, i,
         f.x + f.w -
             (i == 30   ? 18.0
              : i == 31 ? 20.0
              : i == 29 ? 24.5
                        : 35.0),
         f.mid(), ink, i >= 29 && i <= 32 ? 10.6 : 11.5);
}

void choices(Canvas& g, int id, int ink) const {
    const Field& f = surface.box[id];
    const Param& p = control(id);
    const Array<const char*, 4> filters = {"Low pass", "Band", "High pass", "Open"};
    const Array<const char*, 3> modes = {"Poly", "Mono", "Legato"};
    const double w = f.w / f.count;
    g.fillStyle(night);
    g.fillRoundRect(f.x, f.y, f.w, f.h, 5);
    for (int k = 0; k < f.count; ++k) {
        const bool lit = p.index() == k;
        const double x = f.x + k * w;
        if (lit || (hover == id && option == k)) {
            g.fillStyle(lit ? ink : rule);
            g.fillRoundRect(x + 1.5, f.y + 1.5, w - 3, f.h - 3, 4);
        }
        const int col = lit ? night : shade;
        if (id == 38 || id == 40)
            pathWave(g, x + .5 * w - 10, f.mid(), 20, 12, k, id == 40, col);
        else
            caption(g, id == 39 ? filters[k] : modes[k], x + .5 * w, f.mid(), 11, col,
                    TextAlign::Center);
    }
}

void knobs(Canvas& g) const {
    const Array<const char*, 14> names = {"Level",     "Duty",    "Sub",     "Phase", "Level",
                                          "Spacing",   "Stretch", "Detune",  "Width", "Cutoff",
                                          "Resonance", "Follow",  "Contour", "Accent"};
    for (int i = 1; i <= 14; ++i) {
        const Field& f = surface.box[i];
        const double x = f.centre(), y = f.y + 26;
        const bool on = live(i);
        const bool lit = i == hover || i == drag || i == focus;
        const int col = i <= 4 ? gold : i <= 9 ? rose : blue;
        const double home = i == 12 || i == 13 || i == 14 ? .5 : 0.0;
        const double norm = control(i).normalized();
        if (!on) g.globalAlpha(.44);
        g.fillStyle(night);
        g.fillCircle(x, y + 2, 23);
        g.setStroke(lit ? dim : rule, 3.7);
        g.strokeArc(x, y, 23, .75 * pi, 2.25 * pi);
        g.setStroke(col, 3.0);
        const double angle = g.dialArc(x, y, 23, norm, home);
        g.linearGradient(x, y - 21, x, y + 21, lit ? 0x63526D : 0x4A435D, 0x2A253B);
        g.fillCircle(x, y, 18.75);
        g.setStroke(lit ? paper : 0x625976, .65);
        g.strokeCircle(x, y, 18.75);
        line(g, x + 10 * cos(angle), y + 10 * sin(angle), x + 17 * cos(angle), y + 17 * sin(angle),
             2.5, col);
        caption(g, names[i - 1], x, 362, 11.6, paper, TextAlign::Center);
        g.globalAlpha(1);
        read(g, i, x, 380, col, 11.55);
    }
}
void mixer(Canvas& g, int i, const char* name) const {
    const Field& f = surface.box[i];
    const bool lit = i == hover || i == focus || i == drag;
    const int ink = i == 37 ? gold : blue;
    const double y = f.y + 28, x = f.x + 6;
    const double w = f.w - 12;
    const double v = x + w * control(i).normalized();
    caption(g, name, f.centre(), f.y + 7, 11.5, paper, TextAlign::Center);
    line(g, x, y, x + w, y, 4.4, night);
    line(g, x, y, v, y, 2.45, ink);
    g.fillStyle(lit ? paper : ink);
    g.fillRoundRect(v - 3.25, y - 6, 6.5, 12, 1.6);
    read(g, i, f.centre(), f.y + 47, ink);
}
void envelope(Canvas& g, int which) const {
    const double x = 17 + 302 * which;
    const int i = 21 + which * 4;
    const int col = which == 0 ? gold : blue;
    g.fillStyle(0x181526);
    g.fillRoundRect(x, 410, 284, 91, 6);
    caption(g, which == 0 ? "AMPLITUDE" : "CONTOUR", x + 10, 423, 10.5, col, TextAlign::Left);
    const int edit = editGraph && drag > 0 ? drag : handle;
    const int base = 43 + 3 * which;
    if (edit >= base && edit < base + 3)
        digits(g, format("Bend  %.0f%%", 100.0 * control(edit)), x + 273, 423, 10.7, paper,
               TextAlign::Right);
    else if (handle == 0)
        caption(g, "Drag curve to bend", x + 273, 423, 10, dim, TextAlign::Right);
    line(g, x + 10, 495, x + 273, 495, 1.0, rule);
    const double a = control(i).normalized(), d = control(i + 1).normalized();
    const double s = control(i + 2), r = control(i + 3).normalized();
    const Array<const char*, 4> names = {"A", "D", "S", "R"};
    g.beginPath();
    for (int k = 0; k <= 4; ++k) {
        const double u = envX(which, k, a, d, r), v = envY(k, s);
        if (k == 0)
            g.moveTo(u, v);
        else {
            const double prevX = envX(which, k - 1, a, d, r), prevY = envY(k - 1, s);
            const int slope = 43 + 3 * which + (k == 1 ? 0 : k == 2 ? 1 : 2);
            for (int j = 1; j <= 24; ++j) {
                const double f = j / 24.0;
                g.lineTo(lerp(prevX, u, f), lerp(prevY, v, course(f, control(slope))));
            }
        }
    }
    g.setStroke(col, 1.7);
    g.stroke();
    g.lineTo(x + 10, 495);
    g.closePath();
    g.linearGradient(0, 438, 0, 497, col, 0x39334F);
    g.globalAlpha(.22);
    g.fill();
    g.globalAlpha(1);
    for (int k = 0; k < 4; ++k) {
        const double u = envX(which, k + 1, a, d, r), v = envY(k + 1, s);
        const Field& f = surface.box[i + k];
        const bool on = i + k == hover || i + k == drag || i + k == focus || i + k == handle;
        g.fillStyle(on ? paper : col);
        g.fillCircle(u, v, on ? 5.6 : 3.9);
        g.setStroke(night, 1.15);
        g.stroke();
        if (on) {
            g.fillStyle(rule);
            g.fillRoundRect(f.x + 1, f.y, f.w - 2, f.h, 4);
        }
        caption(g, names[k], f.centre(), 513, 9.5, shade, TextAlign::Center);
        read(g, i + k, f.centre(), 530, col, 10.7);
    }
}

void table(Canvas& g) const {
    g.linearGradient(0, 0, 0, 257, 0x171627, 0x2B233F);
    g.fillRect(0, 0, 692, 257);
    emblem(g);
    const Array<const char*, 6> tools = {"Root", "Odd", "Saw", "Bell", "Clear", "Undo"};
    for (int k = 0; k < 6; ++k) {
        const double x = toolX(k);
        const bool hot = hover == 110 + k;
        const bool off = k == 5 && !canUndo;
        g.fillStyle(hot && !off ? 0x524352 : 0x2B283E);
        g.fillRoundRect(x, 14, 70, 29, 5);
        caption(g, tools[k], x + 35, 28.5, 11.7, off ? dim : (k == 5 ? gold : paper),
                TextAlign::Center);
    }
    caption(g, "HARMONICS", firstBar, 67, 11.5, gold, TextAlign::Left);
    const int n = drag == 100 ? brush : slot;
    if (entry.field > 0) {
        const int id = entry.field;
        const char* tip = (id >= 21 && id <= 29 && id != 23 && id != 27) || id == 36
                              ? "Time in ms     k multiplies by 1000"
                          : id == 10 || id == 19 || id == 32
                              ? "Frequency in Hz     k multiplies by 1000"
                              : "Type value     Enter confirms     Esc cancels";
        caption(g, tip, 123, 67, 11.4, paper, TextAlign::Left);
    } else if (n >= 0) {
        const double multiple = 1 + n * interval;
        const double b = .017 * stiff * stiff * stiff;
        const double ratio = multiple * sqrt(1.0 + b * (multiple * multiple - 1));
        digits(g, format("Line %d    %.1f%%    %.3f x root", n + 1, rays[n] * 100, ratio), 123, 67,
               11.2, paper, TextAlign::Left);
    } else {
        caption(g, "Drag to draw     Alt erases     Shift draws a line", 123, 67, 11, shade,
                TextAlign::Left);
    }
    g.fillStyle(blue);
    g.fillCircle(522, 67, 3.1);
    caption(g, "Rising", 532, 67, 11, shade, TextAlign::Left);
    g.fillStyle(rose);
    g.fillCircle(594, 67, 3.1);
    caption(g, "Falling", 604, 67, 11, shade, TextAlign::Left);
    for (int i = 0; i <= 4; ++i) {
        const double v = lerp(baseY, barTop, i * .25);
        line(g, firstBar, v, firstBar + bar * 24, v, .85, rule);
    }
    const double avail = baseY - barTop;
    for (int i = 0; i < kRays; ++i) {
        const double x = firstBar + (i + .5) * bar;
        const double h = avail * rays[i];
        const bool on = i == n || (i == selected && n < 0);
        const double y = baseY - h;
        if (on) {
            g.fillStyle(0x44384E);
            g.fillRoundRect(x - 12, barTop - 4, 24, avail + 6, 3);
        }
        line(g, x, baseY, x, barTop, .8, 0x3C354C);
        const bool active = i < reach.index();
        g.linearGradient(x, baseY, x, y - 3, active ? 0x68475A : 0x4B4059,
                         on       ? paper
                         : active ? gold
                                  : 0xBE95B5);
        g.fillRoundRect(x - 8.6, y - 1, 17.2, h + 1, 2);
        line(g, x - 7.7, y, x + 7.7, y, 2, on ? paper : active ? gold : 0xD5A6C1);
        if (leader.get() > .0001) {
            const double u = baseY - avail * min(1.0, sqrt(1.8 * abs(forward[i])));
            const double d = baseY - avail * min(1.0, sqrt(1.8 * abs(back[i])));
            if (u < baseY - .5) {
                g.fillStyle(blue);
                g.fillCircle(x - 5, u, 3.5);
                g.setStroke(night, 1.0);
                g.stroke();
            }
            if (d < baseY - .5) {
                g.fillStyle(rose);
                g.fillCircle(x + 5, d, 3.5);
                g.setStroke(night, 1.0);
                g.stroke();
            }
        }
        digits(g, format("%d", i + 1), x, 230, 10.8,
               on       ? paper
               : active ? gold
                        : shade,
               TextAlign::Center);
    }
    const double end = firstBar + bar * reach.index();
    line(g, firstBar, 244, firstBar + bar * kRays, 244, 1.4, rule);
    line(g, firstBar, 244, end, 244, 1.8, gold);
    g.fillStyle(hover == 102 || drag == 102 ? paper : gold);
    g.fillRoundRect(end - 3.5, 238.5, 7, 11, 2);
}

void dialSky(Canvas& g) const {
    const bool active = drag == 101 || hover == 101;
    const double x = lerp(west, east, turn.normalized());
    const double y = lerp(south, north, travel.normalized());
    skyMap(g, x, y, leader.get(), active);
    chip(g, 17, "Travel", gold);
    chip(g, 18, "Turn", gold);
    caption(g, "FLIGHT", 898, 28, 11.8, paper, TextAlign::Center);
    const Field& f = surface.box[42];
    g.fillStyle(hover == 42 ? rule : night);
    g.fillRoundRect(f.x, f.y, f.w, f.h, 5);
    caption(g, "Clock", f.x + 10, f.mid(), 10.4, shade, TextAlign::Left);
    caption(g, sync.text(), f.x + 81, f.mid(), 11.5, gold, TextAlign::Center);
    g.setStroke(gold, 1.3);
    g.beginPath();
    g.moveTo(f.x + 114, f.mid() - 2);
    g.lineTo(f.x + 117, f.mid() + 2);
    g.lineTo(f.x + 120, f.mid() - 2);
    g.stroke();
    chip(g, 19, "Rate", gold);
    chip(g, 20, "Reach", gold);
}
void keysView(Canvas& g) const {
    const PianoKeys& k = surface.keyboard;
    Array<double, 85> liveKeys;
    for (int v = 0; v < kVoices; ++v) {
        const int n = keys[v] - 24;
        if (n >= 0 && n < 85) liveKeys[n] = max(liveKeys[n], loudness[v]);
    }
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 85; ++i) {
            const bool black = k.black[i];
            if ((j == 1) != black) continue;
            const double x = k.left[i], w = k.right[i] - x - 1;
            const double h = black ? k.blackLength : k.bottom - k.top;
            const bool press = playing == i || liveKeys[i] > .001;
            g.fillStyle(press ? (black ? rose : gold) : black ? night : 0x6e657e);
            g.fillRoundRect(x, k.top, w, h, 2.5);
            if (black && !press) {
                g.fillStyle(0x2a243a);
                g.fillRoundRect(x + 1.5, k.top + 1.5, w - 3, h - 5, 2);
            }
            if (i % 12 == 0)
                digits(g, format("C%d", i / 12 + 1), x + .5 * w, k.bottom - 7.5, 9.3,
                       press ? night : paper, TextAlign::Center);
        }
    }
}
void draw(Canvas& g) {
    surface.layout();
    g.fillStyle(violet);
    g.fillRect(0, 0, 1104, 696);
    table(g);
    dialSky(g);
    line(g, 0, 257, 1104, 257, 1, rule);
    caption(g, "CENTRE", 22, 281, 11.6, gold, TextAlign::Left);
    choices(g, 38, gold);
    caption(g, "HALO", 318, 281, 11.6, rose, TextAlign::Left);
    chip(g, 15, "Pitch", rose);
    chip(g, 16, "Fine", rose);
    caption(g, "FILTER", 697, 281, 11.6, blue, TextAlign::Left);
    choices(g, 39, blue);
    line(g, 296, 270, 296, 382, 1, rule);
    line(g, 674, 270, 674, 382, 1, rule);
    knobs(g);
    g.fillStyle(night);
    g.fillRect(0, 398, 1104, 152);
    envelope(g, 0);
    envelope(g, 1);
    g.fillStyle(0x201C30);
    g.fillRoundRect(619, 410, 467, 131, 5);
    choices(g, 41, gold);
    chip(g, 29, "Glide", gold);
    chip(g, 30, "Bend", gold);
    chip(g, 31, "Vel", gold);
    line(g, 280, 562, 280, 619, 1, rule);
    choices(g, 40, rose);
    if (leader.get() > .001) {
        g.fillStyle(rose);
        g.fillCircle(421 + 121 * moving.get(), 588, 2.0);
    }
    chip(g, 32, "Rate", rose);
    chip(g, 33, "Vibrato", rose);
    line(g, 562, 562, 562, 619, 1, rule);
    mixer(g, 34, "Ensemble");
    mixer(g, 35, "Space");
    mixer(g, 36, "Time");
    mixer(g, 37, "Output");
    for (int i = 0; i < 2; ++i) {
        const double db = gainToDb(i == 0 ? left.get() : right.get());
        const double x = 1020.0 + i * 8;
        for (int j = 0; j < 17; ++j) {
            const bool high = db >= -48.0 + 3.0 * j;
            g.fillStyle(!high ? rule : j >= 16 ? rose : j >= 14 ? gold : blue);
            g.fillRect(x, 617 - j * 3.5, 5, 2.45);
        }
    }
    caption(g, "VOICES", 1063, 572, 9, dim, TextAlign::Center);
    digits(g, format("%d", voices.get()), 1063, 594, 18, paper, TextAlign::Center);
    keysView(g);
    if (clockOpen) clockList(g);
}

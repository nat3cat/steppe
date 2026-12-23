// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Surface ui;
Zoom zoom;
SampleTuner tuner;
Entry entry;
int hover = 0, focus = 0, held = 0, flag = -1, selected = 0, sounding = -1;
int menu = 0, row = -1, feedback = 0, target = -1;
bool enteringFrames = false, guide = false, pan = false, pairLoop = false;
double mouse = -100.0, heightAt = -100.0, anchor = 0.0, origin = 0.0, previous = 0.0, oldY = 0.0,
       oldX = 0.0;
Array<double, 33> scratch;

void editor(Editor& e) {
    e.size(1104, 716);
    e.keyInput();
    e.file(source, 208, 13, 312, 34);
    e.routes(731, 420, 350, 122);
    ui.set(map.index() == 1, engine.index());
}

const Param& control(int id) const {
    if (id == 1) return engine;
    if (id == 2) return map;
    if (id == 5) return snap;
    if (id == 8) return parts;
    if (id == 9) return sensitivity;
    if (id == 10) return choke;
    if (id == 13 || id == 26) return begin;
    if (id == 14 || id == 27) return end;
    if (id == 15) return loopIn;
    if (id == 16) return loopOut;
    if (id == 17) return splice;
    if (id == 18) return backwards;
    if (id == 19) return once;
    if (id == 20) return loop;
    if (id == 21) return root;
    if (id == 22) return pitch;
    if (id == 23) return fine;
    if (id == 24) return follow;
    if (id == 25) return bend;
    if (id == 29) return timing;
    if (id == 30) return freeze;
    if (id == 31) return harmony;
    if (id == 32) return speed;
    if (id == 33) return grain;
    if (id == 34) return scan;
    if (id == 35) return spray;
    if (id == 36) return drift;
    if (id == 37) return width;
    if (id == 38) return attack;
    if (id == 39) return decay;
    if (id == 40) return sustain;
    if (id == 41) return release;
    if (id == 42) return filter;
    if (id == 43) return cutoff;
    if (id == 44) return q;
    if (id == 45) return touch;
    if (id == 46) return velocity;
    return output;
}
bool sampleView() const { return source.loaded() && zoom.b - zoom.a < 240.0; }
bool looping() const { return !once.on() && loop.index() != 0; }
bool holding() const { return !once.on() && freeze.on() && engine.index() != 0; }
bool lit(int i) const {
    if (i >= 4 && i <= 17 && !source.loaded()) return false;
    if (i == 15 || i == 16) return looping();
    if (i == 17) return !once.on() && loop.index() == 1 && engine.index() == 0;
    if (i == 20 || i == 30) return !once.on();
    if (i == 24) return map.index() == 0;
    if (i == 29) return !holding();
    if (i == 32) return !holding() && timing.index() == 0;
    if (i == 34) return holding();
    if (i >= 43 && i <= 45) return filter.index() != 3;
    return true;
}
int tint(int i) const {
    if (i == 1 || i == 2) return mint;
    if (i == 7 || i == 6 || i == 10 || i == 8 || i == 9) return violet;
    if (i == 12 || (i >= 15 && i <= 17) || i == 20) return gold;
    if (i == 18 || i == 19) return coral;
    return blue;
}
void button(Canvas& g, int id, const char* title, bool on) const {
    const Field& b = ui.box[id];
    const int color = tint(id);
    const bool white = id > 28;
    const bool active = lit(id);
    const bool hot = active && hover == id;
    const bool selectedOn = on && active;
    plaque(g, b.x, b.y, b.w, b.h,
           white ? (selectedOn ? pine
                    : hot      ? shade
                               : paper)
                 : (selectedOn ? color
                    : hot      ? slate
                               : mark));
    caption(g, title, b.centre(), b.middle(), 12,
            white     ? (!active ? slate
                         : on    ? ice
                                 : ink)
            : !active ? dim
            : on      ? well
                      : ice,
            TextAlign::Center);
}
void segment(Canvas& g, int id, int selectedId, int index, const char* title) const {
    const Field& b = ui.box[id];
    const bool pale = id == 42;
    const bool on = selectedId == index && lit(id);
    const double dx = b.w / b.count;
    const double x = b.x + dx * index;
    if (index == 0) plaque(g, b.x, b.y, b.w, b.h, pale ? shade : mark);
    if (on)
        plaque(g, x + 2, b.y + 2, dx - 4, b.h - 4, pale ? ink : tint(id));
    else if (hover == id && b.choiceAt(mouse) == index && lit(id))
        plaque(g, x + 2, b.y + 2, dx - 4, b.h - 4, pale ? paper : slate);
    caption(g, title, x + .5 * dx, b.middle(), pale ? 11 : 12,
            pale ? (on ? paper : ink)
                 : (!lit(id) ? dim
                    : on     ? well
                             : ice),
            TextAlign::Center);
}
void field(Canvas& g, int i, const char* title) const {
    const Field& b = ui.box[i];
    const Param& p = control(i);
    const bool pale = i >= 38;
    const double y = b.middle();
    const int fg = lit(i) ? pale ? pine : tint(i) : dim;
    plaque(g, b.x, b.y, b.w, b.h,
           pale ? (hover == i ? shade : paper)
                : (lit(i) && (hover == i || held == i) ? 0x2a4c5b : mark));
    if (focus == i) {
        g.setStroke(pale ? pine : tint(i), 1.0);
        g.strokeRoundRect(b.x + .5, b.y + .5, b.w - 1, b.h - 1, 4);
    }
    if (entry.field == i) {
        entry.draw(g, b.centre(), y, 13, fg);
        return;
    }
    caption(g, title, b.x + 8, y, pale ? 10 : 11,
            pale     ? slate
            : lit(i) ? ice
                     : hint,
            TextAlign::Left);
    const double x = b.x + b.w - 8;
    if (i == 21) {
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(fg);
        g.monoFont(12);
        fillNote(g, root.index(), x, y);
    } else if (i >= 13 && i <= 16) {
        const double at = edge(i - 13);
        digits(g,
               sampleView() ? format("%d fr", roundToInt(at)) : format("%.4f s", at / sampleRate()),
               x, y, 11.5, fg, TextAlign::Right);
    } else {
        const char* label = p.text();
        g.monoFont(11.5);
        const double available = b.w - 14 - g.measureText(title);
        digits(g, label, x, y, g.measureText(label) > available ? 9.75 : 11.5, fg,
               TextAlign::Right);
    }
}

void fader(Canvas& g, int i) const {
    const Field& b = ui.box[i];
    const Param& p = control(i);
    const int color = i == 47 || (i >= 43 && i < 46) ? rust : pine;
    const double x = b.x + 9, w = b.w - 18, y = b.y + .5 * b.h;
    const double u = x + p.normalized() * w;
    caption(g, p.name(), b.centre(), y - 19, 12, lit(i) ? ink : slate, TextAlign::Center);
    g.fillStyle(shade);
    g.fillRoundRect(x, y - 2, w, 4, 2);
    if (lit(i)) {
        g.fillStyle(color);
        g.fillRoundRect(x, y - 2, max(.1, u - x), 4, 2);
        g.fillStyle(hover == i || held == i ? color : ink);
        g.fillRoundRect(u - 4.5, y - 7, 9, 14, 2.2);
        line(g, u, y - 4, u, y + 4, 1, paper);
    }
    if (entry.field == i)
        entry.draw(g, b.centre(), y + 18, 13, color);
    else
        digits(g, lit(i) ? p.text() : "—", b.centre(), y + 18, 12, lit(i) ? color : slate,
               TextAlign::Center);
    if (focus == i) {
        g.setStroke(color, 1);
        g.strokeRoundRect(b.x, b.y, b.w, b.h, 4);
    }
}
void wordmark(Canvas& g) const {
    for (int i = 0; i < 4; ++i) {
        const double y = 17 + 6 * i;
        line(g, 21, y + 8, 33, y - 3, 2.0, i < 2 ? mint : blue);
        line(g, 33, y - 3, 42, y + 4, 2.0, i < 2 ? mint : blue);
        line(g, 42, y + 4, 49, y, 2.0, i < 2 ? mint : blue);
        line(g, 49, y, 60, y + 8, 2.0, i < 2 ? mint : blue);
    }
    g.fillStyle(ice);
    g.serifFont(30);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Moraine", 72, 29.5);
    segment(g, 1, engine.index(), 0, "Tape");
    segment(g, 1, engine.index(), 1, "Stretch");
    segment(g, 1, engine.index(), 2, "Cloud");
    segment(g, 2, map.index(), 0, "Pitched");
    segment(g, 2, map.index(), 1, "Slices");
    button(g, 3, guide ? "Close" : "Guide", guide);
}

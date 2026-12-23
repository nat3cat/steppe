// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Acoustic history follows the transport. A drag or a paused frame owns
// its own copy, independent of the moving hand on the audio thread.
struct Page {
    Array<float, 24576> power;
    Array<float, 2048> input, score, gain;
    Array<int, 2048> state;
    int cursor = 0, count = 0;
    int at(int age) const { return (cursor - 1 - age) & 2047; }
    double energy(int age, int j) const {
        return age >= 0 && age < count ? power[at(age) * 12 + j] : 0.0;
    }
};

Page page;
Entry entry;
int span = 4, example = 0, grab = 0, begin = 0, end = 0, anchor = 0, brush = 0;
bool paused = false, inside = false, shifted = false, typing = false, blending = false,
     marked = false;
double x = 0.0, y = 0.0, px = 0.0, py = 0.0, ink = 0.0;
void editor(Editor& e) {
    e.size(1048, 636);
    e.keyInput();
}
void capture() {
    page.cursor = cursor.get();
    page.count = count.get();
    for (int i = 0; i < 2048; ++i) {
        page.input[i] = strength[i];
        page.score[i] = level[i];
        page.gain[i] = change[i];
        page.state[i] = motion[i];
        for (int j = 0; j < 12; ++j) page.power[12 * i + j] = cells[12 * i + j];
    }
}
void freeze() {
    if (!paused) capture();
    paused = !paused;
    marked = false;
}
const Param& profile(int which, int j) const {
    if (which == 0) return band[j].keep;
    return band[j].reject;
}
double amount(int which, int j) const { return profile(which, j).value(); }
bool exists(int which) const {
    for (int j = 0; j < 12; ++j)
        if (amount(which, j) > -60.0) return true;
    return false;
}
void remove(int which) {
    for (int j = 0; j < 12; ++j) profile(which, j).reset();
    marked = false;
}
double ageAt(double a) const { return clamp((718.0 - a) / 654.0, 0.0, 1.0) * (256 * span - 1); }
double eventX(int age) const { return 718.0 - 654.0 * age / (256 * span - 1); }
void mark(int age) {
    begin = min(anchor, age);
    end = max(anchor, age);
    if (end - begin < 3) {
        // A click picks the strongest nearby attack and some of its body.
        int peakAt = age;
        double high = -144.0;
        for (int j = max(0, age - 4); j <= min(age + 4, page.count - 1); ++j) {
            const double v = page.input[page.at(j)];
            if (v > high) {
                peakAt = j;
                high = v;
            }
        }
        begin = max(0, peakAt - 8);
        end = min(256 * span - 1, peakAt + 1);
    }
}
void learn() {
    Array<double, 12> shape;
    double top = 0.0;
    for (int j = 0; j < 12; ++j) {
        double sum = 0.0;
        for (int i = begin; i <= end; ++i) sum += page.energy(i, j);
        shape[j] = sum;
        top = max(sum, top);
    }
    if (top <= 1e-14) {
        marked = false;
        return;
    }
    const bool combine = blending && exists(example);
    double highest = 0.0;
    for (int j = 0; j < 12; ++j) {
        const double a = profile(example, j).gain();
        shape[j] = shape[j] / top + (combine ? a * a : 0.0);
        highest = max(highest, shape[j]);
    }
    for (int j = 0; j < 12; ++j) {
        const double power = shape[j] / highest;
        profile(example, j).edit(power <= .000001 ? -60.0 : 10.0 * log10(power));
    }
    marked = true;
}
int binAt(double a) const { return clamp(floorToInt((a - 762) / 21.0), 0, 11); }
void drawBands(int i, double db) {
    const int n = abs(i - brush);
    if (!n) profile(example, i).edit(db);
    for (int j = 1; j <= n; ++j) {
        const int at = brush + (i > brush ? j : -j);
        profile(example, at).edit(lerp(ink, db, j * 1.0 / n));
    }
    brush = i;
    ink = db;
    marked = false;
}
bool over(double a, double b, double w, double h) const {
    return inside && x >= a && x < a + w && y >= b && y < b + h;
}
const Param& control(int i) const {
    if (i == 1) return threshold;
    if (i == 2) return gap;
    if (i == 3) return depth;
    if (i == 4) return attack;
    if (i == 5) return hold;
    if (i == 6) return release;
    if (i == 7) return slope;
    if (i == 8) return strike;
    if (i == 9) return body;
    if (i == 10) return length;
    if (i == 11) return retrigger;
    if (i == 12) return focus;
    if (i == 13) return hp;
    return lp;
}
int controls() const { return mode.index() == 3 ? 9 : 6; }
int field(int i) const {
    if (mode.index() == 1 && i == 1) return 7;
    if (mode.index() == 3 && i >= 2) return i < 6 ? i + 6 : i - 2;
    return i + 1;
}
double width() const { return 1012.0 / controls(); }
int under() const {
    if (over(18, 458, 1012, 100))
        return field(clamp(floorToInt((x - 18) / width()), 0, controls() - 1));
    if (over(751, 245, 271, 55)) return 12;
    if (over(751, 402, 271, 44)) return x < 888 ? 13 : 14;
    return 0;
}
double yAt(double db) const { return 253.0 + (6.0 - db) * 1.4375; }
double levelAt(double v) const { return 6.0 - (v - 253.0) / 1.4375; }
double freqX(double f) const { return 766.0 + 244.0 * log(f / 20.0) / log(1100.0); }
double hzAt(double a) const { return 20.0 * pow(1100.0, (a - 766.0) / 244.0); }
int closest() const { return abs(x - freqX(hp)) < abs(x - freqX(lp)) ? 13 : 14; }
double barDb(double b) const { return clamp((b - 113) * (-60.0 / 88.0), -60.0, 0.0); }
void finish() {
    const int i = entry.field;
    if (i && entry.length) {
        const double v = entry.value();
        control(i).edit(i == 12 ? v * .01 : i == 3 || i == 2 ? abs(v) : v);
    }
    entry.start(0);
}
void tab(bool reverse) {
    const int size = controls() + 3;
    int here = reverse ? 0 : -1;
    for (int i = 0; i < controls(); ++i)
        if (entry.field == field(i)) here = i;
    if (entry.field >= 12) here = controls() + entry.field - 12;
    finish();
    const int next = wrap(here + (reverse ? -1 : 1), size);
    entry.start(next < controls() ? field(next) : 12 + next - controls());
}
void adjust(int i, double steps, bool fine) {
    const auto& p = control(i);
    const double n = steps * (fine ? .1 : 1.0);
    if ((i >= 4 && i <= 6) || i == 10 || i >= 13)
        p.editNormalized(p.normalized() + n * .015);
    else
        p.edit(p.value() + n * (i == 12 ? .01 : i == 7 ? .1 : .5));
}

void selectTap(int i) { listen.edit(listen.index() == i ? 0 : i); }
void shortcut(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field)
            entry.start(0);
        else if (grab) {
            grab = 0;
            marked = false;
        } else
            listen.reset();
    } else if (p.key("Tab"))
        tab(p.shift());
    else if (entry.field) {
        const int i = entry.field;
        if (p.key("Enter"))
            finish();
        else if (p.key("Up") || p.key("Down")) {
            finish();
            adjust(i, p.key("Up") ? 1 : -1, p.shift());
            entry.start(i);
        } else
            entry.type(p, i <= 3 || i == 8 || i == 9, i == 5 || i == 6 || i >= 13);
    } else if (p.key("p"))
        freeze();
    else if (p.key("d"))
        selectTap(3);
    else if (p.key("e"))
        selectTap(2);
    else if (p.key("k"))
        selectTap(1);
    else if (p.key("Delete") || p.key("Backspace"))
        remove(example);
    else if (p.key("r"))
        example = 1;
    else if (p.key("w"))
        example = 0;
    else if (p.key("t") || p.key("-") || p.digit() >= 0) {
        entry.start(1);
        entry.type(p, true, false);
    }
}
void press(const Pointer& p) {
    finish();
    grab = 0;
    shifted = false;
    typing = false;
    px = x;
    py = y;
    if (over(196, 13, 338, 36))
        mode.edit(floor((x - 196) / 84.5));
    else if (over(551, 13, 162, 36))
        key.edit(floor((x - 551) / 81.0));
    else if (over(731, 13, 301, 36))
        listen.edit(floor((x - 731) / 75.25));
    else if (over(452, 72, 169, 30)) {
        span = x < 508 ? 2 : x < 564 ? 4 : 8;
        marked = false;
    } else if (over(629, 72, 90, 30))
        freeze();
    else if (over(762, 72, 173, 30)) {
        example = x < 848 ? 0 : 1;
        marked = false;
    } else if (over(942, 72, 72, 30))
        remove(example);
    else if (over(64, 110, 654, 134)) {
        if (!paused) capture();
        if (p.alt()) example = 1;
        blending = p.ctrl();
        grab = 15;
        anchor = roundToInt(ageAt(x));
        mark(anchor);
        marked = false;
    } else if (over(762, 108, 252, 100)) {
        grab = 16;
        brush = binAt(x);
        drawBands(brush, barDb(y));
    } else if (over(58, 248, 665, 148)) {
        const double lo = yAt(threshold - gap), hi = yAt(threshold);
        grab = mode.index() != 1 && (p.alt() || (abs(y - lo) < 7 && abs(y - lo) < abs(y - hi)))
                   ? 18
                   : 17;
        if (p.doubleClick()) {
            control(grab - 16).reset();
            grab = 0;
        } else if (!p.shift()) {
            if (grab == 17)
                threshold.edit(levelAt(y));
            else
                gap.edit(threshold - levelAt(y));
        }
    } else if (over(757, 308, 263, 90)) {
        grab = closest() + 6;
        if (p.doubleClick() || p.ctrl()) {
            control(grab - 6).reset();
            grab = 0;
        } else if (!p.shift())
            control(grab - 6).edit(hzAt(x));
    } else if (over(134, 565, 355, 34))
        preview.edit(floor((x - 134) / 71.0));
    else {
        grab = under();
        if (!grab) return;
        if (p.doubleClick() || p.ctrl()) {
            control(grab).reset();
            grab = 0;
        } else {
            typing = grab >= 13 || (grab == 12 ? y < 278 && x >= 915 : abs(y - 507) < 17);
            if (grab == 12 && y >= 278 && !p.shift()) focus.edit((x - 766) / 244.0);
        }
    }
}
void pointer(const Pointer& p) {
    const auto a = p.action();
    if (a == PointerAction::Blur) {
        inside = false;
        grab = 0;
        entry.start(0);
        return;
    }
    if (a == PointerAction::Key) {
        shortcut(p);
        return;
    }
    x = p.x();
    y = p.y();
    inside = a != PointerAction::Leave;
    if (a == PointerAction::Wheel && !entry.field) {
        const int i = under();
        if (i)
            adjust(i, p.wheel(), p.shift());
        else if (over(757, 308, 263, 90))
            adjust(closest(), p.wheel(), p.shift());
        else if (over(64, 110, 654, 134)) {
            span = p.wheel() > 0 ? max(2, idiv(span, 2)) : min(8, span * 2);
            marked = false;
        } else if (over(58, 248, 665, 148))
            adjust(p.alt() && mode.index() != 1 ? 2 : 1, p.wheel(), p.shift());
        else if (over(762, 108, 252, 100)) {
            const auto& bar = profile(example, binAt(x));
            bar.edit(bar.value() + p.wheel() * (p.shift() ? .1 : 1.0));
        }
    }
    if (a == PointerAction::Press) press(p);
    if (a == PointerAction::Drag && grab) {
        if (hypot(x - px, y - py) > 2.0) shifted = true;
        const double speed = p.shift() ? .1 : 1.0;
        if (grab == 15)
            mark(roundToInt(ageAt(x)));
        else if (grab == 16)
            drawBands(binAt(x), barDb(y));
        else if (grab == 17)
            threshold.edit(threshold - p.dy() * speed / 1.4375);
        else if (grab == 18)
            gap.edit(gap + p.dy() * speed / 1.4375);
        else if (grab == 19 || grab == 20) {
            const auto& f = control(grab - 6);
            f.edit(hzAt(freqX(f) + speed * p.dx()));
        } else if (!typing || shifted) {
            const auto& c = control(grab);
            c.editNormalized(c.normalized() +
                             speed * (p.dx() - p.dy()) / (grab == 12 ? 244.0 : 210.0));
        }
    }
    if (a == PointerAction::Release) {
        if (grab == 15)
            learn();
        else if (grab && typing && !shifted)
            entry.start(grab);
        grab = 0;
    }
}

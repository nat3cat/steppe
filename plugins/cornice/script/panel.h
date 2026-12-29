// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

static constexpr int snow = 0xE8F6FF, ice = 0x8EE7FF, sun = 0xFFC38B, coral = 0xFF8776;
static constexpr int air = 0x96ACC4, shale = 0x425C79, violet = 0xBCB4FF;
static constexpr int columns = 200;
static constexpr double left = 50.0, lip = 324.0, foot = 293.0, historyX = 337.0, right = 735.0;
int hovered = 0, focused = 0, held = 0, probe = -1;
bool drawing = false, ruler = false, inspecting = false;
Array<double, columns> capturedIn, capturedOut;
Entry entry;

void editor(Editor& e) {
    e.size(760, 430);
    e.keyInput();
}

const Param& control(int field) const {
    if (field == 1) return drive;
    if (field == 2) return ceiling;
    return shoulder;
}
int accent(int field) const { return field == 1 ? sun : (field == 2 ? ice : violet); }
double origin(int field) const { return 32.0 + 244.0 * (field - 1); }
double highDb() const { return max(6.0, 6.0 * ceil(drive.value() / 6.0)); }
double level(double db) const { return 143.0 - (db > 0.0 ? 37.5 * db / highDb() : 5.0 * db); }
double amplitude(double gain) const { return clamp(level(gainToDb(gain)), 102.0, foot); }
double moment(int i) const { return historyX + 2.0 * i; }

// Keep the whole knee available when Drive takes it past the input scale.
double floorDb() const {
    const double top = ceiling.value() - drive.value();
    return clamp(-30.0, top - 32.0, top - 18.0);
}
double position(double db) const { return left + (lip - left) * (db - floorDb()) / 42.0; }
double hinge() const { return position(ceiling.value() - drive.value() - shoulder.value()); }
double jointY() const { return level(ceiling.value() - shoulder.value()); }
double inAt(int i) const {
    return inspecting ? capturedIn[i] : before[(newest.get() - columns + 1 + i) & 255];
}
double outAt(int i) const {
    return inspecting ? capturedOut[i] : after[(newest.get() - columns + 1 + i) & 255];
}

void mark(Canvas& g) {
    g.fillStyle(snow);
    g.beginPath();
    g.moveTo(24, 52);
    g.lineTo(42, 26);
    g.bezierCurveTo(51, 26, 60, 24, 66, 20);
    g.bezierCurveTo(64, 27, 57, 31, 49, 33);
    g.lineTo(58, 46);
    g.lineTo(43, 37);
    g.closePath();
    g.fill();
    g.fillStyle(ice);
    g.beginPath();
    g.moveTo(30, 55);
    g.lineTo(44, 41);
    g.quadraticCurveTo(56, 51, 66, 51);
    g.quadraticCurveTo(59, 54, 44, 48);
    g.closePath();
    g.fill();
}
void reading(Canvas& g, const char* title, double centre, int color, double value, bool amount) {
    g.fillStyle(color);
    g.fillCircle(centre - 46, 24, 2.5);
    caption(g, title, centre - 38, 24, 10, air, TextAlign::Left);
    if (abs(value) < .05) value = 0.0;
    const char* text = value <= -120.0 ? "--" : format("%.1f", value);
    if (!amount && value > 0.0) text = format("+%.1f", value);
    if (value > 120.0) text = ">120";
    digits(g, text, centre + 19, 48, 21, amount && value == 0.0 ? air : color, TextAlign::Right);
    caption(g, "dB", centre + 26, 51, 10, air, TextAlign::Left);
}
void header(Canvas& g) {
    mark(g);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(29);
    g.fillStyle(snow);
    g.fillText("Cornice", 77, 29);
    caption(g, "SOFT CLIPPER", 79, 53, 10, air, TextAlign::Left);
    double in = 0.0, out = 0.0;
    for (int i = 0; i < columns; ++i) {
        if (probe >= 0 && probe != i) continue;
        in = max(in, inAt(i));
        out = max(out, outAt(i));
    }
    reading(g, "IN + DRIVE", 292, sun, gainToDb(in), false);
    reading(g, "OUTPUT", 474, ice, gainToDb(out), false);
    reading(g, "REMOVED", 656, coral, max(0.0, gainToDb(in) - gainToDb(out)), true);
    line(g, 24, 73.5, 736, 73.5, 1, 0x23364D);
}

void grid(Canvas& g) {
    for (int tick = -30; tick <= 6; tick += 6) {
        const double db = tick > 0 ? highDb() : tick;
        const double y = level(db);
        digits(g, db > 0 ? format("+%d", db) : format("%d", db), 38, y, 10, air, TextAlign::Right);
        line(g, left, y, right, y, 1, db == 0 ? 0x38516A : 0x21344A);
    }
    for (int db = -54; db <= 24; db += 6) {
        const double x = position(db);
        if (x < left + 4.0 || x > lip - 3.0) continue;
        line(g, x, 85, x, foot, 1, 0x1B3045);
        digits(g, db > 0 ? format("+%d", db) : format("%d", db), x, 308, 10, air,
               TextAlign::Center);
    }
    for (int i = 0; i < columns; i += 40) line(g, moment(i), 85, moment(i), foot, 1, 0x1B3045);
    line(g, left, foot, right, foot, 1, 0x37526B);
    caption(g, "TRANSFER", left + 4, 92, 10, air, TextAlign::Left);
    caption(g, "RECENT PEAKS", historyX + 4, 92, 10, air, TextAlign::Left);
    digits(g, "-0.5 s", historyX, 308, 10, air, TextAlign::Left);
    digits(g, "now", right, 308, 10, air, TextAlign::Right);
}

void section(Canvas& g, const Petal& curve, int layer) {
    const double depth = layer * 7.0;
    const double end = lip - 1.5 * depth;
    g.beginPath();
    g.moveTo(left, foot + depth);
    for (int i = 0; i <= 160; ++i) {
        const double u = i / 160.0;
        const double x = left + (lip - left) * u - 1.5 * depth * u * u * u * u;
        const double input = floorDb() + 42.0 * u;
        const double y = level(gainToDb(curve.project(dbToGain(input + drive.value()))));
        g.lineTo(x, y + depth * (0.68 + 0.32 * i / 160.0));
    }
    const double y =
        level(gainToDb(curve.project(dbToGain(floorDb() + 42.0 + drive.value())))) + depth;
    const double turn = level(ceiling.value()) + 37.0 + 0.4 * depth;
    g.bezierCurveTo(end + 1, y + 10, end - 36, turn - 16, end - 42, turn);
    g.bezierCurveTo(end - 49, turn + 17, end - 25, foot - 20, end - 25, foot + 16);
    g.lineTo(left, foot + 12);
    g.closePath();
}

void transfer(Canvas& g) {
    Petal curve;
    curve.cap = ceiling.gain();
    curve.joint = curve.cap * dbToGain(-shoulder.value());
    const double capY = level(ceiling.value());
    g.save();
    g.clip(left, 85, lip - left + 1, foot - 85);
    g.linearGradient(0, capY, 0, foot, 0x376689, 0x14283F);
    section(g, curve, 0);
    g.fill();
    for (int i = 1; i <= 5; ++i) {
        section(g, curve, i);
        g.setStroke(i == 1 ? 0x5A96B3 : 0x386685, 0.8);
        g.stroke();
    }
    g.save();
    g.globalAlpha(0.18);
    g.linearGradient(0, 85, 0, capY, coral, 0x785844);
    g.beginPath();
    g.moveTo(hinge(), jointY());
    g.lineTo(position(-drive.value()), level(0.0));
    g.lineTo(lip, level(floorDb() + 42.0 + drive.value()));
    g.lineTo(lip, capY);
    g.lineTo(position(ceiling.value() - drive.value()), capY);
    g.closePath();
    g.fill();
    g.restore();
    // The dotted continuation is where unshaped peaks would land.
    for (int i = 0; i < 42; ++i) {
        const double x = hinge() + i * 5.5;
        const double y = level(ceiling.value() - shoulder.value() + i * 5.5 * 42.0 / (lip - left));
        if (x < lip && y > 85.0) {
            g.fillStyle(sun);
            g.fillCircle(x, y, 1.0);
        }
    }
    g.beginPath();
    for (int i = 0; i <= 200; ++i) {
        const double u = i / 200.0;
        const double x = left + u * (lip - left);
        const double input = floorDb() + 42.0 * u;
        const double y = level(gainToDb(curve.project(dbToGain(input + drive.value()))));
        if (i == 0)
            g.moveTo(x, y);
        else
            g.lineTo(x, y);
    }
    g.setStroke(hovered == 1 || held == 1 ? sun : snow, 2.6);
    g.stroke();
    g.restore();
    // Map peak pairs onto the nominal curve. On a loud passage the
    // actual response can move inside the bend for several columns.
    for (int i = 0; i < columns; ++i) {
        if (probe >= 0 && probe != i) continue;
        if (inAt(i) <= 0.0) continue;
        const double u = position(gainToDb(inAt(i)) - drive.value());
        const double v = level(gainToDb(outAt(i)));
        if (u < left || u > lip || v >= foot || v < 86.0) continue;
        const bool latest = probe >= 0 || i + 1 == columns;
        g.fillStyle(latest ? sun : ice);
        g.globalAlpha(latest ? 1.0 : 0.08 + 0.5 * i / columns);
        g.fillCircle(u, v, latest ? 3.0 : 1.4);
    }
    g.globalAlpha(1.0);
    const double x = hinge(), y = jointY();
    g.fillStyle(0x0E1B2B);
    g.fillCircle(x, y, 6.0);
    g.setStroke(violet, 2.0);
    g.strokeCircle(x, y, hovered == 3 || held == 3 ? 7.0 : 5.5);
    g.fillStyle(violet);
    g.fillCircle(x, y, 2.0);
}

void history(Canvas& g) {
    Array<double, columns> a, b;
    double seen = 0.0;
    for (int i = 0; i < columns; ++i) {
        a[i] = amplitude(inAt(i));
        b[i] = amplitude(outAt(i));
        seen = max(seen, inAt(i));
    }
    g.save();
    g.clip(historyX - 1, 85, right - historyX + 2, foot - 85);
    g.linearGradient(0, level(ceiling.value()), 0, foot, 0x387D99, 0x142B43);
    g.beginPath();
    g.moveTo(historyX, foot);
    for (int i = 0; i < columns; ++i) g.lineTo(moment(i), b[i]);
    g.lineTo(right, foot);
    g.closePath();
    g.fill();
    g.linearGradient(0, 85, 0, level(ceiling.value()) + 30, 0xFFC49B, 0xAD4C54);
    g.beginPath();
    g.moveTo(historyX, b[0]);
    for (int i = 0; i < columns; ++i) g.lineTo(moment(i), min(a[i], b[i]));
    for (int i = columns - 1; i >= 0; --i) g.lineTo(moment(i), b[i]);
    g.closePath();
    g.fill();
    for (int k = 0; k < 2; ++k) {
        g.beginPath();
        g.moveTo(historyX, k == 0 ? a[0] : b[0]);
        for (int i = 1; i < columns; ++i) g.lineTo(moment(i), k == 0 ? a[i] : b[i]);
        g.setStroke(k == 0 ? sun : ice, k == 0 ? 1.3 : 1.65);
        g.stroke();
    }
    g.restore();
    if (seen == 0.0) {
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.serifItalicFont(16);
        g.fillStyle(air);
        g.fillText("Waiting for audio", 537, 248);
    }
    if (probe >= 0) {
        const double x = moment(probe);
        line(g, x, 102, x, foot, 1, 0xB2C9D9);
        g.fillStyle(sun);
        g.fillCircle(x, a[probe], 3);
        g.fillStyle(ice);
        g.fillCircle(x, b[probe], 3);
        digits(g, format("-%.0f ms", 2.5 * (columns - 1 - probe)), 537, 308, 11, snow,
               TextAlign::Center);
    }
}

void horizon(Canvas& g) {
    const double y = level(ceiling.value());
    const int color = hovered == 2 || held == 2 ? snow : ice;
    for (double x = lip; x < right - 3; x += 7.0) line(g, x, y, x + 3, y, 1.1, color);
    g.fillStyle(0x0B1626);
    g.fillCircle(lip, y, 5.5);
    g.setStroke(color, 1.8);
    g.strokeCircle(lip, y, 5.5);
    line(g, lip - 2.5, y, lip + 2.5, y, 1.5, color);
}

void strip(Canvas& g, int field) {
    const auto& p = control(field);
    const double x = origin(field);
    const int color = accent(field);
    const bool active = focused == field || held == field || hovered == field;
    if (active) {
        g.fillStyle(0x14263A);
        g.fillRoundRect(x - 12, 340, 232, 74, 9);
    }
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(active ? color : snow);
    g.boldFont(14);
    g.fillText(p.name(), x, 362);
    if (entry.field == field) {
        entry.draw(g, x + 151, 362, entry.length > 5 ? 14 : 19, color);
    } else {
        const char* value =
            field == 1 && p.value() > 0.0 ? format("+%.2f", p.value()) : format("%.2f", p.value());
        digits(g, value, x + 184, 361, 22, color, TextAlign::Right);
        caption(g, "dB", x + 190, 365, 10, air, TextAlign::Left);
    }
    const double rail = 391.0;
    const double at = x + 208.0 * p.normalized();
    const double zero = field == 1 ? x + 208.0 * (12.0 / 42.0) : x;
    g.fillStyle(0x344B65);
    g.fillRoundRect(x, rail - 1.5, 208, 3, 1.5);
    g.fillStyle(color);
    g.fillRoundRect(min(zero, at), rail - 1.5, abs(zero - at), 3, 1.5);
    const int ticks = field == 1 ? 14 : 12;
    for (int i = 0; i <= ticks; ++i) {
        const double tick = x + i * 208.0 / ticks;
        const bool longTick = (i & 1) == 0;
        line(g, tick, rail + 7, tick, rail + (longTick ? 12 : 10), 1, longTick ? shale : 0x2B425A);
    }
    g.fillStyle(0x08131F);
    g.fillCircle(at, rail, 7.5);
    g.fillStyle(color);
    g.fillCircle(at, rail, active ? 6.5 : 5.5);
    g.fillStyle(0x12233A);
    g.fillCircle(at, rail, 2.0);
}

void draw(Canvas& g) {
    g.linearGradient(0, 0, 0, 430, 0x101D2F, 0x09101E);
    g.fillRect(0, 0, 760, 430);
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    header(g);
    grid(g);
    transfer(g);
    history(g);
    horizon(g);
    line(g, 24, 326.5, 736, 326.5, 1, 0x263A51);
    for (int i = 1; i <= 3; ++i) strip(g, i);
}

#include "gesture.h"

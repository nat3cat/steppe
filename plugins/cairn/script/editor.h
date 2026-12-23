// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Stage stage;
int page = 0;
int section = 1;
int activeArt = 38;
int overArt = -1;
int heldArt = -1;
int heldKey = -1;
int hover = -1;
int dragging = -1;
int editing = -1;
int pending = -1;
double norm = 0.0;
double velocity = 0.0;
bool badges = false;

// The same control numbers are used by the face and pointer. All
// three pages keep the main knob, the player and the microphones.
static constexpr int kMain = 0;
static constexpr int kPlayer = 1;
static constexpr int kDetail = 11;
static constexpr int kPan = 20;
static constexpr int kSend = 30;
static constexpr int kFader = 40;
static constexpr int kListen = 50;
static constexpr int kOutput = 70;
static constexpr int kPage = 100;
static constexpr int kPrevious = 103;
static constexpr int kNext = 104;
static constexpr int kKeys = 105;
static constexpr int kRestore = 106;
static constexpr int kPad = 128;
static constexpr int kEdit = 200;

Array<int, 48> pads = {36, 35, -1, -1, -1, -1, 38, 19, 25, 27, 37, -1, 40, 20, 28, 29,
                       37, -1, 50, 47, 45, 41, -1, -1, 42, 26, 46, 44, 54, 24, 51, 53,
                       59, 30, 31, 21, 49, 57, 32, 55, 34, 22, 52, 33, 23, 56, -1, -1};
Array<int, 8> stripNumber = {0, 1, 1, 2, 3, 4, 5, 6};
Array<double, 10> wheelX = {74, 166, 258, 350, 465, 557, 669, 761, 853, 959};
Array<int, 27> labels = {35, 36, 38, 19, 40, 20, 41, 45, 47, 50, 37, 56, 42, 54,
                         46, 51, 53, 59, 30, 31, 49, 57, 32, 52, 33, 55, 34};

void editor(Editor& e) {
    e.size(1024, 680);
    e.keyInput();
}

int pad(int i) const { return pads[section * 6 + i]; }

int sectionOf(int art) const {
    if (art == 37 && section == 2) return 2;
    for (int i = 0; i < 48; ++i) {
        if (pads[i] == art) return i / 6;
    }
    return section;
}

int rows() const { return pad(2) < 0 ? 1 : (pad(4) < 0 ? 2 : 3); }

double padHeight() const { return 114.0 / rows() - 6.0; }

const Param& control(int id) const {
    if (id >= kFader) return channelLevel(id - kFader);
    if (id >= kSend) return channelSend(id - kSend);
    if (id >= kPan) return channelPan(id - kPan);
    if (id < kDetail) {
        if (id == 1) return dynamics;
        if (id == 2) return variation;
        if (id == 3) return stick;
        if (id == 4) return pedal;
        if (id == 5) return overheads;
        if (id == 6) return width;
        if (id == 7) return roomLevel;
        if (id == 8) return roomDecay;
        if (id == 9) return roomAir;
        if (id == 10) return glue;
        return output;
    }
    const int part = id - kDetail;
    const int strip = stripNumber[section];
    if (section == 0) {
        if (part == 0) return kickTune;
        if (part == 1) return kickRing;
        if (part == 2) return beater;
    }
    if (section == 1 || section == 2) {
        if (part == 0) return snareTune;
        if (part == 1) return snareRing;
        if (part == 2) return wires;
        if (part == 3) return wireTension;
        if (part == 4) return rim;
        return sympathy;
    }
    if (section == 3) {
        if (part == 0) return tomTune;
        if (part == 1) return tomRing;
        if (part == 2) return tomPosition;
    }
    if (section == 4) {
        if (part == 0) return hatTune;
        if (part == 1) return hatRing;
        if (part == 2) return sheen;
    }
    if (section >= 5) {
        if (part == 0) return bronzeTune;
        if (part == 1) return wash;
        if (part == 2) return motion;
        if (part == 3) return sheen;
        if (part == 4) return channelLevel(strip);
    }
    if (part == 3) return channelLevel(strip);
    if (part == 4) return channelPan(strip);
    return channelSend(strip);
}

void header(Canvas& g) {
    stones(g, 42, 39, 1.0, kFlame);
    textAt(g, "Cairn", 73, 36, kPaper, 39, 3);
    textAt(g, "ACOUSTIC DRUMS", 192, 40, kDust, 11, 1);
    const Array<const char*, 3> views = {"Kit", "Mixer", "Note map"};
    g.fillStyle(kInk);
    g.fillRoundRect(350, 17, 282, 41, 9);
    for (int i = 0; i < 3; ++i) {
        const double x = 354 + i * 92;
        if (page == i || hover == kPage + i) {
            g.fillStyle(page == i ? kPaper : kRim);
            g.fillRoundRect(x, 21, 90, 33, 6);
        }
        textAt(g, views[i], x + 45, 37.5, page == i ? kInk : kDust, 12.5, 1, 1);
    }
    const Array<double, 2> peaks = {mainLeft.value(), mainRight.value()};
    for (int c = 0; c < 2; ++c) {
        const double y = 28 + c * 10;
        const double w = clamp(1.0 + peaks[c] / 60.0, 0.0, 1.0) * 168.0;
        g.fillStyle(kInk);
        g.fillRoundRect(686, y, 168, 6, 2);
        g.linearGradient(686, y, 854, y, kMint, kGold);
        if (w > 0.0) g.fillRoundRect(686, y, w, 6, 2);
        if (peaks[c] > -0.4) {
            g.fillStyle(kFlame);
            g.fillRect(850, y, 4, 6);
        }
    }
    for (int i = 0; i < 6; ++i) {
        textAt(g, format("%d", 12 * (i - 5)), 687.0 + 33.39 * i, 18, kDust, 9.2, 2, 1);
    }
    textAt(g, "GR", 686, 54.2, kDust, 9.6, 1);
    g.fillStyle(kInk);
    g.fillRoundRect(707, 52, 147, 4, 1.5);
    g.fillStyle(kFlame);
    if (reduction < -0.06) g.fillRect(854 + 4.08 * reduction, 52, -4.08 * reduction, 4);
    textAt(g, "Output", 936, 25, kPaper, 12, 1, 2);
    textAt(g, output.text(), 936, 45.5, kGold, 11.6, 2, 2);
    knob(g, 973.5, 37, 21.5, output.normalized(), 0.0, kGold, hover == kMain || dragging == kMain);
}

void bottom(Canvas& g) {
    ledge(g, 20, 532, 984, 130, 9, 0x233638, 0x19292B);
    const Array<const char*, 4> headings = {"PLAYER", "MICROPHONES", "ROOM", "BUS"};
    const Array<double, 4> starts = {39, 429, 634, 925};
    const Array<double, 4> ends = {379, 586, 876, 985};
    const Array<int, 4> colours = {kFlame, kMint, kGold, kFlame};
    for (int i = 0; i < 4; ++i) {
        textAt(g, headings[i], starts[i], 551, colours[i], 10.1, 1);
        g.setStroke(kRim, 1.0);
        g.strokeLine(starts[i] + g.measureText(headings[i]) + 10, 551, ends[i], 551);
        if (i > 0) g.strokeLine(starts[i] - 24, 550, starts[i] - 24, 645);
    }
    const Array<const char*, 10> names = {"Dynamics", "Variation", "Stick", "Pedal", "Overheads",
                                          "Width",    "Level",     "Decay", "Air",   "Glue"};
    for (int i = 0; i < 10; ++i) {
        const int id = kPlayer + i;
        const auto& p = control(id);
        const double x = wheelX[i];
        const int colour = colours[i < 4 ? 0 : (i < 6 ? 1 : (i < 9 ? 2 : 3))];
        const bool over = hover == id || dragging == id;
        knob(g, x, 592, 18.5, p.normalized(), i == 5 ? 0.5 : 0.0, colour, over);
        textAt(g, names[i], x, 626.4, kPaper, 11.8, 1, 1);
        textAt(g, p.text(), x, 644.5, over ? kPaper : colour, 11.6, 2, 1);
    }
}

void number(Canvas& g, int art, double u, double v, bool lit) {
    const int key = mapping(art).index();
    const bool taken = key >= 0 && articulation(key) != art;
    g.fillStyle(lit ? kFlame : kInk);
    g.fillRoundRect(u - 14.5, v - 9.5, 29, 19, 5.2);
    textAt(g, key < 0 ? "–" : (taken ? "!" : format("%d", key)), u, v, lit ? kInk : kPaper, 11.5, 2,
           1);
}

// A label stays where its technique is played. The whole rectangle
// belongs to that technique, even if a corner crosses onto the bell.
double labelX(int art) const {
    const double x = stage.x[bodyOf(art)];
    if (art == 35 || art == 36) return x + (art == 35 ? -17 : 17);
    if (art == 46) return x - 42;
    if (art == 31) return x + 51;
    return x;
}

double labelY(int art) const {
    const double y = stage.y[bodyOf(art)];
    if (art == 35 || art == 36) return y + 27;
    if (art == 19) return y - 57;
    if (art == 20) return y + 48;
    if (art == 37) return y + 25;
    if (art == 42 || art == 51 || art == 59) return y + 27;
    if (art == 46) return y - 32;
    if (art == 31) return y + 24;
    return y;
}

void stageView(Canvas& g) {
    g.save();
    g.translate(20, 78);
    g.clip(0, 0, 668, 391);
    stage.cloth(g);
    stage.stands(g);
    stage.pedal(g, 114, 244, 0.23, 0.95);
    for (int z = 0; z < 19; ++z) {
        const int i = stage.order[z];
        const bool lit = bodyOf(activeArt) == i;
        const bool hot = overArt > 0 && bodyOf(overArt) == i;
        const double energy = impact[i];
        stage.paint(g, i, energy, lit, hot);
    }
    if (badges) {
        for (int art : labels) {
            number(g, art, labelX(art), labelY(art), activeArt == art || overArt == art);
        }
    }
    g.restore();
    g.setStroke(0x53655F, 1.11);
    g.strokeRoundRect(20, 78, 668, 391, 6);
    const int art = overArt > 0 ? overArt : activeArt;
    const auto& entry = mapping(art);
    number(g, art, 37, 494, true);
    textAt(g, entry.name(), 63, 494, kPaper, 13, 1);
    if (overArt > 0) {
        const bool disabled = entry.index() < 0;
        const bool conflict = articulation(entry.index()) != art;
        if (disabled || conflict)
            textAt(g, disabled ? "No key assigned" : "Key already taken", 584, 494, kFlame, 12, 1,
                   2);
        else {
            textAt(g, "Velocity", 418, 494, kDust, 11.4, 1, 2);
            g.fillStyle(kInk);
            g.fillRoundRect(430, 491, 110, 6, 3);
            g.fillStyle(kFlame);
            g.fillRoundRect(430, 491, 110 * velocity, 6, 3);
            textAt(g, format("%d", roundToInt(127 * velocity)), 580, 494, kPaper, 12, 2, 2);
        }
    } else
        textAt(g, "Play lower for a harder hit   ·   Shift for a variation   ·   Alt to choke", 585,
               494, kDust, 11.2, 0, 2);
    button(g, 607, 480, 80, 28, badges, hover == kKeys, kMint);
    textAt(g, "Key labels", 647, 494, badges ? kInk : kPaper, 11, 1, 1);
}

void articulationPad(Canvas& g, int i) {
    const int art = pad(i);
    const Array<const char*, 41> names = {"Rimshot",
                                          "Rimshot",
                                          "Choke",
                                          "Choke",
                                          "Choke",
                                          "Foot splash",
                                          "Ghost",
                                          "Pedal",
                                          "Wires off",
                                          "Ghost",
                                          "Wires off",
                                          "Dark bell",
                                          "Dark edge",
                                          "Crash 3",
                                          "China 2",
                                          "Accent bell",
                                          "Round",
                                          "Hard",
                                          "Cross-stick",
                                          "Centre",
                                          "",
                                          "Centre",
                                          "Floor",
                                          "Closed",
                                          "",
                                          "Chick",
                                          "Low",
                                          "Open",
                                          "Mid",
                                          "",
                                          "Crash 1",
                                          "High",
                                          "Bright",
                                          "China 1",
                                          "Bright bell",
                                          "Tip",
                                          "Splash",
                                          "Cowbell",
                                          "Crash 2",
                                          "",
                                          "Dark"};
    const int key = mapping(art).index();
    const bool usable = key >= 0 && articulation(key) == art;
    const bool active = art == activeArt || art == heldArt;
    const bool hot = overArt == art;
    const double x = 724 + (i % 2) * 133;
    const double h = padHeight();
    const double y = 157.0 + (i / 2) * (h + 6.0);
    const double w = i == 4 && pad(5) < 0 ? 260.0 : 127.0;
    const int accent = usable ? kFlame : 0xA67A65;
    const int ink = active ? kInk : (usable ? kPaper : kDust);
    button(g, x, y, w, h, active, hot, accent);
    if (section == 0) {
        g.save();
        g.translate(x + w * 0.5, y + 43.0);
        g.rotate(i == 0 ? 0.36 : -0.34);
        g.setStroke(active ? 0x443226 : 0xB5BEAB, 3.8);
        g.strokeLine(0, -8, 0, 22);
        if (i == 0) {
            g.fillStyle(0x342F2B);
            g.fillRoundRect(-12, -23, 24, 22, 5);
            g.fillStyle(0xA78254);
            g.fillRoundRect(-10, -22, 7, 20, 3);
        } else {
            g.radialGradient(0, -21, 2, 22, kPaper, 0x968567);
            g.fillCircle(0, -13, 13);
        }
        g.restore();
    }
    const double v = section == 0 ? y + h - 20 : y + 0.5 * h;
    g.fillStyle(active ? 0xE28E61 : 0x132326);
    g.fillRoundRect(x + 8.0, v - 9, 29, 18, 3);
    textAt(g, usable ? format("%d", key) : (key < 0 ? "–" : "!"), x + 22.5, v,
           active ? kInk : kGold, 11.2, 2, 1);
    textAt(g, names[art - 19], x + 45, v, ink, 11.7, 1);
}

void detail(Canvas& g) {
    const Array<const char*, 8> titles = {"Kick",   "Snare 1", "Snare 2", "Toms",
                                          "Hi-hat", "Rides",   "Crashes", "Colour"};
    const Array<const char*, 8> specs = {
        "18 × 18 in   ·   Two beaters",        "14 × 5 in   ·   Wire strainer",
        "14 × 6 in   ·   Wire strainer",       "Four voices   ·   Rack to floor",
        "14 in pair   ·   Continuous pedal",   "20 in pair   ·   Bell, bow and edge",
        "Three sizes   ·   Splash and accent", "Two chinas   ·   Cowbell"};
    ledge(g, 706, 78, 298, 438, 9.0, 0x283C3C, 0x192A2C);
    textAt(g, titles[section], 724, 108.5, kPaper, 27.5, 3);
    textAt(g, specs[section], 724, 135, kDust, 12.2);
    for (int i = 0; i < 2; ++i) {
        const double x = 934 + i * 36;
        const double signX = i == 0 ? -1.0 : 1.0;
        button(g, x - 14.0, 95, 28, 28, false, hover == kPrevious + i, kFlame);
        g.setStroke(kPaper, 1.6);
        g.beginPath();
        g.moveTo(x - signX * 2.5, 104);
        g.lineTo(x + signX * 2.5, 109);
        g.lineTo(x - signX * 2.5, 114);
        g.stroke();
    }
    for (int i = 0; i < 6; ++i) {
        if (pad(i) > 0) articulationPad(g, i);
    }
    g.setStroke(kRim, 1.1);
    g.strokeLine(725, 284, 985, 284);
    const Array<const char*, 8> third = {"Beater", "Wires",  "Wires",  "Position",
                                         "Sheen",  "Motion", "Motion", "Motion"};
    const Array<const char*, 3> snareWords = {"Tension", "Rim", "Sympathy"};
    const Array<const char*, 3> strip = {"Level", "Pan", "Send"};
    const Array<const char*, 3> plates = {"Sheen", "Level", "Send"};
    const bool snare = section == 1 || section == 2;
    for (int i = 0; i < 6; ++i) {
        const double x = 766 + 89 * (i % 3);
        const double y = 326 + 103 * (i / 3);
        const auto& p = control(kDetail + i);
        const bool disabled = snare && wires <= 0.0 && (i == 3 || i == 5);
        const bool on = hover == kDetail + i || dragging == kDetail + i;
        const int accent = disabled ? kRim : (i < 3 ? kFlame : kMint);
        const bool pan = !snare && section < 5 && i == 4;
        const double origin =
            pan ? 0.5 : (i == 0 ? (section < 4 ? 0.4375 : (section == 4 ? 5.0 / 11.0 : 0.5)) : 0.0);
        knob(g, x, y, 19.5, p.normalized(), origin, accent, on);
        const char* caption = "Tune";
        if (i == 1) caption = section < 5 ? "Ring" : "Wash";
        if (i == 2) caption = third[section];
        if (i >= 3)
            caption = snare ? snareWords[i - 3] : (section >= 5 ? plates[i - 3] : strip[i - 3]);
        textAt(g, caption, x, y + 34, disabled ? kDust : kPaper, 12.1, 1, 1);
        textAt(g, p.text(), x, y + 53, on ? kPaper : (disabled ? kDust : accent), 11.9, 2, 1);
    }
}

#include "console.h"
#include "map_view.h"
#include "pointer.h"

void draw(Canvas& g) {
    g.linearGradient(0, 0, 0, 680, 0x1D3031, 0x101D20);
    g.fillRect(0, 0, 1024, 680);
    header(g);
    bottom(g);
    if (page == 0) {
        stageView(g);
        detail(g);
    } else if (page == 1)
        consoleView(g);
    else
        mapView(g);
}

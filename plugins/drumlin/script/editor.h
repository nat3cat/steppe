// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Drumlin's editor: what its controls edit, where the kit and the console are,
// and the pointer. Included inside Drumlin.

// --- The editor: the stave kit on its rug ----------------------------------------------
//
// The kit from the drummer's stool, under a warm studio lamp, on a woven
// rug: green stave shells laced with cream rope between dark wooden
// hoops, and hammered bronze on dark stands. The kick lies in the middle
// with its pedal, the three rack toms over it, the floor tom to the
// right, the two snares to the left with the hi-hat and its pedal
// between them, and the cymbals around. Every piece plays where it is
// clicked: nearer the middle of a zone is harder, and the zones are the
// articulations (a snare's centre, its ghost ring and its rim; a ride's
// bell, bow and edge; the hi-hat closed in the middle, half open, open at
// its edge, and its pedal). Shift on a snare plays it with the wires
// off, Shift on the hi-hat's pedal a foot splash; dragging that pedal
// sets how far Half Open lifts it; Alt or Ctrl on a cymbal is a hand
// that chokes its group. A click also turns the console's left side to
// the piece's group. The pieces glow and ripple as they ring.
//
// The bar above shows the name, what is under the pointer (or the last
// stroke) and the output's level. The console below has the chosen
// group's controls on the left, and Kit, Space and Bus always on the
// right. A knob turns by a vertical drag (Shift is fine), by the wheel,
// and a double click puts it back.

static constexpr double kEdW = 1200.0;
static constexpr double kEdH = 720.0;
static constexpr double kStageTop = 46.0;
static constexpr double kStageBottom = 476.0;
static constexpr double kInsLeft = 20.0;  // the group's controls
static constexpr double kInsRight = 610.0;
static constexpr double kTabTop = 486.0;
static constexpr double kTabH = 23.0;
static constexpr double kRowA = 556.0;  // the two compact rows' knobs
static constexpr double kRowB = 648.0;
static constexpr double kRowMid = 598.0;  // a single row's
static constexpr double kPillX = 790.0;   // the Space selector
static constexpr double kPillY = 545.0;
static constexpr double kPillW = 44.0;
static constexpr double kPillH = 22.0;
static constexpr double kPillStep = 47.0;
static constexpr double kKickLength = 86.0;  // the kick's shell, as seen
static constexpr double kPedalX = 266.0;     // the hi-hat's pedal
static constexpr double kPedalToe = 402.0;
static constexpr double kPedalHeel = 458.0;
static constexpr int kCtls = 61;
static constexpr int kSpaceCtl = 54;
static constexpr int kHalfOpenCtl = 25;
static constexpr int kBrass = 0xd8b56a;
static constexpr int kBrassLit = 0xffe9b0;
static constexpr int kAmber = 0xffb44a;
static constexpr int kEmerald = 0x58cf8e;
static constexpr int kCream = 0xf1e7d0;
static constexpr int kRope = 0xe9dec2;

// The pieces, in the kit's order (kKick .. kCowbell): where the head's or
// the plate's middle is, its radius across, how flat it looks from the
// stool, how it leans, and a drum's shell as seen under its head.
Array<double, 18> pieceX = {600.0, 408.0, 118.0, 842.0,  732.0, 600.0,  474.0, 262.0, 928.0,
                            822.0, 398.0, 252.0, 1082.0, 112.0, 1068.0, 530.0, 668.0, 664.0};
Array<double, 18> pieceY = {370.0, 350.0, 368.0, 334.0, 204.0, 166.0, 202.0, 266.0, 232.0,
                            112.0, 108.0, 110.0, 300.0, 132.0, 120.0, 100.0, 98.0,  264.0};
Array<double, 18> pieceR = {84.0, 54.0, 54.0, 58.0, 50.0, 46.0, 40.0, 52.0, 70.0,
                            70.0, 56.0, 62.0, 70.0, 62.0, 70.0, 30.0, 23.0, 18.0};
Array<double, 18> pieceFlat = {0.74, 0.52, 0.52, 0.52, 0.66, 0.66, 0.66, 0.46, 0.47,
                               0.45, 0.46, 0.45, 0.46, 0.45, 0.44, 0.48, 0.5,  1.0};
Array<double, 18> pieceLean = {0.0,  0.0,   0.0,   0.0,  0.0,   0.0, 0.0, -0.04, 0.05,
                               0.03, -0.05, -0.08, 0.08, -0.12, 0.1, 0.0, 0.0,   0.0};
Array<double, 18> pieceDepth = {86.0, 30.0, 36.0, 82.0, 40.0, 36.0, 32.0, 0.0, 0.0,
                                0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0, 0.0};
// The console's group of each piece: Kick, Snare, Toms, Hi-Hat, Ride,
// Crash, Perc.
Array<int, 18> pieceGroup = {0, 1, 1, 2, 2, 2, 2, 3, 4, 4, 5, 5, 5, 5, 5, 5, 6, 6};
// A cymbal's bell, as a share of its radius, and its bronze: 0 bright,
// 1 dark, 2 a china's, 3 a thick bell's.
Array<double, 18> pieceBell = {0.0,  0.0, 0.0, 0.0, 0.0,  0.0,  0.0,  0.22, 0.26,
                               0.27, 0.2, 0.2, 0.2, 0.24, 0.23, 0.26, 0.5,  0.0};
Array<int, 18> pieceBronze = {0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 2, 2, 0, 3, 0};
// Where each cymbal's stand meets the floor (0: none, or it hangs from
// the toms' mount).
Array<double, 18> standX = {0.0,   0.0,   0.0,   0.0,    0.0,  0.0,    0.0, 0.0, 958.0,
                            792.0, 342.0, 198.0, 1112.0, 50.0, 1128.0, 0.0, 0.0, 0.0};
Array<double, 18> standY = {0.0,   0.0,   0.0,   0.0,   0.0,   0.0,   0.0, 0.0, 372.0,
                            272.0, 270.0, 252.0, 424.0, 268.0, 256.0, 0.0, 0.0, 0.0};

// Default MIDI keys for the 35 remappable articulations (aKickHard..aHatTip).
Array<int, kArts> artDefault = {36, 35, 38, 25, 37, 27, 40, 28, 29, 41, 45, 47,
                                50, 42, 26, 46, 44, 24, 51, 53, 59, 30, 31, 49,
                                57, 32, 52, 33, 55, 34, 56, 21, 22, 23, 54};
// Column-major display order on the MAP tab (4 columns x 9 rows; slot 35 is RESET GM).
Array<int, kArts> mapOrder = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11,
                              12, 13, 14, 15, 16, 17, 34, 18, 19, 20, 21, 22,
                              23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33};

// The console: each group's first control and how many it has, in the
// parameters' order (0 Kick Tune .. 60 Output).
Array<int, 7> groupFirst = {0, 6, 16, 23, 30, 37, 44};
Array<int, 7> groupCount = {6, 10, 7, 7, 7, 7, 5};
// Kit, Space and Bus (49 .. 60): their knobs' places.
Array<double, 12> globalX = {664.0, 738.0, 664.0,  738.0,  986.0,  0.0,
                             826.0, 906.0, 1072.0, 1144.0, 1072.0, 1144.0};
Array<int, 12> globalRow = {0, 0, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1};

// The editor's own state.
int selGroup = 0;  // 0..6 piece groups, 7 MIDI Map
int hotCtl = -1;
int hotPill = -1;
int hotTab = -1;
int hotMap = -1;  // 0..34 map cell (slot index), 35 RESET GM button
int hotPiece = -1;
int hotArt = -1;
double hotVel = 0.0;
double hotInner = 0.0;  // the zone under the pointer, as shares of the radius
double hotOuter = 0.0;
bool hotPedal = false;
int dragging = 0;  // 1 knob, 2 piece, 3 hat pedal, 4 hand, 5 output, 6 map cell
int dragCtl = -1;
int dragMap = -1;
bool dragMoved = false;
double dragPos = 0.0;
double dragSteps = 0.0;
int heldKey = -1;
int heldPiece = -1;
int heldArt = -1;
double heldVel = 0.0;
int lastPiece = -1;  // the last stroke, for the readout
int lastArt = -1;
double lastVel = 0.0;
int hitArt = -1;  // what pieceAt() found
double hitVel = 0.0;
double hitInner = 0.0;
double hitOuter = 0.0;
bool hitPedal = false;

void editor(Editor& e) { e.size(kEdW, kEdH); }

// --- What the audio code sent -----------------------------------------------------------

double liveEnergy(int o) const { return energy[o]; }
double liveHat() const { return hatOpen.get(); }
double liveWires(int which) const { return which == 0 ? wires1.get() : wires2.get(); }
double liveOut(int channel) const { return channel == 0 ? outLeft.get() : outRight.get(); }

// How far up the hi-hat's pedal is drawn: where the last key left it
// while the hi-hat rings, and at Half Open's height at rest, so the
// setting shows on the kit.
double pedalUp() const {
    const double rest = hatHalfOpen.normalized();
    if (dragging == 3) return rest;
    const double ringing = clamp(liveEnergy(kHat) * 6.0, 0.0, 1.0);
    return lerp(rest, clamp(liveHat(), 0.0, 1.0), ringing);
}

// --- Parameters by control --------------------------------------------------------------

const Param& controlParam(int k) const {
    if (k == 0) return kickTune;
    if (k == 1) return kickDecay;
    if (k == 2) return kickBeater;
    if (k == 3) return kickLevel;
    if (k == 4) return kickPan;
    if (k == 5) return kickOutput;
    if (k == 6) return snareTune;
    if (k == 7) return snareDecay;
    if (k == 8) return snareWires;
    if (k == 9) return snareWireTension;
    if (k == 10) return snareLevel;
    if (k == 11) return snare2Tune;
    if (k == 12) return snare2Wires;
    if (k == 13) return snare2Level;
    if (k == 14) return snarePan;
    if (k == 15) return snareOutput;
    if (k == 16) return tomsTune;
    if (k == 17) return tomsSpread;
    if (k == 18) return tomsDecay;
    if (k == 19) return tomsBend;
    if (k == 20) return tomsLevel;
    if (k == 21) return tomsWidth;
    if (k == 22) return tomsOutput;
    if (k == 23) return hatTune;
    if (k == 24) return hatDecay;
    if (k == 25) return hatHalfOpen;
    if (k == 26) return hatTightness;
    if (k == 27) return hatLevel;
    if (k == 28) return hatPan;
    if (k == 29) return hatOutput;
    if (k == 30) return rideTune;
    if (k == 31) return rideDecay;
    if (k == 32) return rideBell;
    if (k == 33) return rideWash;
    if (k == 34) return rideLevel;
    if (k == 35) return ridePan;
    if (k == 36) return rideOutput;
    if (k == 37) return crashTune;
    if (k == 38) return crashDecay;
    if (k == 39) return crashBloom;
    if (k == 40) return crashLevel;
    if (k == 41) return chinaLevel;
    if (k == 42) return crashWidth;
    if (k == 43) return crashOutput;
    if (k == 44) return percTune;
    if (k == 45) return percDecay;
    if (k == 46) return percLevel;
    if (k == 47) return percPan;
    if (k == 48) return percOutput;
    if (k == 49) return humanize;
    if (k == 50) return dynamics;
    if (k == 51) return stick;
    if (k == 52) return sympathetic;
    if (k == 53) return width;
    if (k == 54) return space;
    if (k == 55) return spaceMix;
    if (k == 56) return spaceDecay;
    if (k == 57) return tone;
    if (k == 58) return punch;
    if (k == 59) return glue;
    return output;
}

// how: 1 a knob position (0..1), 2 the default, 3 a value in its unit (a
// choice's option).
void ctlOne(const Param& p, int how, double v) {
    if (how == 1)
        p.editNormalized(clamp(v, 0.0, 1.0));
    else if (how == 2)
        p.reset();
    else
        p.edit(v);
}
void ctlSet(int k, int how, double v) {
    if (k >= 0 && k < kCtls) ctlOne(controlParam(k), how, v);
}

// A control's value as hosts show it, or (named) its parameter's name.
void ctlText(Canvas& g, int k, bool named, double x, double y) const {
    if (k < 0 || k >= kCtls) return;
    const auto& p = controlParam(k);
    g.fillText(named ? p.name() : p.text(), x, y);
}

void ctlLabel(Canvas& g, int k, double x, double y) const {
    const Array<const char*, 61> names = {
        "TUNE",          "DECAY",         "BEATER",    "LEVEL",   "PAN",         "OUTPUT",
        "TUNE",          "DECAY",         "WIRES",     "TENSION", "LEVEL",       "SNARE 2 TUNE",
        "SNARE 2 WIRES", "SNARE 2 LEVEL", "PAN",       "OUTPUT",  "TUNE",        "SPREAD",
        "DECAY",         "BEND",          "LEVEL",     "WIDTH",   "OUTPUT",      "TUNE",
        "DECAY",         "HALF OPEN",     "TIGHTNESS", "LEVEL",   "PAN",         "OUTPUT",
        "TUNE",          "DECAY",         "BELL",      "WASH",    "LEVEL",       "PAN",
        "OUTPUT",        "TUNE",          "DECAY",     "BLOOM",   "LEVEL",       "CHINAS",
        "WIDTH",         "OUTPUT",        "TUNE",      "DECAY",   "LEVEL",       "PAN",
        "OUTPUT",        "HUMANIZE",      "DYNAMICS",  "STICK",   "SYMPATHETIC", "WIDTH",
        "SPACE",         "MIX",           "DECAY",     "TONE",    "PUNCH",       "GLUE",
        "OUTPUT"};
    g.fillText(names[k], x, y);
}

// The outputs and Space choose; the rest are knobs.
bool ctlChoice(int k) const {
    return k == 5 || k == 15 || k == 22 || k == 29 || k == 36 || k == 43 || k == 48 ||
           k == kSpaceCtl;
}
int ctlOptions(int k) const { return k == kSpaceCtl ? 5 : 9; }
int ctlIndex(int k) const { return roundToInt(controlParam(k).normalized() * (ctlOptions(k) - 1)); }

// The tunes, the pans, Ride Bell and Tone centre on 0.
bool ctlBipolar(int k) const {
    return k == 0 || k == 4 || k == 6 || k == 11 || k == 14 || k == 16 || k == 23 || k == 28 ||
           k == 30 || k == 32 || k == 35 || k == 37 || k == 44 || k == 47 || k == 57;
}

// As the parameters' own activeAbove and activeUnless say: no wires, no
// tension; no room, no room controls.
bool ctlActive(int k) const {
    if (k == 9) return snareWires.value() > 0.0;
    if (k == 55 || k == 56) return space.index() != 4;
    return true;
}

// Current mapped MIDI key (-1..127) for articulation a (aKickHard..aHatTip).
const Param& mapParam(int a) const {
    if (a == 0) return mapKick;
    if (a == 1) return mapKickRound;
    if (a == 2) return mapSnare;
    if (a == 3) return mapSnareGhost;
    if (a == 4) return mapSnareStick;
    if (a == 5) return mapSnareOff;
    if (a == 6) return mapSnare2;
    if (a == 7) return mapSnare2Ghost;
    if (a == 8) return mapSnare2Off;
    if (a == 9) return mapTomFloor;
    if (a == 10) return mapTomLow;
    if (a == 11) return mapTomMid;
    if (a == 12) return mapTomHigh;
    if (a == 13) return mapHatClosed;
    if (a == 14) return mapHatHalf;
    if (a == 15) return mapHatOpen;
    if (a == 16) return mapHatChick;
    if (a == 17) return mapHatSplash;
    if (a == 18) return mapRide;
    if (a == 19) return mapRideBell;
    if (a == 20) return mapRide2;
    if (a == 21) return mapRide2Bell;
    if (a == 22) return mapRide2Edge;
    if (a == 23) return mapCrash1;
    if (a == 24) return mapCrash2;
    if (a == 25) return mapCrash3;
    if (a == 26) return mapChina1;
    if (a == 27) return mapChina2;
    if (a == 28) return mapSplash;
    if (a == 29) return mapBell;
    if (a == 30) return mapCowbell;
    if (a == 31) return mapChokeRide;
    if (a == 32) return mapChokeCrash;
    if (a == 33) return mapChokeChina;
    return mapHatTip;
}

int mapKey(int a) const {
    if (a < 0 || a >= kArts) return -1;
    return clamp(roundToInt(mapParam(a).value()), -1, 127);
}

// how: 2 reset to default, 3 set integer MIDI key (-1..127).
void mapSet(int a, int how, int key) {
    if (a >= 0 && a < kArts) ctlOne(mapParam(a), how, clamp(key, -1, 127));
}

bool mapDuplicate(int a) const {
    const int k = mapKey(a);
    if (k < 0) return false;
    for (int b = 0; b < kArts; ++b)
        if (b != a && mapKey(b) == k) return true;
    return false;
}

// Draws a MIDI key as "C2 36" (or "OFF" when < 0).
void drawNoteLabel(Canvas& g, int key, double x, double y) const {
    if (key < 0) {
        g.fillText("OFF", x, y);
        return;
    }
    const int n = key % 12;
    const int oct = key / 12 - 1;
    if (n == 0) g.fillText(format("C%d %d", oct, key), x, y);
    if (n == 1) g.fillText(format("C#%d %d", oct, key), x, y);
    if (n == 2) g.fillText(format("D%d %d", oct, key), x, y);
    if (n == 3) g.fillText(format("D#%d %d", oct, key), x, y);
    if (n == 4) g.fillText(format("E%d %d", oct, key), x, y);
    if (n == 5) g.fillText(format("F%d %d", oct, key), x, y);
    if (n == 6) g.fillText(format("F#%d %d", oct, key), x, y);
    if (n == 7) g.fillText(format("G%d %d", oct, key), x, y);
    if (n == 8) g.fillText(format("G#%d %d", oct, key), x, y);
    if (n == 9) g.fillText(format("A%d %d", oct, key), x, y);
    if (n == 10) g.fillText(format("A#%d %d", oct, key), x, y);
    if (n == 11) g.fillText(format("B%d %d", oct, key), x, y);
}

void mapShortName(Canvas& g, int a, double x, double y) const {
    const Array<const char*, kArts> names = {
        "Kick",     "Kick Rnd", "Snare 1",   "S1 Ghost",  "S1 Stick",  "S1 Off",    "Snare 2",
        "S2 Ghost", "S2 Off",   "Floor Tom", "Low Tom",   "Mid Tom",   "High Tom",  "HH Closed",
        "HH Half",  "HH Open",  "HH Chick",  "HH Splash", "Ride 1",    "R1 Bell",   "Ride 2",
        "R2 Bell",  "R2 Edge",  "Crash 1",   "Crash 2",   "Crash 3",   "China 1",   "China 2",
        "Splash",   "Bell",     "Cowbell",   "Chk Ride",  "Chk Crash", "Chk China", "HH Tip"};
    g.fillText(names[a], x, y);
}

void mapFullName(Canvas& g, int a, double x, double y) const {
    const Array<const char*, kArts> names = {"Kick (Hard)",
                                             "Kick (Round)",
                                             "Snare 1",
                                             "Snare 1 Ghost",
                                             "Snare 1 Cross-Stick",
                                             "Snare 1 Wires Off",
                                             "Snare 2",
                                             "Snare 2 Ghost",
                                             "Snare 2 Wires Off",
                                             "Floor Tom",
                                             "Low Tom",
                                             "Mid Tom",
                                             "High Tom",
                                             "Hi-Hat Closed",
                                             "Hi-Hat Half Open",
                                             "Hi-Hat Open",
                                             "Hi-Hat Chick",
                                             "Hi-Hat Foot Splash",
                                             "Bright Ride",
                                             "Bright Ride Bell",
                                             "Dark Ride",
                                             "Dark Ride Bell",
                                             "Dark Ride Edge",
                                             "Crash 1",
                                             "Crash 2",
                                             "Crash 3",
                                             "China 1",
                                             "China 2",
                                             "Splash",
                                             "Accent Bell",
                                             "Cowbell",
                                             "Choke Rides",
                                             "Choke Crashes",
                                             "Choke Chinas",
                                             "Hi-Hat Tip"};
    g.fillText(names[a], x, y);
}

// On the console now: the chosen group's, and Kit, Space and Bus.
bool ctlShown(int k) const {
    if (k >= 49) return true;
    if (selGroup >= 7) return false;
    return k >= groupFirst[selGroup] && k < groupFirst[selGroup] + groupCount[selGroup];
}

// --- The console's geometry -------------------------------------------------------------

// The Snare group's ten controls stand in two compact rows of five; the
// other groups' in one row.
double ctlX(int k) const {
    if (k >= 49) return globalX[k - 49];
    const int j = k - groupFirst[selGroup];
    const double span = kInsRight - kInsLeft;
    if (selGroup == 1) return kInsLeft + span * ((j % 5) + 0.5) / 5.0;
    return kInsLeft + span * (j + 0.5) / groupCount[selGroup];
}
double ctlY(int k) const {
    if (k >= 49) return globalRow[k - 49] == 0 ? kRowA : kRowB;
    if (selGroup == 1) return k - groupFirst[1] < 5 ? kRowA : kRowB;
    return kRowMid;
}
double ctlRadius(int k) const { return k >= 49 || selGroup == 1 ? 14.0 : 21.0; }
double tabX(int j) const { return kInsLeft + (kInsRight - kInsLeft) * j / 8.0; }

// 4-column x 9-row grid for the MIDI Map tab (slots 0..34, plus 35 RESET GM).
static constexpr double kMapTop = 516.0;
static constexpr double kMapRowH = 21.8;
double mapCellW() const { return (kInsRight - kInsLeft) / 4.0; }
double mapCellX(int slot) const { return kInsLeft + (slot / 9) * mapCellW(); }
double mapCellY(int slot) const { return kMapTop + (slot % 9) * kMapRowH; }

int mapAt(double x, double y) const {
    if (selGroup != 7) return -1;
    if (x < kInsLeft || x >= kInsRight || y < kMapTop || y >= kMapTop + 9.0 * kMapRowH) return -1;
    const int col = clamp(floorToInt((x - kInsLeft) / mapCellW()), 0, 3);
    const int row = clamp(floorToInt((y - kMapTop) / kMapRowH), 0, 8);
    return col * 9 + row;
}

int ctlAt(double x, double y) const {
    for (int k = 0; k < kCtls; ++k) {
        if (!ctlShown(k) || k == kSpaceCtl) continue;
        const double dx = x - ctlX(k);
        const double dy = y - ctlY(k);
        if (ctlChoice(k)) {
            if (abs(dx) <= 38.0 && abs(dy) <= 14.0) return k;
        } else {
            const double rr = ctlRadius(k) + 7.0;
            if (dx * dx + dy * dy <= rr * rr) return k;
        }
    }
    return -1;
}

int pillAt(double x, double y) const {
    if (y < kPillY - 2.0 || y >= kPillY + kPillH + 2.0) return -1;
    for (int j = 0; j < 5; ++j) {
        const double px = kPillX + j * kPillStep;
        if (x >= px - 1.5 && x < px + kPillW + 1.5) return j;
    }
    return -1;
}

int tabAt(double x, double y) const {
    if (y < kTabTop - 2.0 || y >= kTabTop + kTabH + 3.0) return -1;
    if (x < kInsLeft || x >= kInsRight) return -1;
    return clamp(floorToInt((x - kInsLeft) * 8.0 / (kInsRight - kInsLeft)), 0, 7);
}

// --- The kit's geometry -----------------------------------------------------------------

// How far from a piece's middle a point is, in its own plane: 1 at its
// edge.
double radiusIn(int o, double x, double y) const {
    const double dx = x - pieceX[o];
    const double dy = y - pieceY[o];
    const double c = cos(pieceLean[o]), s = sin(pieceLean[o]);
    const double u = dx * c + dy * s;
    const double v = (dy * c - dx * s) / pieceFlat[o];
    return sqrt(u * u + v * v) / pieceR[o];
}

// A zone from `inner` to `outer`: the articulation, and a stroke that is
// hardest at its inner edge.
void zone(int art, double rho, double inner, double outer) {
    hitArt = art;
    hitInner = inner;
    hitOuter = outer;
    hitVel = 1.0 - 0.75 * clamp((rho - inner) / (outer - inner), 0.0, 1.0);
}

bool chokes(int o) const { return o >= kRide1 && o <= kBell; }

// A cymbal's zones.
void cymbalZone(int o, double rho, bool hand) {
    if (hand && chokes(o)) {
        zone(31 + handSet(o), 0.0, 0.0, 1.0);
        hitVel = 1.0;
        return;
    }
    if (o == kHat) {
        if (rho < 0.42)
            zone(13, rho, 0.0, 0.42);
        else if (rho < 0.74)
            zone(14, rho, 0.42, 0.74);
        else
            zone(15, rho, 0.74, 1.0);
    } else if (o == kRide1) {
        if (rho < 0.3)
            zone(19, rho, 0.0, 0.3);
        else
            zone(18, rho, 0.3, 1.0);
    } else if (o == kRide2) {
        if (rho < 0.3)
            zone(21, rho, 0.0, 0.3);
        else if (rho < 0.8)
            zone(20, rho, 0.3, 0.8);
        else
            zone(22, rho, 0.8, 1.0);
    } else if (o <= kCrash3) {
        zone(23 + o - kCrash1, rho, 0.0, 1.0);
    } else if (o <= kChina2) {
        zone(26 + o - kChina1, rho, 0.0, 1.0);
    } else {
        zone(o == kSplash ? 28 : 29, rho, 0.0, 1.0);
    }
}

// A drum's: its head by zones, or its shell (no zone, a medium stroke).
bool drumZone(int o, double x, double y, bool shifted) {
    const double rho = radiusIn(o, x, y);
    const double rx = pieceR[o];
    if (o == kKick) {
        const double ry = rx * pieceFlat[o];
        if (rho <= 1.08) {
            const bool soft = y < pieceY[o] - 0.3 * ry;
            zone(soft ? 1 : 0, rho, 0.0, 1.0);
            hitInner = soft ? -2.0 : -1.0;
            return true;
        }
        if (abs(x - pieceX[o]) <= rx * 0.95 && y < pieceY[o] &&
            y >= pieceY[o] - kKickLength - ry * 0.88) {
            zone(0, 0.4, 0.0, 1.0);
            hitInner = -3.0;
            return true;
        }
        return false;
    }
    if (rho <= 1.13) {
        if (o == kSnare1) {
            if (shifted)
                zone(5, rho, 0.0, 1.0);
            else if (rho < 0.5)
                zone(2, rho, 0.0, 0.5);
            else if (rho < 0.88)
                zone(3, rho, 0.5, 0.88);
            else
                zone(4, rho, 0.88, 1.13);
        } else if (o == kSnare2) {
            if (shifted)
                zone(8, rho, 0.0, 1.0);
            else if (rho < 0.6)
                zone(6, rho, 0.0, 0.6);
            else
                zone(7, rho, 0.6, 1.0);
        } else {
            zone(9 + o - kTomFloor, rho, 0.0, 1.0);
        }
        return true;
    }
    const double ry = rx * pieceFlat[o];
    if (abs(x - pieceX[o]) <= rx && y > pieceY[o] && y <= pieceY[o] + pieceDepth[o] + ry) {
        zone(o == kSnare1 ? (shifted ? 5 : 2)
                          : (o == kSnare2 ? (shifted ? 8 : 6) : 9 + o - kTomFloor),
             0.4, 0.0, 1.0);
        hitInner = -3.0;
        return true;
    }
    return false;
}

// The piece at a point (-1: none), the nearest first; hitArt and the
// rest say what a click there plays.
int pieceAt(double x, double y, bool shifted, bool hand) {
    hitArt = -1;
    hitVel = 0.0;
    hitInner = 0.0;
    hitOuter = 0.0;
    hitPedal = false;
    if (y < kStageTop || y >= kStageBottom) return -1;
    const Array<int, 10> cymbals = {kCrash3, kHat,    kRide1,  kChina1, kChina2,
                                    kRide2,  kCrash2, kCrash1, kSplash, kBell};
    for (int j = 0; j < 10; ++j) {
        const int o = cymbals[j];
        const double rho = radiusIn(o, x, y);
        if (rho <= 1.04) {
            cymbalZone(o, min(rho, 1.0), hand);
            return o;
        }
    }
    if (abs(x - kPedalX) <= 15.0 && y >= kPedalToe - 16.0 && y <= kPedalHeel + 6.0) {
        zone(shifted ? 17 : 16, 0.0, 0.0, 1.0);
        hitVel = 0.3 + 0.7 * clamp((kPedalHeel - y) / (kPedalHeel - kPedalToe), 0.0, 1.0);
        hitInner = -3.0;
        hitPedal = true;
        return kHat;
    }
    if (abs(x - pieceX[kCowbell]) <= 21.0 && abs(y - pieceY[kCowbell]) <= 14.0) {
        zone(30, abs(x - pieceX[kCowbell]) / 21.0, 0.0, 1.0);
        hitInner = -3.0;
        return kCowbell;
    }
    const Array<int, 7> drums = {kSnare1, kSnare2, kTomFloor, kTomLow, kTomHigh, kTomMid, kKick};
    for (int j = 0; j < 7; ++j)
        if (drumZone(drums[j], x, y, shifted)) return drums[j];
    return -1;
}

// --- The pointer --------------------------------------------------------------------------

// Which set of cymbals a hand stops: 0 the rides, 1 the crashes with the
// splash and the accent bell, 2 the chinas.
int handSet(int o) const {
    if (pieceGroup[o] == 4) return 0;
    return o == kChina1 || o == kChina2 ? 2 : 1;
}

void pointer(const Pointer& p) {
    const PointerAction act = p.action();
    const double fine = p.shift() ? 0.2 : 1.0;
    if (act == PointerAction::Leave) {
        hotCtl = -1;
        hotPill = -1;
        hotTab = -1;
        hotMap = -1;
        hotPiece = -1;
        return;
    }
    if (act == PointerAction::Move) {
        hover(p);
        return;
    }
    if (act == PointerAction::Press) {
        pressed(p);
        return;
    }
    if (act == PointerAction::Drag) {
        if (dragging == 1) {
            dragPos = clamp(dragPos - p.dy() * fine / 200.0, 0.0, 1.0);
            ctlSet(dragCtl, 1, dragPos);
        } else if (dragging == 3) {
            // The hi-hat's pedal: up opens it further.
            dragPos = clamp(dragPos - p.dy() * fine / 90.0, 0.0, 1.0);
            ctlSet(kHalfOpenCtl, 1, dragPos);
        } else if (dragging == 5) {
            // An output: a step for every 14 units dragged.
            dragSteps -= p.dy() / 14.0;
            const int steps = toInt(dragSteps);
            if (steps != 0) {
                dragSteps -= steps;
                ctlSet(dragCtl, 3, clamp(ctlIndex(dragCtl) + steps, 0, 8));
            }
        } else if (dragging == 6 && dragMap >= 0 && dragMap < 35) {
            // A MIDI map cell: drag up/down to change the assigned note.
            dragSteps -= p.dy() / (p.shift() ? 12.0 : 4.0);
            const int steps = toInt(dragSteps);
            if (steps != 0) {
                dragSteps -= steps;
                dragMoved = true;
                const int a = mapOrder[dragMap];
                mapSet(a, 3, mapKey(a) + steps);
            }
        } else if (dragging == 2) {
            // A stick drawn across the kit plays what it comes to.
            const int o = pieceAt(p.x(), p.y(), p.shift(), false);
            if (o >= 0 && !hitPedal && (o != heldPiece || hitArt != heldArt)) {
                if (heldKey >= 0) playNote(heldKey, 0.0, false);
                strikePiece(o);
            }
        }
        return;
    }
    if (act == PointerAction::Release) {
        if (dragging == 6 && !dragMoved && dragMap >= 0 && dragMap < 35) {
            const int k = mapKey(mapOrder[dragMap]);
            if (k >= 0) {
                playNote(k, 0.85, true);
                playNote(k, 0.0, false);
            }
        }
        if (heldKey >= 0) playNote(heldKey, 0.0, false);
        dragging = 0;
        dragCtl = -1;
        dragMap = -1;
        dragMoved = false;
        heldKey = -1;
        heldPiece = -1;
        hover(p);
        return;
    }
    if (act == PointerAction::Wheel) {
        const int ms = mapAt(p.x(), p.y());
        const int k = ctlAt(p.x(), p.y());
        const int notches =
            p.wheel() > 0.0 ? max(1, roundToInt(p.wheel())) : min(-1, roundToInt(p.wheel()));
        if (ms >= 0 && ms < 35) {
            const int a = mapOrder[ms];
            const int step = p.shift() ? 12 : 1;
            mapSet(a, 3, mapKey(a) + notches * step);
        } else if (k >= 0 && ctlChoice(k))
            ctlSet(k, 3, clamp(ctlIndex(k) + notches, 0, 8));
        else if (k >= 0)
            ctlSet(k, 1, controlParam(k).normalized() + p.wheel() * 0.025 * fine);
        else if (pillAt(p.x(), p.y()) >= 0)
            space.edit(clamp(space.index() - notches, 0, 4));
        else if (pieceAt(p.x(), p.y(), false, false) == kHat && hitPedal)
            ctlSet(kHalfOpenCtl, 1,
                   controlParam(kHalfOpenCtl).normalized() + p.wheel() * 0.025 * fine);
    }
}

// The stroke pieceAt() just found, on piece o.
void strikePiece(int o) {
    heldPiece = o;
    heldArt = hitArt;
    heldVel = hitVel;
    heldKey = mapKey(hitArt);
    lastPiece = o;
    lastArt = hitArt;
    lastVel = hitVel;
    if (selGroup < 7) selGroup = pieceGroup[o];
    if (heldKey >= 0) playNote(heldKey, heldVel, true);
}

void hover(const Pointer& p) {
    const double x = p.x(), y = p.y();
    hotCtl = ctlAt(x, y);
    hotPill = pillAt(x, y);
    hotTab = tabAt(x, y);
    hotMap = mapAt(x, y);
    hotPiece = pieceAt(x, y, p.shift(), p.alt() || p.ctrl());
    hotArt = hitArt;
    hotVel = hitVel;
    hotInner = hitInner;
    hotOuter = hitOuter;
    hotPedal = hitPedal;
}

void pressed(const Pointer& p) {
    const double x = p.x();
    hover(p);
    if (hotMap >= 0) {
        if (hotMap == 35) {
            for (int a = 0; a < kArts; ++a) mapSet(a, 2, 0);
            return;
        }
        if (p.doubleClick()) {
            mapSet(mapOrder[hotMap], 2, 0);
            return;
        }
        dragging = 6;
        dragMap = hotMap;
        dragMoved = false;
        dragSteps = 0.0;
        return;
    }
    const int k = hotCtl;
    if (k >= 0 && ctlChoice(k)) {
        // An output: its left half steps back, its right half on.
        if (p.doubleClick())
            ctlSet(k, 2, 0.0);
        else
            ctlSet(k, 3, clamp(ctlIndex(k) + (x < ctlX(k) ? -1 : 1), 0, 8));
        dragging = 5;
        dragCtl = k;
        dragSteps = 0.0;
        return;
    }
    if (k >= 0) {
        if (p.doubleClick()) {
            ctlSet(k, 2, 0.0);
            return;
        }
        dragging = 1;
        dragCtl = k;
        dragPos = controlParam(k).normalized();
        return;
    }
    if (hotPill >= 0) {
        space.edit(hotPill);
        return;
    }
    if (hotTab >= 0) {
        selGroup = hotTab;
        return;
    }
    if (hotPiece >= 0) {
        const bool pedalled = hitPedal;
        strikePiece(hotPiece);
        dragging = pedalled ? 3 : (heldArt > 30 ? 4 : 2);
        dragPos = controlParam(kHalfOpenCtl).normalized();
    }
}

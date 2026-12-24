// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// One map for the part, the names a host sees, and the playing surface.
constexpr int kPieces = 36;

int sectionKey(int i) {
    const Array<int, kPieces> keyboard = {
        36, 35, 37, 38, 39, 40, 41, 76, 77, 75, 72, 69, 49, 50, 51, 59, 48, 46,
        67, 68, 56, 54, 53, 55, 78, 79, 80, 81, 82, 83, 61, 60, 63, 62, 65, 64,
    };
    return keyboard[i];
}

bool rollKey(int key) { return key == 39 || key == 41 || key == 48 || key == 55; }

int sectionPiece(int key) {
    if (key == 39) return 38;
    if (key == 41) return 40;
    if (key == 48) return 51;
    if (key == 55) return 53;
    for (int i = 0; i < kPieces; ++i)
        if (key == sectionKey(i)) return key;
    return -1;
}

void sectionNames(Array<const char*, kPieces>& labels, bool full = false) {
    labels[0] = "Bass drum";
    labels[1] = full ? "Bass drum muted" : "Bass muted";
    labels[2] = full ? "Snare rim tap" : "Rim tap";
    labels[3] = "Snare";
    labels[4] = "Snare roll";
    labels[5] = full ? "Snare with snares off" : "Snares off";
    labels[6] = full ? "Roll with snares off" : "Field roll";
    labels[7] = full ? "High log drum" : "High log";
    labels[8] = full ? "Low log drum" : "Low log";
    labels[9] = "Claves";
    labels[10] = "Guiro";
    labels[11] = "Ratchet";
    labels[12] = full ? "Clash cymbals" : "Clash";
    labels[13] = full ? "Short clash or cymbal choke" : "Choked";
    labels[14] = full ? "Suspended cymbal mallet" : "Suspended";
    labels[15] = full ? "Suspended cymbal stick" : "Stick";
    labels[16] = full ? "Suspended cymbal roll" : "Cymbal roll";
    labels[17] = "Tam-tam";
    labels[18] = "Anvil";
    labels[19] = "Brake drum";
    labels[20] = "Cowbell";
    labels[21] = "Tambourine";
    labels[22] = full ? "Tambourine shake" : "Shake";
    labels[23] = full ? "Tambourine roll" : "Jingle roll";
    labels[24] = full ? "Small triangle muted" : "Small mute";
    labels[25] = full ? "Small triangle open" : "Small open";
    labels[26] = full ? "Large triangle muted" : "Large mute";
    labels[27] = full ? "Large triangle open" : "Large open";
    labels[28] = "Sleigh bells";
    labels[29] = full ? "Bell tree sweep" : "Bell tree";
    labels[30] = "Quinto";
    labels[31] = "Quinto tap";
    labels[32] = "Conga";
    labels[33] = "Conga tap";
    labels[34] = "Tumba";
    labels[35] = "Tumba tap";
}

bool chokes(int key, int ringing) {
    if (key == 35) return ringing == 36;
    if (key == 50) return ringing == 49 || ringing == 51 || ringing == 59;
    if (key == 78) return ringing == 79;
    if (key == 80) return ringing == 81;
    return false;
}

double seat(int key) {
    if (key == 35 || key == 36) return -0.22;
    if (key == 37) return 0.16;
    if (key == 38) return 0.096;
    if (key == 40) return 0.041;
    if (key == 46) return -0.32;
    if (key == 49 || key == 50) return 0.31;
    if (key == 51 || key == 59) return -0.07;
    if (key == 53 || key == 54 || key == 82) return 0.42;
    if (key == 56 || key == 67 || key == 68) return -0.39;
    if (key >= 60 && key <= 65) return (62.5 - key) * 0.09 - 0.11;
    if (key == 69 || key == 72 || key == 75 || key == 76 || key == 77) return 0.25;
    return key <= 79 ? 0.48 : -0.46;
}

void bassDrum(Body& b, bool muted) {
    const double r = 0.18 + 0.68 * b.position;
    const double hard = square(b.strength) * (0.31 + 1.12 * b.hardness);
    const double f = muted ? 85.5 : 94.0;
    b.collision(0.0093 - 0.0034 * hard, 0.378);
    b.soften(muted ? 1820.0 : 3480.0);
    b.plate.start(b.rate, (muted ? 0.54 : 0.92) * sqrt(b.ring), 0.36, muted ? 0.15 : 0.26);
    b.stretch((muted ? 0.010 : 0.029) + 0.066 * hard, 0.063);
    b.impact *= (muted ? 0.85 : 0.61) / (1.0 + 0.51 * hard);
    // A large closed drum carries energy on both heads. The slower
    // breathing mode survives after the mallet-side head has died away.
    b.mode(muted ? 40.0 : 35.5, (muted ? 0.118 : 0.199) * (1.0 - 0.66 * r), muted ? 1.09 : 10.89);
    b.mode(f, (1.05 - 0.57 * r) * (muted ? 1.0 : 1.0 - 0.42 * hard), muted ? 0.356 : 0.66);
    b.mode(f * 0.895, -0.18, muted ? 0.79 : 1.43);
    b.mode(muted ? 61.0 : 98.0, muted ? 0.105 : -0.154, muted ? 1.29 : 2.12);
    b.mode(muted ? 87.0 : 137.0, muted ? 0.061 : 0.193, muted ? 1.46 : 2.75);
    // The harder blow moves the first pressure maximum off centre.
    // A hand against the far head takes the upper modes out early.
    const double farHead = muted ? 0.32 : 1.0;
    b.mode(f * 1.37, (0.23 + hard * 0.81) * (0.51 + r) * farHead, muted ? 0.41 : 1.73);
    b.mode(f * 1.64, 0.097 + 0.47 * hard * farHead, muted ? 0.34 : 0.69);
    b.mode(f * 1.85, -0.157 * (0.32 + r + hard) * farHead, muted ? 0.21 : 1.22);
    b.mode(f * 2.14, 0.068 + 0.36 * hard * farHead, muted ? 0.29 : 1.47);
    b.mode(f * 2.68, b.stick * (0.043 + 0.19 * hard * farHead), 0.39);
    b.mode(f * 3.03, 0.056 + 0.27 * hard * farHead, muted ? 0.29 : 0.811);
    b.mode(f * 4.18, -0.24 * hard * farHead, 0.78);
    b.mode(f * 4.59, 0.15 * hard * b.stick * farHead, 0.54);
    b.mode(f * 5.94, -0.20 * hard * farHead, 0.63);
    b.mode(f * 7.27, 0.125 * hard * farHead, 0.35);
    b.band(f * 1.32, 1.8, 0.12 + 0.12 * hard, 0.0014, muted ? 0.27 : 0.78);
    b.band(325.0, 1.29, 0.045 + (muted ? 0.113 : 0.247) * hard, 0.00084, muted ? 0.13 : 0.63);
    b.band(870.0, 1.18, 0.013 + (muted ? 0.071 : 0.283) * hard, 0.00146, muted ? 0.17 : 0.417);
    b.band(2400.0, 1.11, 0.008 + (muted ? 0.050 : 0.202) * hard, 0.00092, muted ? 0.071 : 0.217);
}

// The tip clips the edge a little before the shoulder lands. A thin
// hoop rings at the contact, while the stick flexes right across the
// head. The high doublet depends on where the shoulder can pivot.
void rimTap(Body& b) {
    const double tip = 0.53 * b.hardness + 0.47 * b.strength;
    const double randomTilt = b.noise.bipolar();
    const double angle = b.scatter * randomTilt;
    const double centre = 3300.0 + 1280.0 * tip + 735.0 * angle;
    const double shoulder = 0.00142 - 0.00048 * tip + 0.00052 * b.position;
    const double snap = 0.73 + 0.54 * tip;
    b.impact *= 0.54;
    b.collision(0.00091, 0.208);
    b.plate.start(b.rate, 0.415 * sqrt(b.ring), 0.87, 0.54);
    b.stretch(0.0012 * angle, 0.015);
    b.mode(219.0, 0.123, 0.184);
    b.mode(328.0, -0.024, 0.26);
    b.mode(382.0, 0.019, 0.417);
    b.mode(403.0, 0.026, 0.218);
    b.mode(563.0, -0.026, 0.21);
    b.mode(962.0 + 22.0 * b.position, -0.094, 0.181);
    b.mode(1003.0, -0.054, 0.121);
    b.mode(1382.0, 0.081, 0.105);
    b.mode(1773.0, b.stick * 0.085, 0.081);
    b.mode(centre * 0.80, -0.247, 0.039, false, shoulder + 0.00021);
    b.mode(centre * 0.982, -0.23, 0.066, false, shoulder);
    b.mode(centre, 0.37, 0.048, false, shoulder);
    b.mode(centre * 1.028, -0.24, 0.056, false, shoulder);
    b.mode(centre * 1.121, 0.27, 0.027, false, shoulder);
    b.mode(centre * 1.224, -0.255, 0.042, false, shoulder);
    b.mode(centre * 1.652, -0.087 * snap, 0.028, false, shoulder);
    b.band(1820.0, 2.1, 0.13, 0.00038, 0.069);
    b.band(centre, 3.32, 0.97 * snap, 0.0018, 0.028);
    b.band(6160.0, 1.76, 0.43 * tip, 0.00087, 0.063);
    b.band(8890.0, 3.1, 0.24 * tip, 0.0017, 0.055);
    b.soften(8700.0 + 4200.0 * tip);
}

void looseHead(Body& b) {
    const bool press = b.rolling;
    const double hard = (0.49 * b.hardness + 0.51 * b.strength) *
                        (press ? 0.49 + 1.24 * square(1.0 - b.strength) : 1.0);
    const double r = b.position - 0.28;
    const double randomTilt = b.noise.bipolar();
    const double lift = b.scatter * randomTilt;
    const double edge = 1.0 + 1.43 * r;
    b.impact *= press ? 0.36 : 0.517;
    b.collision(0.0036 - 0.0012 * hard, 0.085);
    b.plate.start(b.rate, 0.35 * sqrt(b.ring), 0.64, 0.23);
    b.stretch(0.017 * square(b.strength) + (press ? 0.005 + 0.007 * lift : 0.003 * lift), 0.012);
    b.mode(219.54, 1.17 - 0.48 * r, press ? 0.592 : 0.491);
    b.mode(179.0, 0.116, 0.29);
    b.mode(259.0, -0.139, 0.325);
    b.mode(316.0, -0.115 * edge, 0.265);
    b.mode(374.0, b.stick * 0.114 * edge, 0.276);
    b.mode(493.0, -0.084 * edge, 0.311);
    b.mode(563.0, 0.179 * edge, 0.318);
    b.mode(729.0, -0.101 * hard, 0.27);
    b.mode(916.0, b.stick * 0.155 * hard, 0.273);
    b.mode(1187.0, 0.088 * hard, 0.147);
    b.mode(1360.0, -0.089 * hard, 0.181);
    b.mode(1450.0, 0.081 * hard * edge, 0.112);
    b.mode(1754.0, -0.093 * hard, 0.099);
    b.mode(2041.0, 0.116 * hard * edge, 0.093);
    b.band(892.0, 1.4, 0.122 * hard, 0.00043, 0.079);
    b.band(1640.0, 1.81, 0.15 * hard, 0.00032, 0.069);
    b.band(3980.0, 2.10, 0.058 * hard, 0.00058, 0.055);
    b.band(6120.0, 2.1, 0.041 * hard, 0.00042, 0.064);
    b.soften(10600.0);
}

void wireHead(Body& b) {
    const bool press = b.rolling;
    const double hard = b.hardness * 0.47 + b.strength * 0.53;
    const double r = b.position - 0.28;
    const double off = 1.0 + 1.1 * r;
    const double tug = b.noise.bipolar();
    const double lift = tug * b.scatter;
    const double effort = b.strength;
    const double f = 246.1 - 11.74 * effort;
    const double load = press && !b.first ? 0.59 : 1.0;
    const bool follow = press && !b.first;
    const double hit = follow ? max(0.24, 0.87 + 0.74 * lift) : 1.0;
    const double upper = follow ? 0.63 * off : off;
    b.impact *= 0.44;
    b.collision(0.00231 - 0.00053 * hard, 0.105);
    if (press) b.delay += b.stick * 0.183 + 0.51 * lift;
    b.plate.start(b.rate, 0.425 * sqrt(b.ring), 0.56, 0.29);
    b.stretch(0.009 * square(effort) + (press ? 0.028 : 0.005) * lift, 0.021);
    b.mode(f, (1.16 - 0.62 * r) * hit, 0.267 * load);
    b.mode(207.0 - 11.0 * effort, (0.83 - 0.41 * effort) * hit, (0.321 - 0.057 * effort) * load);
    b.mode(165.0, -0.341 * hit, 0.215 * load);
    b.mode(290.0, -(0.065 + 0.175 * effort) * upper, 0.229 * load);
    b.mode(334.0 - 5.0 * effort, (0.367 - 0.148 * effort) * upper, 0.355 * load);
    b.mode(381.0, b.stick * 0.218 * upper, 0.336 * load);
    b.mode(439.0, -0.398 * upper * hard, (0.276 + 0.083 * effort) * load);
    b.mode(496.0, -0.241 * hit, 0.214 * load);
    b.mode(562.0 - 19.0 * square(effort), 0.337 * upper, (0.286 + 0.078 * effort) * load);
    b.mode(117.4, -0.171 * hit, 0.18 * load);
    b.mode(661.0, -0.172 * hard, 0.245);
    b.mode(923.0, -b.stick * 0.172 * hard, 0.174);
    b.mode(1073.0, b.stick * 0.144 * hard, 0.141);
    b.mode(1388.0, 0.117 * hard, 0.126);
    b.mode(1622.0, -0.104 * hard, 0.108);
    b.band(980.0, 1.81, 0.15 * hard, 0.00024, 0.093);
    b.band(2440.0, 1.19, 0.116 * (0.62 + b.hardness - 0.28 * effort), 0.00011, 0.038);

    b.wires = true;
    b.snare.strike(b.rate, b.ring, b.impact, b.position, b.tension, b.first);
    // Only contact between a wire and the lower head excites these
    // bands. The mallet has no direct path to them.
    // A very soft stroke barely parts the wires from the lower skin.
    // During a roll the preceding strokes have already set them free.
    const double liftOff =
        press ? clamp(3.1 * effort, 0.33, 1.0) : clamp(4.51 * (effort - 0.074), 0.15, 1.0);
    const double metal = (0.73 + 0.61 * b.hardness - (press ? 0.0 : 0.23 * effort)) * liftOff;
    const double wireLoss = 1.52 - 1.04 * b.tension;
    const double chatter = (press ? 1.13 : 1.0) * wireLoss;
    const double pitch = 0.85 + 0.30 * b.tension;
    b.impact = 0.0;
    b.band(911.0 * pitch, 2.26, 0.119 * (0.52 + 0.48 * liftOff), 0.0024, 0.232 * wireLoss);
    b.band(1560.0 * pitch, 1.78, 0.149 * (0.34 + 0.66 * liftOff), 0.0031, 0.273 * wireLoss);
    b.band(4110.0 * pitch, 1.96, 0.176 * metal, 0.0053, 0.261 * chatter);
    b.band(7870.0 * pitch, 1.89, 0.122 * metal, 0.0058, 0.239 * chatter);
    b.soften(12800.0 * pitch);
}

void snareDrum(Body& b, int key) {
    if (key == 37) rimTap(b);
    if (key == 38) wireHead(b);
    if (key == 40) looseHead(b);
}

void handDrum(Body& b, int key) {
    const double f = key == 61 ? 215.0 : (key == 63 ? 164.0 : 139.0);
    const double snap = b.strength * (0.29 + 0.87 * b.hardness) * (0.70 + b.position);
    b.collision(0.0039, 0.34);
    b.stretch(0.019 + 0.031 * snap, 0.028);
    b.impact *= 0.58;
    // The shell's air column stays at nearly the same pitch across the
    // set, while the head tensions and the diameters change together.
    b.mode(79.0, key == 63 ? 0.18 : 0.26, 0.67);
    b.mode(f, 1.0 - 0.37 * b.position, 0.572);
    b.mode(f * 1.59, (key == 63 ? 0.15 : 0.38) * snap, 0.71);
    b.mode(f * 2.34, -0.27 * snap, 0.33);
    b.mode(f * 2.68, 0.081 * snap * b.stick, 0.34);
    b.mode(f * 3.91, -0.072 * snap, 0.175);
    b.band(f * 1.59, 1.43, 0.16 * snap, 0.0009, 0.167);
    b.band(880.0, 0.96, 0.204 * snap, 0.00073, 0.118);
    b.band(2700.0, 1.1, 0.181 * snap, 0.00023, 0.084);
}

void fingertip(Body& b, int key) {
    const double f = key == 60 ? 215.0 : (key == 62 ? 164.0 : 139.0);
    const double edge = 0.71 + b.position;
    const double slap = edge * (0.45 + b.hardness);
    b.collision(0.00161, 0.48);
    b.impact *= 0.46;
    b.mode(f, 0.076, 0.114);
    b.mode(4.19 * f, 0.095, 0.216);
    b.mode(f * 2.46, -0.16, 0.048);
    b.band(3.09 * f, 3.1, key == 64 ? 0.47 : 0.128, 0.0007, 0.092);
    b.band(f * 5.61, 2.3, 0.21 * edge, 0.001, 0.051);
    b.band(1490.0, 0.89, 0.146 * slap, 0.002, 0.19);
    b.band(5180.0, 3.2, (key == 64 ? 0.069 : 0.41) * slap, 0.00081, 0.161);
}

void scraper(Body& b, bool ratchet) {
    b.collision(0.00079, 0.91);
    const double hard = 0.46 + 0.92 * b.hardness;
    b.impact *= 0.38;
    if (ratchet) {
        b.collisions = true;
        b.mode(2510.0, 0.15, 0.061);
        b.mode(3250.0, -0.09, 0.042);
        b.band(2770.0, 1.91, 0.21, 0.028, 0.32);
        b.band(6370.0, 2.25, 0.33 * hard, 0.034, 0.307);
        b.band(7280.0, 6.91, 0.42 * hard, 0.024, 0.259);
    } else {
        b.mode(274.0, 0.28, 0.112);
        b.mode(652.0, 0.27, 0.085);
        b.mode(1268.0, -0.41, 0.135);
        b.mode(1550.0, 0.35, 0.135);
        b.band(1610.0, 3.7, 0.38, 0.0031, 0.281);
        b.band(2830.0, 1.37, 0.28 * hard, 0.00024, 0.207);
        b.band(5780.0, 2.84, 0.19 * hard, 0.00045, 0.238);
    }
}

void wood(Body& b, int key) {
    const double hard = 0.24 + b.hardness * 0.97 + 0.36 * b.strength;
    b.collision(0.0018, 0.34);
    if (key == 75) {
        // The cupped hand radiates the two sticks through a short
        // cavity. Small changes of grip change the separation.
        b.impact *= 0.41;
        b.mode(1845.0, 0.69, 0.093);
        b.mode(1930.0 + 182.0 * b.position, 0.93, 0.087);
        b.mode(2091.0, -0.42, 0.12);
        b.mode(4440.0, -0.95 * hard, 0.099);
        b.band(2030.0, 8.3, 0.32, 0.00013, 0.097);
        b.band(4750.0, 1.41, 0.24 * hard, 0.00006, 0.047);
    } else {
        const bool low = key == 77;
        const double f = low ? 108.0 : 155.0;
        const double edge = hard * (0.65 + b.position);
        b.impact *= low ? 0.37 : 0.54;
        b.mode(f, 1.0, low ? 0.445 : 1.11);
        b.mode(184.0, low ? 1.17 : 0.23, 0.247);
        b.mode(314.0, low ? -0.39 : -0.098, 0.32);
        b.mode(low ? 490.0 : 513.0, (low ? 0.85 : 0.17) * edge, 0.29);
        b.mode(682.0, -0.15 * edge, 0.22);
        b.mode(1260.0, -0.089 * edge, 0.12);
        b.band(840.0, 1.89, 0.185 * edge, 0.00061, 0.177);
        b.band(2520.0, 1.07, 0.27 * edge, 0.00028, 0.077);
    }
}

void steel(Body& b, int key) {
    const double edge = 0.45 + b.position;
    const double bite = edge * (0.45 + b.hardness) * (0.48 + b.strength * 0.62);
    b.collision(0.00071, 0.59);
    if (key == 67) {
        b.impact *= 0.209;
        b.mode(3970.0, 0.14, 1.03);
        b.mode(5620.0, 0.61, 0.65);
        b.mode(6090.0, -0.19, 1.11);
        b.mode(6990.0, -0.95, 0.67);
        b.mode(8720.0, bite * 0.27, 0.48);
        b.mode(10240.0, bite * 0.48, 0.52);
        b.mode(10670.0, -bite * 0.31, 0.63);
        b.band(8850.0, 1.86, 0.36 * bite, 0.00013, 0.079);
    } else if (key == 68) {
        b.impact *= 0.241;
        b.mode(1043.0, 0.89, 0.376);
        b.mode(1443.0, -0.39, 0.321);
        b.mode(2138.0, -1.31 * edge, 0.291);
        b.mode(2970.0, 0.38 * bite, 0.196);
        b.mode(4630.0, 0.53 * bite, 0.16);
        b.mode(6070.0, -0.71 * bite, 0.132);
        b.band(6200.0, 0.99, 0.53 * bite, 0.00006, 0.092);
    } else {
        b.impact *= 0.286;
        b.mode(467.0, 0.83, 0.131);
        b.mode(995.0, -0.57, 0.131);
        b.mode(1715.0, b.stick * 0.20 * edge, 0.185);
        b.mode(1810.0, 0.47 * edge, 0.162);
        b.mode(2530.0, 0.54 * bite, 0.128);
        b.mode(3470.0, -0.32 * bite, 0.10);
        b.band(1750.0, 1.5, 0.21, 0.00014, 0.094);
        b.band(4120.0, 1.3, 1.73 * edge * (1.02 - b.strength), 0.00011, 0.083);
    }
}

void triangle(Body& b, int key) {
    const bool compact = key < 80;
    const bool mute = key % 2 == 0;
    const double s = compact ? 1.0 : 0.739;
    const double roll = compact && b.rolling ? 0.63 : 1.0;
    const double bright = (0.36 + b.hardness * 1.16) * (0.60 + b.strength * 0.47) * roll;
    const double edge = 0.66 + b.position * 0.74;
    const double lowLife = mute ? 0.173 : (compact ? 5.8 : 0.83);
    const double highLife = mute ? 0.119 : (compact ? 0.55 : 0.373);
    b.impact *= 0.15;
    b.collision(0.00062, 0.63);
    if (b.rolling) {
        // Inside a corner, the beater strikes two different sides.
        const double angle = b.noise.bipolar();
        b.delay += b.stick * 0.214 + b.scatter * 0.79 * angle;
        b.stretch(0.006 * angle * b.scatter, 0.036);
        b.band(3970.0 * s, 25.0, 0.182, 0.0027, 0.36);
    }
    // Clamping one side absorbs the low flexural modes particularly
    // strongly. The impulse through the other side remains very bright.
    b.mode(s * 1440.0, 0.11, lowLife * 1.38);
    b.mode(s * 2700.0, -0.10, lowLife);
    b.mode(s * 3250.0, -0.21 * edge, lowLife * 0.77);
    b.mode(s * 3730.0, 0.139, lowLife * 0.75);
    b.mode(s * 3980.0, 0.24 * edge, lowLife * 0.76);
    b.mode(s * 6690.0, -0.33 * bright, highLife * 1.17);
    b.mode(s * 7370.0, -0.31 * bright, highLife);
    b.mode(s * 9840.0, 0.28 * bright, highLife);
    b.mode(s * 11040.0, -0.57 * bright, highLife);
    b.mode(s * 11890.0, 0.87 * bright, highLife * 1.08);
    b.mode(s * 12550.0, 0.55 * bright * edge, highLife);
    b.mode(s * 14970.0, -0.73 * bright, highLife * 0.71);
    b.mode(s * 15740.0, -0.53 * bright, highLife * 0.83);
    b.band(12300.0 * s, 1.57, 0.54 * bright, 0.00005, 0.074);
}

void jingles(Body& b, int key) {
    const bool bell = key == 82;
    const bool shake = key == 53;
    const bool rolling = shake && b.rolling;
    const double life = bell ? 0.98 : (rolling ? 0.42 : 0.53);
    const double shine = (0.35 + b.hardness) * (0.75 + b.position * 0.76);
    const double rise = shake ? (rolling ? 0.023 : 0.065) : 0.011;
    b.impact *= bell ? 0.218 : (shake ? 0.329 : 0.269);
    b.collision(0.0019, bell ? 0.966 : 0.87);
    b.collisions = true;
    if (rolling) {
        // Reversing direction throws the discs against the other
        // face of the slot. They take time to settle back on the pin.
        const double turn = b.noise.bipolar();
        b.delay += 0.29 * b.stick + 0.84 * b.scatter * turn;
        b.stretch(0.028 * turn * b.scatter, 0.022);
    }
    if (key == 54) {
        b.mode(304.0, 0.183, 0.121);
        b.mode(540.0, -0.082, 0.18);
        b.band(654.0, 1.23, 0.076, 0.00043, 0.074);
    }
    // Each family of little bells or pairs of discs has a different
    // balance between the lower ring and its bright clustered partials.
    b.transfer(shake ? 0.077 : 0.015);
    const double clang = bell ? 1.07 : (rolling ? 0.31 : 0.54);
    for (int j = 0; j < 5; ++j) {
        const double detune = j * (7.91 + 2.19 * j);
        const double dir = j % 2 == 0 ? clang : -clang;
        const double offset = j * (shake ? 0.007 : 0.005);
        b.mode((bell ? 2580.0 : 4080.0) + detune, (bell ? 0.047 : 0.087) * dir, life * 1.39, false,
               offset);
        b.mode((bell ? 6030.0 : 5990.0) + detune * 1.82, -0.11 * dir, life * 0.97, false, offset);
        b.mode((bell ? 6860.0 : 6110.0) + detune, 0.146 * dir, life * 1.49, false, offset);
        b.mode((bell ? 10460.0 : 9970.0) + detune * 1.98, (bell ? 0.209 : 0.159) * dir * shine,
               life * 0.81, false, offset);
        b.mode((bell ? 10920.0 : 10530.0) + detune * 2.25, -(bell ? 0.201 : 0.155) * dir * shine,
               life * 0.86, false, offset);
    }
    b.band(bell ? 2630.0 : 4140.0, 23.0, bell ? 0.047 : 0.078, rise, life);
    b.band(bell ? 6910.0 : 6090.0, 48.0, bell ? 0.108 : 0.145, rise * 1.39, life);
    b.band(bell ? 10980.0 : 10350.0, bell ? 46.0 : 25.0, 0.194 * shine, rise, life);
    b.band(12700.0, 4.6, (bell ? 0.126 : 0.217) * shine, rise * 0.99, life * 0.87);
    b.band(8870.0, 1.72, (bell ? 0.065 : 0.097) * shine, rise, life * 0.62);
}

// A sweep over nested cups. Neither their radii nor the angle of the
// glancing blows progress evenly. The hand speeds up near the middle.
void tree(Body& b) {
    b.collision(0.00055, 0.73);
    b.sweep = true;
    b.impact *= 0.157;
    b.plate.start(b.rate, 0.43 * sqrt(b.ring), 0.49, 0.75);
    b.plate.remaining += roundToInt(b.rate * 24.2 / b.tempo);
    for (int i = 0; i < 23; ++i) {
        const double t = i / 22.0;
        const double point = sin(4.18 * i + 0.45);
        const double radius = 1.0 / (1.0 + 0.633 * sqrt(t) + 0.104 * sin(3.41 * i - 0.42) +
                                     0.061 * cos(i * 1.83 + 2.6));
        const double f = 1580.0 / radius;
        const double strike = 0.61 * sin(2.57 * i + 1.2) + 0.39 * cos(i * 1.17);
        const double force = (0.084 + t * (3.47 - 2.52 * t)) * (0.81 + 0.54 * strike);
        const double tilt = 0.185 * (sin(1.39 * i) + 0.38 * sin(3.3 * i));
        const double impactAt = (i * (1.54 - 0.93 * t + 0.49 * t * t) + tilt) / b.tempo;
        const double life = (2.43 + 0.74 * point) * (1.06 - 0.18 * t);
        const double sweet = 0.74 + b.position * 0.8 + 0.22 * strike;
        b.mode(f * (2.14 + 0.14 * point), force * (0.59 - 0.36 * point + 0.14 * t), life, false,
               impactAt);
        b.mode(f * (3.28 + 0.12 * strike), -force * sweet, life * 0.66, false, impactAt);
        b.mode(f * (4.47 + 0.38 * point), force * (0.41 + 0.79 * b.hardness), life * 0.44, false,
               impactAt);
        if (i % 9 == 0) b.mode(f, force * 0.31, life * 0.72, false, impactAt);
    }
    // Each cup excites a brief scrape as the striker slips off its lip.
    b.band(4030.0, 2.18, 0.169, 0.00012, 0.093);
    b.band(8210.0, 1.41, 0.21, 0.00028, 0.094);
    b.band(12640.0, 2.13, 0.14 + 0.148 * b.hardness, 0.00031, 0.051);
}

void tamTam(Body& b) {
    const double force = b.strength;
    const double drive = pow(force, 3.43) * (0.61 + b.hardness);
    const double spread = b.position * 0.96 + 0.66;
    b.impact *= 0.39 / (1.0 + drive * 0.75);
    b.collision(0.013, 0.24);
    b.soften(1440.0 + 1890.0 * drive);
    // The dish flattens under deflection. Its pitch climbs back as the
    // strain falls, while energy reaches the smaller, faster ripples.
    b.stretch(-0.012 - 0.041 * drive, 0.126);
    b.mode(141.0, 1.16 - 0.78 * drive, 21.5);
    b.mode(136.9, 0.27, 13.8);
    b.mode(269.0, -0.31, 3.34);
    b.mode(345.0, -(0.19 + drive * 0.52), 10.71);
    b.mode(348.4, -(0.036 + 0.29 * sqrt(drive)), 13.43);
    b.mode(397.0, (0.14 + 0.23 * drive) * spread, 5.53);
    b.mode(419.0, 0.28 + 0.34 * drive, 14.93);
    b.mode(454.0, -0.23 * spread, 5.65);
    b.mode(478.0, -0.72 * spread * drive, 6.74);
    b.mode(532.0, 0.23 * drive, 4.1);
    b.transfer(0.178);
    for (int n = 0; n < 12; ++n) {
        const double f = 288.0 + n * (15.7 + 1.70 * n);
        const double g = (n % 2 == 0 ? 1.0 : -1.0) * (0.043 + drive * 0.122);
        b.mode(f, g * spread, 7.32);
        b.mode(f * (2.40 + 0.017 * n), g * sqrt(drive) * 0.91, 5.93);
        b.mode(f * (3.36 + n * 0.041), -1.38 * g * drive, 5.12);
    }
    b.band(328.0, 5.78, 0.195, 0.0057, 3.89);
    b.band(428.0, 7.31, 0.086 + 0.29 * drive, 0.069, 5.13);
    b.band(621.0, 7.22, 0.096 + 0.25 * drive, 0.107, 5.49);
    b.band(1250.0, 6.96, 0.047 + 0.441 * drive, 0.219, 4.98);
    b.band(1860.0, 9.1, 0.02 + 0.63 * drive, 0.283, 4.64);
    b.band(2690.0, 6.77, 0.018 + 0.41 * drive, 0.271, 3.92);
    b.plate.start(b.rate, 4.74 * b.ring, 0.69, 0.0);
}

void cymbals(Body& b, int key) {
    const bool stick = key == 59;
    const bool clash = key == 49 || key == 50;
    const bool muted = key == 50;
    const double bite = b.strength * (0.55 + 0.93 * b.hardness);
    // Two felt heads in light contact can set the whole plate moving
    // before waves short enough to slip past either of them build up.
    const bool feltRoll = b.rolling && !stick && !clash;
    const double cover = feltRoll ? clamp((0.87 - b.strength) / 0.56, 0.0, 1.0) : 0.0;
    const double shimmer =
        (0.076 + pow(bite, 4.38) * (0.96 + 1.23 * b.position)) * (1.0 - 0.92 * cover);
    const double splash = 0.41 + 0.48 * bite;
    const double life = muted ? 2.05 : (clash ? 1.71 : 8.95 - 1.73 * b.strength);
    const double highLife = feltRoll ? 0.78 * life : life;
    b.impact *= (clash ? 0.317 : (stick ? 0.20 : 0.231)) / (0.57 + 0.84 * bite);
    b.collision(stick ? 0.00076 : 0.0083, 0.708);
    if (!clash && !stick) b.soften(4690.0 + 4750.0 * bite);
    b.stretch(0.021 * bite, 0.137);
    const double low = stick ? 0.093 : (clash ? 0.145 : 0.433);
    // The lowest flexural modes still stand apart. The near pairs
    // split as the weight of the bell breaks the plate's symmetry.
    const double sustain = clash && !muted ? 1.26 : 1.0;
    for (int n = 0; n < 6; ++n) {
        const double f = (clash ? 281.0 : 334.0) + n * (105.0 + 12.3 * n);
        const double touch = n == 0 ? 1.0 + 0.84 * cover : 1.0 - 0.84 * cover;
        const double a = low * touch * (n == 1 ? 1.42 : 1.0) / (1.0 + n * 0.43);
        b.mode(f, n % 2 == 0 ? a : -a, life * 1.41 * sustain);
        b.mode(f * (1.013 + 0.005 * n), a * 0.58 * b.stick, life * 1.21 * sustain);
    }
    b.transfer(clash ? 0.0132 : (stick ? 0.0064 : 0.094));
    for (int n = 0; n < 18; ++n) {
        const double f = 2220.0 + n * (99.0 + 9.5 * n);
        const double a = (n % 2 == 0 ? 1.0 : -1.0) *
                         (clash ? 0.064 * splash : (stick ? 0.044 * bite : 0.128 * shimmer));
        b.mode(f, a, highLife * 1.18);
        b.mode(f + 9.07 + 2.37 * n, -a * 0.86, highLife * 1.32);
    }
    if (clash) {
        b.band(329.0, 1.91, 0.45, 0.0037, life * 0.63);
        b.band(1860.0, 4.3, 0.41 * bite, 0.0073, life * 1.19);
        b.band(3420.0, 9.5, 0.52 * splash, 0.0159, life * 1.47);
        b.band(4820.0, 1.67, 0.26 * splash, 0.0133, life * 1.24);
        b.band(8670.0, 1.72, 0.21 * splash, 0.0091, life * 0.91);
        const double clang = muted ? 1.07 : 0.52;
        b.band(13200.0, 1.42, clang * (1.18 - 0.55 * b.strength + 0.39 * b.hardness), 0.00087,
               life * (muted ? 0.33 : 0.45));
    } else if (stick) {
        b.mode(2470.0, 0.107, 2.98);
        b.mode(4690.0, 0.244 * bite, 0.42);
        b.band(3580.0, 2.64, 0.20, 0.00017, 0.22);
        b.band(6940.0, 2.34, 0.59 * bite, 0.000092, 0.121);
        b.band(13770.0, 1.58, 2.11 * bite, 0.00007, 0.074);
        b.band(2590.0, 8.6, 0.109, 0.019, life);
        b.band(3560.0, 4.9, 0.098 * splash, 0.042, life);
        b.band(8390.0, 2.11, 0.058 * splash, 0.024, life * 0.69);
    } else {
        // A mallet on the edge launches a slow wave. Bright splash
        // follows the low impact, most strongly in a loud stroke.
        b.band(515.0, 3.71, 0.33 * (1.0 - 0.80 * cover), 0.0027, 1.63);
        b.band(910.0, 2.5, 0.19 * (1.0 - 0.90 * cover), 0.0039, 1.42);
        b.band(2640.0, 7.3, 0.44 * shimmer, 0.131, highLife * 0.78);
        b.band(3470.0, 6.8, 0.70 * shimmer, 0.157, highLife * 0.88);
        b.band(4590.0, 7.6, 0.63 * shimmer, 0.177, highLife * 0.75);
        b.band(7430.0, 3.9, 0.67 * shimmer * bite, 0.198, highLife * 0.62);
    }
    b.plate.start(b.rate, highLife * b.ring, stick ? 0.39 : 0.86, 0.065);
}

void section(Body& b, int key) {
    if (key == 35 || key == 36) bassDrum(b, key == 35);
    if (key >= 37 && key <= 40) snareDrum(b, key);
    if (key == 46) tamTam(b);
    if (key == 49 || key == 50 || key == 51 || key == 59) cymbals(b, key);
    if (key == 53 || key == 54 || key == 82) jingles(b, key);
    if (key == 56 || key == 67 || key == 68) steel(b, key);
    if (key == 61 || key == 63 || key == 65) handDrum(b, key);
    if (key == 60 || key == 62 || key == 64) fingertip(b, key);
    if (key == 69 || key == 72) scraper(b, key == 69);
    if (key == 83) tree(b);
    if (key >= 75 && key <= 77) wood(b, key);
    if (key >= 78 && key <= 81) triangle(b, key);
}

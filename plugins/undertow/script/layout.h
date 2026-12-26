// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kPaper = 0x10171b, kInk = 0xe2e7e5, kSub = 0xb0c1c2, kRule = 0x475255;
constexpr int kPaint = 0xff926f, kFace = 0x141c21, kFaint = 0xa3b3b7, kDark = 0x0c1013;
constexpr int kMilk = 0xf2f0e8, kPeach = 0xff946a, kAmber = 0xf1c875, kMint = 0x84dbc1;
constexpr int kSelected = 0x476977, kMonitor = 0xa83e25, kHover = 0x48555a;
constexpr int kNet = 0x303d42, kSoft = 0x465b61;
constexpr int kThreshold = 1, kRatio = 2, kKnee = 3, kRange = 4;
constexpr int kAttack = 5, kHold = 6, kRelease = 7, kMemory = 8;
constexpr int kMix = 9, kOutput = 10, kHP = 11, kTone = 12, kLP = 13, kRms = 14, kLink = 15;
constexpr double kCurveX = 55.0, kCurveY = 97.0, kSize = 198.0;
constexpr double kTimeX = 286.0, kTimeW = 553.0, kTimeY = 171.0, kTimeH = 124.0;
constexpr double kKeyX = 30.0, kKeyW = 337.0, kKeyY = 520.0, kKeyH = 44.0;

double arcX(int f) {
    if (f > 10) return f == kRms ? 438.0 : 544.0;
    return 68.0 + (f - 1) * 94.0 + (f > 4 ? 18.0 : 0.0) + (f > 8 ? 18.0 : 0.0);
}
double arcY(int f) { return f > 10 ? 547.0 : 396.0; }
double printX(int f) { return f >= kHP && f <= kLP ? 84.0 + 114.0 * (f - kHP) : arcX(f); }
double printY(int f) { return f >= kHP && f <= kLP ? 604.0 : arcY(f) + 52.0; }
double slopeX(double db) { return kCurveX + (db + 60.0) * 3.0; }
double slopeY(double db) { return kCurveY + (6.0 - db) * 3.0; }
double levelY(double db) { return kTimeY + (6.0 - clamp(db, -60.0, 6.0)) * kTimeH / 66.0; }
double filterX(double hz) { return hzToX(hz, 20.0, 22000.0, kKeyX, kKeyW); }
double filterY(double db) { return kKeyY + (12.0 - clamp(db, -30.0, 12.0)) * kKeyH / 42.0; }
bool isPercent(int f) { return f == kMemory || f == kMix || f == kLink || f == kRms; }

struct Passage {
    Array<float, 2048> in, key, cut;
    int end = 0, valid = 0;

    void read(const SharedArray<float, 2048>& inputs, const SharedArray<float, 2048>& levels,
              const SharedArray<float, 2048>& amounts, int at, int count) {
        end = at;
        valid = count;
        for (int i = 0; i < 2048; ++i) {
            in[i] = inputs[i];
            key[i] = levels[i];
            cut[i] = amounts[i];
        }
    }
    double point(int channel, int age, int span) const {
        double best = -120.0;
        for (int i = age; i < min(age + span, valid); ++i) {
            const int j = (end + 2047 - i) & 2047;
            best = max(best, channel == 0 ? in[j] : channel == 1 ? key[j] : cut[j]);
        }
        return best;
    }
};

void dots(Canvas& g, double x, double y, double w, int color) {
    g.setStroke(color, 1.0);
    g.beginPath();
    for (int i = 0; i < w; i += 6) {
        g.moveTo(x + i, y);
        g.lineTo(x + i + 3, y);
    }
    g.stroke();
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr double kWidth = 1060.0, kHeight = 640.0;
constexpr double kX = 48.0, kY = 68.0, kW = 936.0, kH = 342.0;
constexpr int kFrequency = 1, kGain = 2, kWidthQ = 3, kRange = 4, kThreshold = 5;
constexpr int kAttack = 6, kRelease = 7, kAmount = 8, kOutput = 9;

double fieldX(int field) {
    if (field == kOutput) return 628.0;
    if (field == kAmount) return 527.0;
    if (field <= kWidthQ) return 210.0 + (field - 1) * 129.0;
    return 612.0 + (field - 4) * 107.0;
}

double fieldY(int field) {
    if (field >= kAmount) return 3.0;
    return field <= kWidthQ ? 498.0 : 526.0;
}

double fieldW(int field) {
    if (field >= kAmount) return 95.0;
    return field <= kWidthQ ? 124.0 : 103.0;
}

double fieldH(int field) {
    if (field >= kAmount) return 50.0;
    return field <= kWidthQ ? 100.0 : 70.0;
}

int hue(int b) {
    const Array<int, 8> colors = {0x7ee5d3, 0xfbaf78, 0x8dbaff, 0xf190ae,
                                  0xb7de72, 0xc3a1fc, 0x76d5ff, 0xf6d873};
    return colors[b & 7];
}

constexpr int kInk = 0xeff4f6, kSoft = 0x9babb8, kFaint = 0x748797;
constexpr int kBorder = 0x283745, kPanel = 0x16212b, kBlack = 0x0a131c;
constexpr int kAqua = 0x7ee5d3, kLemon = 0xdafa8f, kRose = 0xf78c8a;

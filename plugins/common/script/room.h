// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The room Larch, Spruce and Drumlin play in: twelve early reflections, then
// eight feedback lines through a Hadamard matrix. Each instrument damps the
// lines its own way between line() and feed(). Included in a script's
// namespace.

struct RoomDelays {
    Buffer<double> early;  // one ring a side, the left first
    Buffer<double> lines;  // eight rings
    int earlyMask = 0;
    int earlyAt = 0;
    int lineMask = 0;
    int lineAt = 0;
    // The reflections: frames back and gain, each side.
    Array<int, 12> tapL;
    Array<int, 12> tapR;
    Array<double, 12> gainL;
    Array<double, 12> gainR;
    Array<int, 8> length;
    // This frame's reflections, and the lines' two sums.
    double el = 0.0;
    double er = 0.0;
    double tl = 0.0;
    double tr = 0.0;

    // Room for reflections up to `earlyFrames` back and lines up to `lineFrames` long.
    void prepare(double earlyFrames, double lineFrames) {
        int e = 64;
        while (e < earlyFrames + 4.0) e *= 2;
        int n = 64;
        while (n < lineFrames + 4.0) n *= 2;
        early.resize(2 * e);
        lines.resize(8 * n);
        earlyMask = e - 1;
        lineMask = n - 1;
    }

    // Takes a frame in; el and er are what the reflections give for it.
    void reflect(double l, double r) {
        const int side = earlyMask + 1;
        earlyAt = (earlyAt + 1) & earlyMask;
        early[earlyAt] = l;
        early[side + earlyAt] = r;
        el = 0.0;
        er = 0.0;
        for (int j = 0; j < 12; ++j) {
            el += gainL[j] * early[(earlyAt - tapL[j]) & earlyMask];
            er += gainR[j] * early[side + ((earlyAt - tapR[j]) & earlyMask)];
        }
    }

    // What comes out of line j this frame.
    double line(int j) const {
        return lines[j * (lineMask + 1) + ((lineAt - (length[j] - 1)) & lineMask)];
    }

    // The lines' outputs, damped, through the matrix (8 x 8, scaled) and back
    // in with the room's input: its sides' sum and their difference. tl and
    // tr are two orthogonal sums of the outputs, the late field at the pair.
    void feed(const Array<double, 8>& o, double sum, double difference) {
        const double a0 = o[0] + o[1];
        const double a1 = o[0] - o[1];
        const double a2 = o[2] + o[3];
        const double a3 = o[2] - o[3];
        const double a4 = o[4] + o[5];
        const double a5 = o[4] - o[5];
        const double a6 = o[6] + o[7];
        const double a7 = o[6] - o[7];
        const double b0 = a0 + a2;
        const double b1 = a1 + a3;
        const double b2 = a0 - a2;
        const double b3 = a1 - a3;
        const double b4 = a4 + a6;
        const double b5 = a5 + a7;
        const double b6 = a4 - a6;
        const double b7 = a5 - a7;
        const double h = 0.35355339059327373;  // 1 / sqrt(8)
        const int n = lineMask + 1;
        lineAt = (lineAt + 1) & lineMask;
        lines[0 * n + lineAt] = h * (b0 + b4) + sum;
        lines[1 * n + lineAt] = h * (b1 + b5) + difference;
        lines[2 * n + lineAt] = h * (b2 + b6) - sum;
        lines[3 * n + lineAt] = h * (b3 + b7) + difference;
        lines[4 * n + lineAt] = h * (b0 - b4) + sum;
        lines[5 * n + lineAt] = h * (b1 - b5) - difference;
        lines[6 * n + lineAt] = h * (b2 - b6) + sum;
        lines[7 * n + lineAt] = h * (b3 - b7) - difference;
        tl = o[0] - o[2] + o[4] + o[6] + o[1] - o[3] - o[5] + o[7];
        tr = o[1] + o[3] - o[5] + o[7] - o[0] - o[2] - o[4] + o[6];
    }
};

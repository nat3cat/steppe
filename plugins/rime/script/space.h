// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The two microphones share the low end of the room. Early echoes
// from the sides have opposite path-length differences. Absorption
// at the high end compounds on every return through the late field.
struct Chamber {
    RoomDelays room;
    Array<double, 8> loss, low, quiet;
    double warmth = 0.0, colour = 0.0;
    double left = 0.0, right = 0.0;

    void prepare(double rate) {
        room.prepare(0.061 * rate, 0.073 * rate);
        for (int i = 0; i < 12; ++i) {
            const double time = 0.00631 + 0.00133 * i + 0.000247 * i * i;
            const double across = 0.000687 * sin(2.37 * i + 0.41);
            room.tapL[i] = roundToInt((time + across) * rate);
            room.tapR[i] = roundToInt((time - across) * rate);
            const double strength = 0.346 / (1.0 + 0.26 * i);
            room.gainL[i] = (i % 3 == 0 || i == 7) ? -strength : strength;
            room.gainR[i] = room.gainL[i] * (0.886 + 0.19 * cos(5.12 * i));
        }
        const Array<double, 8> flight = {0.02376, 0.02711, 0.03331, 0.03777,
                                         0.04373, 0.04669, 0.05412, 0.06613};
        for (int i = 0; i < 8; ++i) {
            room.length[i] = roundToInt(flight[i] * rate);
            loss[i] = exp(-kSixtyDb * flight[i] / 1.53);
        }
        warmth = 1.0 - exp(-twoPi * min(0.41, 3210.0 / rate));
        colour = 1.0 - exp(-twoPi * min(0.41, 9870.0 / rate));
    }

    void next(double a, double b) {
        room.reflect(0.79 * a + 0.21 * b, 0.79 * b + 0.21 * a);
        for (int i = 0; i < 8; ++i) {
            const double wave = room.line(i);
            low[i] += warmth * (wave - low[i]);
            quiet[i] = loss[i] * lerp(wave, low[i], 0.394);
        }
        room.feed(quiet, 0.102 * (room.el + room.er), 0.074 * (room.el - room.er));
        left += colour * (room.el + 0.87 * room.tl - left);
        right += colour * (room.er + 0.87 * room.tr - right);
    }
};

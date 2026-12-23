// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A small untuned chamber. Sound reaches the nearer side of the pair
// first and with less loss. The diffuse field should outlast those paths.

struct Chamber {
    RoomDelays room;
    Array<double, 8> bass;
    Array<double, 8> feedback;
    Array<double, 8> pressure;
    double absorption = 0.0;
    double left = 0.0;
    double right = 0.0;

    void prepare(double sr) {
        room.prepare(0.045 * sr, 0.052 * sr);
        const Array<double, 12> path = {2.91, 3.64, 4.13, 5.27,  6.18,  6.85,
                                        7.93, 8.21, 9.73, 10.65, 12.10, 13.33};
        const Array<double, 8> travel = {5.53, 6.92, 7.61, 9.24, 11.79, 13.16, 14.47, 16.82};
        for (int i = 0; i < 12; ++i) {
            const double side = sin(i * 2.37 + 1.4);
            const double off = 0.22 * side;
            room.tapL[i] = roundToInt((path[i] - off) * sr / 343.0);
            room.tapR[i] = roundToInt((path[i] + off) * sr / 343.0);
            const double gain = (i % 3 == 0 ? -1.0 : 1.0) * 0.78 / path[i];
            room.gainL[i] = gain * (1.0 + 0.41 * side);
            room.gainR[i] = gain * (1.0 - 0.41 * side);
        }
        for (int i = 0; i < 8; ++i) {
            room.length[i] = roundToInt(travel[i] * sr / 343.0);
            feedback[i] = exp(-6.907755 * travel[i] / (343.0 * 0.81));
        }
        absorption = 1.0 - exp(-twoPi * min(5900.0, 0.36 * sr) / sr);
    }

    void next(double l, double r, double wet) {
        room.reflect(l, r);
        for (int j = 0; j < 8; ++j) {
            const double x = room.line(j);
            bass[j] += absorption * (x - bass[j]);
            pressure[j] = feedback[j] * (0.31 * x + 0.69 * bass[j]);
        }
        room.feed(pressure, 0.067 * (l + r + room.el + room.er),
                  0.105 * (l - r + room.el - room.er));
        // The microphone pair opens before moving away from the player.
        // The extra separation must disappear in the mono sum.
        const double a = room.el + room.tl;
        const double b = room.er + room.tr;
        const double field = 0.35 * (1.0 - wet) * (a - b);
        left = (1.0 - 0.32 * wet) * l + wet * (a + field);
        right = (1.0 - 0.32 * wet) * r + wet * (b - field);
    }
};

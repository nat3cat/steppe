// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Stereo early reflections and a short, damped return for an acoustic
// source. Both the local wall taps and the longer image paths scale with
// the distance to the walls, independently of the project rate.

struct Chamber {
    Array<DelayLine, 4> wall;
    Array<double, 4> length, memory, reflect;
    DelayLine direct;
    double left = 0.0, right = 0.0, time = 0.0, air = 0.0;

    void prepare(double sr, double size, double duration) {
        time = sr * size * 0.001;
        air = 1.0 - exp(-twoPi * 4750.0 / sr);
        direct.prepare(ceilToInt(time * 21.0) + 4);
        const Array<double, 4> paths = {24.61, 31.79, 38.03, 43.17};
        for (int i = 0; i < 4; ++i) {
            length[i] = roundToInt(paths[i] * time);
            reflect[i] = exp(-6.90775528 * length[i] / (duration * sr));
            wall[i].prepare(roundToInt(length[i]) + 4);
        }
    }

    void listen(double a, double b, double distance, double width) {
        direct.push(.5 * (a + b));
        const double early = direct.read(time * 2.73);
        const double side = direct.read(time * 4.45);
        const double floor = direct.read(time * 7.91);
        const double roof = direct.read(time * 11.71);
        const double back = direct.read(time * 19.27);
        const double l = .55 * early - .35 * floor + .22 * roof + .16 * back;
        const double r = .51 * side - .31 * roof + .19 * back - .18 * early;
        double twiceMean = 0.0;
        for (int i = 0; i < 4; ++i) {
            const double x = wall[i].read(length[i] - 1.0);
            memory[i] += air * (x - memory[i]);
            twiceMean += .5 * memory[i];
        }
        // The reflection in the equal-pressure plane is orthogonal. Loss
        // belongs to the air and walls, independent of the source width.
        wall[0].push(l + .25 * a + reflect[0] * (memory[0] - twiceMean));
        wall[1].push(r + .25 * b + reflect[1] * (memory[1] - twiceMean));
        wall[2].push(.25 * (side - back) + reflect[2] * (memory[2] - twiceMean));
        wall[3].push(.25 * (early + floor) + reflect[3] * (memory[3] - twiceMean));
        const double wetL = l + .51 * memory[0] - .35 * memory[1] + .56 * memory[3];
        const double wetR = r + .44 * memory[1] + .36 * memory[0] - .58 * memory[2];
        const double mid = .5 * distance * (wetL + wetR);
        const double diff = .5 * distance * width * (wetL - wetR);
        left = a + mid + diff;
        right = b + mid - diff;
    }
};

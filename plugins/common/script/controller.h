// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Routes are added after the parameter ramp. A pedal can jump 127 steps
// on one frame. Approach the new position without fading in the first one.
struct Controller {
    double position = 0., follow = 0.;
    bool started = false;
    void prepare(double rate) {
        follow = 1. - exp(-1. / (.005 * rate));
        started = false;
    }
    double move(double goal) {
        if (!started || abs(goal - position) < 1.e-12)
            position = goal;
        else
            position += follow * (goal - position);
        started = true;
        return position;
    }
};

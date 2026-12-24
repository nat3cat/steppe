// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Stick time in a stroke lowers the played pitch, especially when a
// large plate is transposed down. In Tuned mode, watch the phase of
// the first mode in its rotating frame. Keep only the slow pitch error,
// leaving the speed changes within a period, pitch bends and attacks.
struct Anchor {
    double phase = 0.0, step = 0.0, correction = 0.0;
    bool ready = false;

    void reset() {
        phase = 0.0;
        correction = 0.0;
        step = 0.0;
        ready = false;
    }

    double follow(const Wave& w, double target, double span, double depth, bool active) {
        const bool strong = active && w.x * w.x + w.y * w.y > 0.00016;
        const double rotation = atan2(w.x, w.y);
        const double advance = twoPi * span * target;
        double mismatch = 0.0;
        if (strong && ready) {
            const double error = rotation - phase - step;
            const double delta = error - twoPi * round(error / twoPi);
            mismatch = delta / max(step, 0.00001);
        }
        // A full turn in the error can only come from an onset
        // or change of mode. The loop never chases it to a new note.
        const double control = 1.0 - exp(-span / (strong ? 0.086 : 0.018));
        if (abs(mismatch) < 1.0 || strong == false)
            correction += control * (mismatch - correction);
        else
            correction *= 1.0 - control;
        correction = clamp(correction, -0.068, 0.038);
        phase = rotation;
        ready = strong;
        const double scale = (1.0 + depth) / (1.0 + correction);
        step = advance * scale;
        return scale;
    }
};

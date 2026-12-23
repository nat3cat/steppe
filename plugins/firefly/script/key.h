// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Key {
    Reed reed;
    Course wire;
    Contact attack;
    Contact stop;
    RunOut history;
    int kind = 0;
    int number = 0;
    int channel = 0;
    int tick = 0;
    int age = 0;
    int pinned = 0;
    double speed = 0.0;
    double scatter = 0.0;
    double tilt = 0.0;
    double weight = 0.0;
    double pan = 0.0;
    double panGoal = 0.0;
    double gain = 0.0;
    double gainGoal = 0.0;
    double tuning = 1.0;
    double relaxation = 0.0;
    double launch = 1.0;
    double lift = 0.0;
    double liftRate = 0.0;
    double launchRate = 0.0;
    double residual = 1.0;
    double gate = 1.0;
    double damper = 1.0;
    double damperGoal = 1.0;
    bool keyUp = false;
    bool returned = false;
    bool replace = false;

    void start(int which, int key, int chan, double velocity, double gap, double ring,
               double character, double stroke, double mechanics, double dt) {
        kind = which;
        number = key;
        channel = chan;
        speed = velocity;
        scatter = stroke;
        const double k = key;
        const double build = hashUnit(43 * key + 7 * which);
        const double trim = (2.8 * build + 0.32 * stroke) * character;
        const double stretch = kind == kGrand ? wireStretch(k) : 0.0;
        const double hz = min(0.393 / dt, mtof(k + 0.01 * (stretch + 1.8 * trim)));
        const double distance = exp2(1.6 * (gap - 0.5) + 0.046 * trim);
        const double time = ring * exp2(0.14 * trim);

        if (kind == kGrand) wire.hit(k, hz, speed, gap, character, build, time, dt);
        if (kind == kPluck) reed.pluck(k, hz, speed, distance, trim, time, dt);
        if (kind == kHammer) reed.hammer(k, hz, speed, distance, trim, time, dt);

        const double balance = kind == kGrand ? ramp(k, 55, 0.96, 79, 0.88)
                               : kind == kHammer
                                   ? ramp(k, 34, 0.66, 57, 1.04) + ramp(k, 60, 0, 73, 0.18)
                                   : ramp(k, 42, 0.81, 79, 1.05);
        weight = 0.161 * balance * pow(speed, 1.69) * (1.0 + trim * 0.044);
        tilt = clamp((k - 62.0) * 0.021, -0.74, 0.74);
        const double knock = kind == kGrand ? 0.23 : kind == kPluck ? 0.32 : 0.21;
        attack.touch(kind, k, weight * mechanics * knock, stroke, false, dt);
        stop.left = 0;
        launch = 1.0;
        lift = 0.0;
        // The pad has to stretch before it snaps clear. In the bass the
        // pressure wave takes appreciably longer to reach a bridge.
        pinned = kind == kPluck ? roundToInt((0.0041 - 0.00165 * speed) / dt) : 0;
        const double rise = kind == kGrand    ? ramp(k, 30, 0.00091, 58, 0.00008)
                            : kind == kHammer ? 0.00073
                                              : 0.00045;
        liftRate = 1.0 - exp(-dt / rise);
        launchRate = 1.0 - exp(-dt / (rise * (1.22 - 0.54 * speed)));
        age = 0;
        tick = 0;
        tuning = 1.0;
        relaxation = 1.0;
        residual = 1.0;
        gate = 1.0;
        damper = 1.0;
        damperGoal = 1.0;
        keyUp = false;
        returned = false;
        replace = false;
        history.valid = 0;
    }

    void close(double mechanics, double releaseMs, double dt) {
        if (!returned && !replace) {
            const double landing = kind == kPluck ? 0.55 : kind == kGrand ? 0.13 : 0.18;
            const double contact = clamp(residual, 0.0, 1.0) * min(1.0, age * dt * 63.0);
            const double displacement = kind == kGrand ? 0.0 : reed.tongue.y / reed.initial;
            const double amount = mechanics * landing * weight * (0.15 + 0.85 * contact) *
                                  (1.0 - 0.20 * displacement);
            stop.touch(kind, number, amount, -scatter, true, dt);
        }
        returned = true;
        const double felt = kind == kGrand ? 1.16 : kind == kPluck ? 0.83 : 1.0;
        const double seat = felt * ramp(number, 30, 1.2, 88, 0.81);
        damperGoal = exp(-dt * 5756.5 / (replace ? 22.0 : releaseMs * seat));
    }

    void track(double bend, double expression, double position, double width, double fade) {
        gainGoal = expression;
        panGoal = clamp(position + tilt * width, -1.0, 1.0);
        if (age == 0) {
            pan = panGoal;
            gain = gainGoal;
        }
        const double pitchDrop = kind == kGrand ? 0.0 : reed.pull * relaxation * 0.01;
        const double shift = exp2((bend - pitchDrop) / 12.0);
        if (abs(shift - tuning) > 0.000001) {
            tuning = shift;
            if (kind == kGrand)
                wire.tune(shift);
            else
                reed.tune(shift);
        }
        relaxation *= fade;
    }

    bool quiet() {
        residual = kind == kGrand ? wire.remaining() : reed.remaining();
        return residual * gate * weight < 0.0000008 && (attack.left == 0 || gate * weight < 1e-8) &&
               stop.left == 0;
    }

    double sample(double slew) {
        damper += slew * (damperGoal - damper);
        gate *= damper;
        pan += slew * (panGoal - pan);
        gain += slew * (gainGoal - gain);
        double music = 0.0;
        if (pinned > 0) {
            --pinned;
        } else {
            launch -= launchRate * launch;
            lift += liftRate * ((1.0 - launch) - lift);
            music = kind == kGrand ? gate * wire.pressure() : reed.voltage(kind == kPluck, gate);
        }
        const double tap = attack.sound();
        const double back = stop.sound();
        const double value = gain * (weight * lift * music + gate * tap + back);
        history.push(value);
        ++age;
        tick = (tick + 1) & 63;
        return value;
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double unit(double x) { return clamp(x, 0.0, 1.0); }

double ease(double x) {
    const double t = unit(x);
    return t * t * (3.0 - 2.0 * t);
}

struct Motion {
    double value = 0.0;
    double change = 0.0;

    void aim(double x, double step, bool fresh) {
        if (fresh) value = x;
        change = (x - value) * step;
    }

    double advance() {
        value += change;
        return value;
    }
};

// Each branch starts at the contact, travels to a fixed end and returns
// inverted. A cubic read preserves the high strings through many trips.
// Limiting it to the span of its taps bounds the loop even during a slide.
struct Branch {
    Buffer<float> wave;
    int mask = 0;
    int offset = 1;
    Motion distance;

    void prepare(int length) {
        wave.resize(length);
        mask = length - 1;
    }

    double receive(int head, int written, bool stiff) {
        const double d = distance.advance();
        if (d < offset || d >= offset + 1.0) offset = toInt(d);
        // A reused string has no incident wave until the first reflection.
        if (written < offset) return 0.0;
        const int i = head - offset;
        const double a = wave[i & mask];
        const double b = written == offset ? 0.0 : wave[(i - 1) & mask];
        const double u = d - offset;
        const double line = a + (b - a) * u;
        if (!stiff || offset < 2 || written < offset + 2) return -line;
        const double prev = wave[(i + 1) & mask];
        const double next = wave[(i - 2) & mask];
        const double left = (prev - a) + (b - a);
        const double right = (a - b) + (next - b);
        const double correction = u * (1.0 - u) * ((2.0 - u) * left + (1.0 + u) * right) / 6.0;
        const double low = min(min(prev, a), min(b, next));
        const double high = max(max(prev, a), max(b, next));
        return -clamp(line - correction, low, high);
    }
};

// At the bridge a travelling Helmholtz corner gives linear force between
// slips. Average the kink over a triangular aperture one sample either side.
double corner(double p, double width) {
    const double line = 2.0 * p - 1.0;
    if (p < width) {
        const double u = 1.0 - p / width;
        return line + u * u;
    }
    if (p > 1.0 - width) {
        const double u = 1.0 - (1.0 - p) / width;
        return line - u * u;
    }
    return line;
}

// One control point. The string interpolates between these values while
// the player moves the hair or lifts a finger.
struct Excitation {
    double contact = 0.0;
    double grip = 1.0;
    double speed = 0.0;
    double pressure = 0.0;
    double grain = 0.0;
    double cutoff = 0.0;
    double decay = 0.0;
    double flexure = 0.38;
    double load = 0.0;
    double warp = 0.0;
    double secondSlip = 0.0;
    double edge = 0.0;
    double direct = 0.0;
    double bite = 0.0;
};

struct String {
    Branch toBridge;
    Branch toNut;
    Branch twist;
    Branch upright;
    int head = 0;
    int written = 0;
    double phase = 0.0;
    double lossState = 0.0;
    double surface = 0.0;
    double winding = 0.0;
    double bending = 0.0;
    double packet = 1.0;
    double packetStep = 0.0;
    double packetGain = 0.0;
    double impulse = 1.0;
    double impulseStep = 0.0;
    double impulseGain = 0.0;
    double colour = 0.0;
    double rate = 0.0;
    double grainRate = 0.0;
    double grainScale = 0.0;
    double twistRatio = 0.0;
    double twistLoss = 0.0;
    double across = 0.0;
    double along = 0.0;
    double vertical = 0.0;
    double polarLoss = 0.0;
    double polarLag = 0.0;
    double polarRatio = 1.0;
    double rock = 0.0;
    double lift = 0.0;
    double rotation = 0.0;
    double previous = 0.0;
    Random hair;
    Motion turn;
    Motion point;
    Motion drive;
    Motion grip;
    Motion pressure;
    Motion noise;
    Motion loss;
    Motion dispersion;
    Motion through;
    Motion reflection;
    Motion uprightGain;
    Motion brightness;
    Motion loading;
    Motion compensation;
    Motion displaced;
    Motion split;
    Motion speedForce;
    Motion air;
    Motion resonance;
    double direct = 0.0;
    double lower = 0.0, upper = 0.0, poleA = 0.0, poleB = 0.0;
    double bridgeMass = 0.0;
    double relax = 0.0;

    void prepare(double sr) {
        rate = sr;
        int size = 16;
        while (size < sr / 8.0 + 8.0) size *= 2;
        toBridge.prepare(size / 4);
        toNut.prepare(size);
        twist.prepare(size / 4);
        upright.prepare(size);
        twistLoss = 1.0 - exp(-twoPi * min(5300.0, 0.38 * sr) / sr);
        grainRate = 1.0 - exp(-twoPi * min(10200.0, 0.42 * sr) / sr);
        grainScale = sqrt(sr / 48000.0);
        poleA = 1.0 - exp(-twoPi * 572.0 / sr);
        poleB = 1.0 - exp(-twoPi * 2630.0 / sr);
    }

    void mount(double startPhase) {
        head = 0;
        written = 0;
        lossState = 0.0;
        surface = 0.0;
        winding = 0.0;
        bending = 0.0;
        rotation = 0.0;
        vertical = 0.0;
        previous = 0.0;
        colour = 0.0;
        phase = startPhase;
        bridgeMass = 0.0;
        lower = 0.0;
        upper = 0.0;
        direct = 0.0;
    }

    void begin(int seed, double position, double hz, double pluck, double startPhase,
               double approach, double edge, double admittance, double stopped) {
        hair.seed(seed);
        mount(startPhase);
        twistRatio = 0.116 + admittance * 0.000061 + 0.025 * hair.bipolar();
        // The bridge moves more readily across the top than down into it.
        // Two transverse polarisations have slightly different periods.
        // A small rotation on each return transfers energy between them.
        across = clamp(0.011 * sqrt(260.0 / hz), 0.002, 0.019);
        along = sqrt(1.0 - across * across);
        polarRatio = 1.0 + 0.0012 * hair.bipolar();
        polarLoss = 1.0 - exp(-twoPi * (2800.0 + 1.4 * admittance) / rate);
        polarLag = (1.0 - polarLoss) / polarLoss;
        rock = 0.63 + 0.41 * hair.bipolar();
        lift = pluck * (0.23 + 0.19 * hair.bipolar());
        relax = 1.0 - exp(-twoPi * admittance / rate);
        packet = pluck > 0.0 ? 0.0 : 1.0;
        // A finger lifts a rounded length of string. The narrower the
        // initial displacement, the more upper modes survive the release.
        const double span = 0.574 - 0.264 * position + 0.17 * (0.45 - edge);
        packetStep = min(0.45, hz / (span * rate));
        // Close to the bridge a given finger force moves less string.
        // Keep the work of a release bounded as its duration shortens.
        const double travel = sqrt(span / 0.45) * (1.0 - 0.19 * edge * position);
        packetGain = pluck * 0.82 * travel / span;
        if (pluck > 0.0) {
            packet = -approach * rate * packetStep;
            // With less clearance high on the fingerboard a sharp release
            // can hit the wood and give a much shorter force pulse.
            const double hit = stopped * ease((edge - 0.4) / 0.31);
            const double length = 0.00132 * (1.4 - edge) * (1.0 - 0.53 * stopped) *
                                  sqrt(770.0 / admittance) * (1.0 - 0.24 * hit);
            impulseStep = min(0.24, 1.0 / (length * rate));
            impulse = -approach * rate * impulseStep;
            impulseGain = pluck * travel * (0.22 + 1.72 * edge * edge + 2.55 * hit);
        } else
            impulse = 1.0;
    }

    void tune(double hz, const Excitation& x, double step, bool fresh) {
        const double period = clamp(rate / hz, 2.5, rate / 8.0);
        // During free vibration split the per-circuit loss between the
        // ends and flexure. Set the one-pole's attenuation at the first mode
        // and subtract its phase delay there from the nut branch.
        const double drop = min(0.6, 2.302585 * period / (rate * x.decay));
        const double flex = drop * (1.0 - x.grip) * x.flexure;
        const double s = sin(pi / period);
        const double lag = 0.5 * (sqrt(1.0 + (exp(2.0 * flex) - 1.0) / (s * s)) - 1.0);
        const double omega = twoPi / period;
        const double delay = atan2(lag * sin(omega), 1.0 + 2.0 * lag * s * s) / omega;
        // Flexural stiffness lets the higher partials travel faster. The
        // all-pass bends phase only, with its delay at the first mode
        // subtracted here to keep the open string in tune.
        const double bend = max(1.0, period * 0.023);
        const double phaseLag = 2.0 * atan2(bend * s, cos(pi / period)) / omega;
        const double k = (1.0 - bend) / (1.0 + bend);
        dispersion.aim(k, step, fresh);
        through.aim(sqrt(1.0 - k * k), step, fresh);
        const double shortPart = min(period * 0.5, max(2.0, period * (0.183 - 0.128 * x.contact)));
        toBridge.distance.aim(shortPart, step, fresh);
        toNut.distance.aim(max(1.0, period - shortPart - delay - phaseLag), step, fresh);
        twist.distance.aim(max(1.0, period * twistRatio), step, fresh);
        const double lagUp = atan2(polarLag * sin(omega), 1.0 + 2.0 * polarLag * s * s) / omega;
        upright.distance.aim(clamp(period * polarRatio - lagUp, 1.0, upright.mask - 3.0), step,
                             fresh);
        uprightGain.aim(exp(-max(0.68 * drop, 0.87 * across)), step, fresh);
        turn.aim(1.0 / period, step, fresh);
        point.aim(shortPart / period, step, fresh);
        drive.aim(x.speed, step, fresh);
        // A share of the transverse contact velocity reaches the bridge
        // through the loaded string. Equalise its first mode, leaving the
        // upper modes sensitive to exactly where the hair touches.
        const double ratio = 1.0 - cos(twoPi * shortPart / period);
        const double contactLoad = x.load * x.grip;
        const double scale = 1.0 + 2.0 * contactLoad * (1.0 + contactLoad) * ratio;
        loading.aim(contactLoad, step, fresh);
        compensation.aim(1.0 / sqrt(max(0.5, scale)), step, fresh);
        displaced.aim(x.warp, step, fresh);
        split.aim(x.secondSlip, step, fresh);
        speedForce.aim(x.edge, step, fresh);
        air.aim(x.direct, step, fresh);
        resonance.aim(x.bite, step, fresh);
        pressure.aim(0.84 + 0.15 * x.pressure, step, fresh);
        grip.aim(x.grip, step, fresh);
        noise.aim(x.grain, step, fresh);
        loss.aim(1.0 / (1.0 + lag), step, fresh);
        reflection.aim(exp(-(drop - flex) * (1.0 - x.grip)), step, fresh);
        brightness.aim(1.0 - exp(-twoPi * min(x.cutoff, 0.45 * rate) / rate), step, fresh);
    }

    double next() {
        const double a = toBridge.receive(head, written, true);
        const double b = toNut.receive(head, written, true);
        const double speed = drive.advance();
        const double bow = unit(grip.advance());
        const double dt = turn.advance();
        const double beta = point.advance();
        const double roughness = noise.advance();
        const double contact = air.advance();
        direct = 0.0;
        double touch = 0.0;
        double knock = 0.0;
        double down = 0.0;
        double bridge = b;
        double nut = a;
        if (bow > 0.00001) {
            // Friction winds the string about its axis at every slip.
            // This faster wave returns through the bow, changing when
            // the next group of hairs breaks free.
            const double returning = twist.receive(head, written, false);
            rotation += twistLoss * (returning - rotation);
            // At a contact of fractional length beta the *difference* of
            // the two corners is 2 beta in stick, 2 (beta - 1) in slip.
            const double wandering = displaced.advance() + 0.061 * rotation;
            double p = phase + wandering;
            if (p < 0.0) p += 1.0;
            if (p >= 1.0) p -= 1.0;
            const double back = p < beta ? p + 1.0 - beta : p - beta;
            double h = corner(p, dt);
            double j = corner(back, dt);
            // While a stroke catches, the string can break free twice in
            // a circuit. Sharing the slope preserves the average bow speed.
            const double extra = split.advance();
            if (extra > 0.001) {
                // A second release moves as the hair grips. A fixed
                // separation would cancel the same harmonics at every catch.
                const double other = p + 0.5 + clamp(2.6 * wandering, -0.27, 0.27);
                const double second = other >= 1.0 ? other - 1.0 : other;
                const double behind = second < beta ? second + 1.0 - beta : second - beta;
                h += extra * (corner(second, dt) - h);
                j += extra * (corner(behind, dt) - j);
            }
            const double slipping = unit(beta - 0.5 * (h - j));
            surface += grainRate * (hair.bipolar() * grainScale - surface);
            winding += relax * (surface - winding);
            touch = roughness * 0.77 * winding;
            // The bow meeting a thick winding radiates a short rasp
            // above the low pass of the bass bridge.
            direct = contact * roughness * (surface - winding) * (0.45 + 0.91 * slipping);
            const double grit = roughness * (surface - 0.35 * previous);
            previous = surface;
            const double relative = 2.0 * beta * speed + grit - (a + b + rotation);
            const double staticGrip = pressure.advance() * (1.0 - slipping);
            const double drag = staticGrip * relative / (1.0 + 16.0 * relative * relative);
            const double torque = 0.51 * drag + 0.29 * speed * slipping;
            twist.wave[head & twist.mask] = static_cast<float>(0.66 * rotation + bow * torque);
            // Friction changes both outgoing velocities equally. Relax a
            // share towards the periodic solution so a failed catch resolves
            // into a single slip instead of locking to a higher mode.
            const double capture = 0.204 * bow;
            const double scrape = bow * (drag + 0.14 * rotation + grit * (0.19 + 0.58 * slipping));
            bridge += capture * (speed * h - b) + (1.0 - capture) * scrape;
            nut += capture * (-speed * j - a) + (1.0 - capture) * scrape;
            phase += dt;
            if (phase >= 1.0) phase -= 1.0;
        } else {
            // The fingertip also pushes the string down towards the
            // fingerboard. Releasing this force excites the box directly.
            if (impulse < 1.0) {
                if (impulse > 0.0) {
                    const double u = 4.0 * impulse * (1.0 - impulse);
                    knock = impulseGain * u * u * (1.0 - 2.0 * impulse);
                }
                impulse += impulseStep;
            }
            if (packet < 1.0) {
                const double span = max(0.18, 1.65 * packetStep);
                const double shape = ease(packet / 0.42) * ease((1.0 - packet) / span);
                bridge += packetGain * shape;
                down = packetGain * shape * lift;
                packet += packetStep;
            }
            if (roughness > 0.00001) {
                // The fingertip rubs across the winding and leaves it with
                // a short knock, heard directly through the instrument.
                surface += grainRate * (hair.bipolar() * grainScale - surface);
                winding += relax * (surface - winding);
                touch = roughness * (surface + 0.50 * previous + 2.9 * winding);
                // The finger rub and the collision with the board also
                // reach the listener directly, ahead of the box response.
                direct = contact * (roughness * (surface - winding) + 0.33 * knock);
                previous = surface;
            }
        }
        lossState += loss.advance() * (nut - lossState);
        const double factor = dispersion.advance();
        // A normalised lattice stores energy in the state itself. Ramping
        // between two rotations is passive even in a very fast pitch bend.
        const double pass = through.advance();
        const double bent = factor * lossState + pass * bending;
        bending = pass * lossState - factor * bending;
        // Both fixed ends are in the upright path, so the two sign
        // inversions cancel. Couple the planes after their individual losses.
        vertical += polarLoss * (-upright.receive(head, written, true) - vertical);
        const double up = uprightGain.advance() * vertical;
        const double sideways = reflection.advance() * bent;
        toBridge.wave[head & toBridge.mask] = static_cast<float>(bridge);
        toNut.wave[head] = static_cast<float>(along * sideways + across * up);
        upright.wave[head] = static_cast<float>(along * up - across * sideways + down);
        head = (head + 1) & toNut.mask;
        if (written <= toNut.mask) ++written;
        const double slope = bridge + loading.advance() * (bridge + nut) + rock * up;
        bridgeMass += relax * (slope - bridgeMass);
        lower += poleA * (slope - lower);
        upper += poleB * (slope - upper);
        const double force = slope + speedForce.advance() * (slope - bridgeMass) +
                             resonance.advance() * (upper - lower);
        colour += brightness.advance() * (force * compensation.advance() + touch - colour);
        return colour + knock;
    }
};

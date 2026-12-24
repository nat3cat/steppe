// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Bisection uses the same set of angular steps for every mode of a wire.
// Rotate by these steps in the inner loop so a chord at note-on needs
// no trigonometric evaluations inside the frequency search.
struct Turning {
    double c = 0., s = 0., otherC = 0., otherS = 0.;
};

struct Turns {
    Array<Turning, 12> turns;
    void prepare(double a) {
        double angle = .25 * pi;
        for (Turning& t : turns) {
            t.c = cos(angle);
            t.s = sin(angle);
            t.otherC = cos((1. - 2. * a) * angle);
            t.otherS = sin((1. - 2. * a) * angle);
            angle *= .5;
        }
    }
};

// A concentrated load on a wire. At the attachment the two tensions
// support the acceleration of the mass. For a speaking length of one,
// sin(q) = mass * q * sin(a*q) * sin((1-a)*q).
// Each frequency moves down by at most one place in the sequence.
struct Bolt {
    double ratio = 1.;
    double atHammer = 0.;
    double participation = 0.;

    void fasten(const Turns& steps, double n, double mass, double a, double strike) {
        const double start = pi * n;
        const double b = 1. - a;
        const double signAtPin = toInt(n) % 2 == 1 ? 1. : -1.;
        ratio = 1.;
        atHammer = sin(start * strike);
        participation = 0.;
        // Motion has a node exactly under the bolt. Both pieces meet
        // with zero acceleration, independent of the size of the load.
        const double shape = sin(start * a);
        if (abs(shape) < .00001) return;

        // Solve for the phase lost at the joint. The two ends of the
        // interval straddle one root even for a very heavy bolt.
        double low = 0., high = pi;
        double left = -mass * start * shape * shape, right = 0.;
        // Use 2 sin(A) sin(B) = cos(A - B) - cos(A + B).
        // The half-circle starts at pi/2, then halves at each turn.
        const double skew = 2. * start * a + (1. - 2. * a) * pi * .5;
        double c = 0., s = 1., u1 = cos(skew), v1 = sin(skew);
        for (const Turning& turn : steps.turns) {
            const double mid = .5 * (low + high);
            const double k = start - mid;
            const double error = s - .5 * mass * k * (c - u1);
            const double z = error > 0. ? -1. : 1.;
            const double next = c * turn.c - z * s * turn.s;
            s = s * turn.c + z * c * turn.s;
            c = next;
            const double other = u1 * turn.otherC - z * v1 * turn.otherS;
            v1 = v1 * turn.otherC + z * u1 * turn.otherS;
            u1 = other;
            if (error > 0.) {
                high = mid;
                right = error;
            } else {
                low = mid;
                left = error;
            }
        }
        const double q = start - lerp(low, high, -left / max(1.e-25, right - left));
        ratio = q / start;
        // Each half is sinusoidal, with the two displacements equal at
        // the joint. Project the impulse and the slope at the bridge onto
        // that shape and divide by its kinetic energy, bolt included.
        const double u = sin(q * b), v = sin(q * a);
        const double moving = mass * u * u * v * v;
        const double inertia = max(1.e-17, a * u * u + b * v * v + moving);
        const double drive = strike < a ? u * sin(q * strike) : v * sin(q * (1. - strike));
        atHammer = signAtPin * v * drive / inertia;
        participation = 2. * moving / inertia;
    }
};

struct Preparation {
    Turns steps;
    int kind = 0;
    double point = .5;
    double depth = 0.;
    double mass = 0.;

    void place(int which, int key, double position, double strength) {
        kind = strength > 0. ? which : 0;
        point = position;
        depth = strength;
        // The same bolt occupies a larger fraction of a short wire's mass.
        if (kind == 3) {
            mass = (.034 + .79 * depth) * depth * exp2((key - 62.) / 41.);
            steps.prepare(point);
        }
    }

    double felt() const { return kind == 1 ? depth : 0.; }

    double loss(double n, double frequency) const {
        if (kind != 1 && kind != 2) return 0.;
        const double phase = pi * point * n;
        if (kind == 2) {
            // Touch a single point. Modes with nodes there can run for
            // their full natural lifetime.
            const double contact = sin(phase);
            return 3210. * depth * depth * contact * contact;
        }
        // Average the squared displacement over the width of the felt.
        const double width = pi * n * (.026 + .073 * depth);
        const double footprint = .5 - .5 * cos(2. * phase) * sin(width) / width;
        const double rub = span(frequency, 90., 1800.);
        return depth * depth * (9. + (105. + 234. * rub) * footprint);
    }
};

// Each impact excites three modes of a small loose metal ring. Excite
// velocity and read displacement so another hit can add to a ring or damp it.
struct Brass {
    double c = 0., s = 0., x = 0., y = 0., drive = 0.;

    void set(double sr, double hz, double seconds, double volume) {
        const double angle = twoPi * min(hz / sr, .44);
        const double r = exp(-1. / (sr * seconds));
        c = r * cos(angle);
        s = r * sin(angle);
        x = 0.;
        y = 0.;
        drive = volume * (1. - span(hz / sr, .34, .455));
    }

    double advance(double blow) {
        y -= drive * blow;
        const double next = c * x - s * y;
        y = s * x + c * y;
        x = next;
        return x;
    }
};

struct Contact {
    int mode = -1;
    double x = 0., y = 0., weight = 0., arm = 0.;
};

// A bead resting on top of a wire. Its weight takes it back to the
// string between collisions. Position is in metres and time in seconds.
struct Bead {
    Array<Contact, 12> points;
    Brass lip, waist, edge;
    double dt = 0., scale = 0., drop = 0., mass = 0., elasticity = 0.;
    double height = 0., speed = 0., recoil = 0., mobility = 0.;
    double velocityScale = 0., strength = 0.;
    int count = 0, remaining = 0, decay = 0;

    void set(double sr, double root, double velocity, double depth) {
        count = 0;
        dt = 1. / sr;
        drop = 9.81 * dt;
        strength = depth;
        mass = .135 * depth * depth;
        mobility = 0.;
        velocityScale = .36 * max(.052, velocity);
        scale = velocityScale / (twoPi * root);
        elasticity = .79 - .36 * depth;
        height = 0.;
        speed = 0.;
        recoil = 0.;
        remaining = 0;
        decay = roundToInt(sr * .19);
        const double size = exp2(1.1 * (.5 - depth));
        lip.set(sr, size * 2010., .0092, .60);
        waist.set(sr, size * 3575., .006, .44);
        edge.set(sr, size * 6420., .0029, .36);
    }

    int follow(int mode, double ratio, double phase, double shape) {
        if (count == points.size()) return -1;
        Contact& p = points[count];
        p.mode = mode;
        p.x = cos(phase) * shape;
        p.y = sin(phase) * shape;
        p.arm = scale / ratio;
        p.weight = shape * shape;
        mobility += p.weight;
        ++count;
        return count - 1;
    }

    double advance(double bed, double velocity) {
        // The bead falls freely between collisions. A small closing speed
        // leaves it riding the wire, without chatter from the static load.
        height += dt * (speed - .5 * drop);
        speed -= drop;
        recoil = 0.;
        double impulse = 0.;
        if (height <= bed) {
            height = bed;
            const double closing = velocityScale * velocity - speed;
            if (closing > .012) {
                // The bead and the moving point exchange equal and opposite
                // impulses. The squared mode shapes sum to the inverse mass
                // of the wire as seen by a force at this particular point.
                const double jump = (1. + elasticity) * closing / (1. + mass * mobility);
                speed = min(1.4, speed + jump);
                recoil = mass * jump / velocityScale;
                impulse = strength * min(jump, 1.6);
                remaining = decay;
            } else if (closing > 0.) {
                speed = velocity * velocityScale;
            }
        }
        if (remaining == 0) return 0.;
        --remaining;
        return lip.advance(impulse) + waist.advance(impulse) +
               edge.advance(impulse * (.35 + .85 * impulse));
    }
};

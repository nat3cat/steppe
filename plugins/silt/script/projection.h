// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kDelay = 1;

double radius(int i, double hard) {
    // The mean force at full slip stays at 0.88 as the knees coalesce.
    const Array<double, 12> ranks = {.048664, .099199, .181553,  .308827,  .440780,  .614846,
                                     .800142, .990117, 1.181028, 1.435576, 1.745339, 2.713929};
    return lerp(ranks[i], .88, hard);
}

struct Load {
    double x = 0., slope = 0., bend = 0.;
};

// The current load and its two neighbours give position, speed and
// curvature at the same instant. Keep the clock independent of the
// number of steps used to advance the springs.
struct Motion {
    Load old, now;
    double steady = 0.;
    double next = 0., energy = 0., cross = 0., nearby = 0., cosine = 1., blend = 0.;
    void push(double input, double follow) {
        old = now;
        now.x = next;
        next = input;
        const double mean = .5 * (next + old.x);
        now.slope = .5 * (next - old.x);
        now.bend = now.x - mean;
        // An approaching first hit cannot push an unexcited spring.
        if (now.x == 0. && old.x == 0.) {
            now.slope = 0.;
            now.bend = 0.;
        }
        energy += follow * (now.x * now.x - energy);
        cross += follow * (now.x * mean - cross);
        // On a sine, mean = x cos(w) at every phase. Use a ratio of
        // averages so a zero crossing or a quiet tail stays well defined.
        nearby += follow * (mean * mean - nearby);
        const double inverse = 1. / (energy + 1.e-18);
        cosine = clamp((cross + 1.e-18) * inverse, -1., 1.);
        // The mean squared prediction error measures how much of the
        // motion a single rotation misses. Keep broadband attacks local.
        if (cosine >= .96 || cosine <= -.995) {
            steady = 0.;
            blend = 0.;
            return;
        }
        const double error = (nearby - cosine * cross) * inverse;
        // Divide by sin²(w) to express the tolerance in terms of a
        // spread in frequency. Require several ms of consistent motion
        // before trusting a fit, then drop it on the first bad prediction.
        const double single = clamp(1.25 - 2.e5 * error / (1.01 - cosine * cosine), 0., 1.);
        steady = min(single, steady + .25 * follow);
        const double t =
            clamp(min((.96 - cosine) * 20., min((cosine + .995) * 50., steady)), 0., 1.);
        blend = t * t * (3. - 2. * t);
    }
    double interpolate(Load& at, double t) const {
        // A chord between two points on a circular orbit falls inside
        // that circle. Restore the radius, bounding the gain on noise.
        const double scale = sqrt(1. - 2. * t * (1. - t) * (1. - max(-.5, cosine)));
        const double gain = 1. / scale;
        at.x = gain * lerp(old.x, now.x, t);
        at.slope = gain * lerp(old.slope, now.slope, t);
        at.bend = gain * lerp(old.bend, now.bend, t);
        return scale;
    }
};

// Uniform pressure over the excursion rounds the ramp at a stop.
// Only the part inside this neighbourhood differs from the static force.
struct Contact {
    double width = 0., k = 0., x = 0., over = 0., under = 0., travel = 0., hold = 1.;
    void open(const Load& m, double positive, double negative, double grip, double relax) {
        x = m.x;
        over = positive;
        under = negative;
        travel = grip;
        hold = relax;
        width = .91 * sqrt(m.slope * m.slope + 2.25 * m.bend * m.bend);
        k = .25 / max(width, 1.e-16);
    }
    double cap(double gap) const {
        const double t = max(0., width - abs(gap));
        return t * t;
    }
    double step(double r, double held, double& granted) const {
        const double a = x - over * r, b = x + under * r;
        // Round the force alone. Reversals inside the travel of a
        // spring must leave its anchor exactly where it was.
        const double displacement = max(a, min(b, held));
        const double limit = travel * r;
        const double rounded = k * (cap(b - held) - cap(a - held));
        granted = hold * max(-limit, min(limit, displacement));
        return rounded - displacement;
    }
};

// A periodic stroke has a different anchor in each direction. Integrate
// its force against sine and cosine on each half of the circle. The
// first five partials cover the passband for fast motions.
struct Stroke {
    Array<double, 11> terms;
    double level = 0., hardness = 0., bias = 0., memory = 0., retain = 0.;
    void begin(double amplitude, double hard, double lean, double grip, double hold) {
        terms.fill(0.);
        level = amplitude;
        hardness = hard;
        bias = lean;
        memory = grip;
        retain = hold;
    }
    double confidence(double amplitude) const {
        const double diff = abs(amplitude - level);
        const double t = clamp(2. - 12. * diff / (amplitude + level), 0., 1.);
        return t * t * (3. - 2. * t);
    }
    // Integrate by parts. Between the stops the force has unit
    // derivative, elsewhere zero. Only the values of the primitives
    // at those two boundaries and the endpoints of the stroke survive.
    // Slots 0..5 hold pi times DC and the five cosine coefficients,
    // 6..10 hold pi times the sine coefficients.
    void edge(double point, double sign, double turn) {
        const double u = clamp(point, -1., 1.);
        const double v = u * u;
        const double p = sqrt(1. - v);
        const double angle = acos(u);
        const double third = -sign * p * p * p / 3.;
        terms[0] += sign * .5 * (u * angle - p);
        terms[1] += sign * .5 * (u * p - angle);
        terms[2] += third;
        terms[3] += third * u;
        terms[4] += third * (6. * v - 1.) / 5.;
        terms[5] += third * u * (8. * v - 3.) / 5.;
        const double k = sign * turn;
        terms[6] += k * .5 * v;
        terms[7] += k * u * (2. * v / 3. - 1.) / 2.;
        terms[8] += k * v * (v - 1.5) / 3.;
        terms[9] += k * u * ((1.6 * v - 8. / 3.) * v + 1.) / 4.;
        terms[10] += k * v * ((8. * v / 3. - 5.) * v + 2.5) / 5.;
    }
    void half(double q, double bottom, double top, double turn) {
        edge(q + top, 1., turn);
        edge(q - bottom, -1., turn);
        const double lo = clamp(-1. - q, -bottom, top);
        const double hi = clamp(1. - q, -bottom, top);
        terms[0] += .5 * pi * lo;
        const double odd = -turn * (hi + lo);
        const double even = -turn * (hi - lo);
        terms[6] += odd;
        terms[7] += even / 2.;
        terms[8] += odd / 3.;
        terms[9] += even / 4.;
        terms[10] += odd / 5.;
    }
    void add(int layer, bool falling) {
        const double r = radius(layer, hardness) / level;
        const double bottom = r * (1. + bias), top = r * (1. - bias), limit = r * memory;
        if (min(bottom, top) >= 1.) return;
        double down = clamp(1. - top, -limit, limit);
        double up = clamp(bottom - 1., -limit, limit);
        // If both extremes fit between the stops, the anchor can
        // settle at a single point anywhere in their overlap.
        if (up > down) {
            down = clamp(0., down, up);
            up = down;
        }
        if (falling) {
            half(down * retain, bottom, top, -1.);
            terms[1] -= pi;
        } else
            half(up * retain, bottom, top, 1.);
    }
};

struct Orbit {
    Stroke work, previous, next;
    int at = 0, age = 0;
    bool rebuild = false;

    void clear() {
        at = 0;
        age = 0;
    }
    // Fade each partial k from .78 Nyquist to Nyquist. The window
    // endpoints in cosine space are cos(.78 pi/k) and cos(pi/k).
    double window(double x, double edge, double span) const {
        const double u = clamp((x - edge) * span, 0., 1.);
        return u * u * (3. - 2. * u);
    }
    double sample(const Motion& m, double hard, double compliance, double symmetry, double depth,
                  double decay, double loss) {
        const double c = m.cosine;
        const double y = -m.now.slope / sqrt(max(.01, 1. - c * c));
        const double x = m.now.x;
        const double peak = sqrt(x * x + y * y + 1.e-24);
        const double z = x / peak, w = y / peak;
        const double amplitude = peak / compliance;
        // Refit one half of one spring per frame. The current stroke
        // supplies the phase. The cached terms describe the material
        // at one level and are valid only close to that level.
        if (at == 0) {
            const double hold = exp(-.5 * pi * decay / acos(c));
            rebuild = age == 0 || next.hardness != hard || next.bias != symmetry ||
                      next.memory != depth || abs(hold - next.retain) > 1.e-6 ||
                      abs(amplitude - next.level) > 1.e-5 * amplitude;
            if (rebuild) work.begin(amplitude, hard, symmetry, depth, hold);
        }
        if (rebuild) work.add(at / 2, (at & 1) == 0);
        const double t = at / 24.;
        double result = loss;
        if (age > 0) {
            const double weight = m.blend * min(1., age / 12.) *
                                  min(previous.confidence(amplitude), next.confidence(amplitude));
            const double t2 = 2. * z * z - 1., t3 = 2. * z * t2 - z;
            const double t4 = 2. * z * t3 - t2, t5 = 2. * z * t4 - t3;
            const double s2 = 2. * w * z, s3 = 2. * z * s2 - w;
            const double s4 = 2. * z * s3 - s2, s5 = 2. * z * s4 - s3;
            Array<double, 11> k;
            for (int i = 0; i < 11; ++i) k[i] = lerp(previous.terms[i], next.terms[i], t);
            const double out = k[0] + k[1] * z + k[6] * w +
                               (k[2] * t2 + k[7] * s2) * window(c, 0., 2.952134793) +
                               (k[3] * t3 + k[8] * s3) * window(c, .5, 5.418670723) +
                               (k[4] * t4 + k[9] * s4) * window(c, .707106781, 9.005525555) +
                               (k[5] * t5 + k[10] * s5) * window(c, .809016994, 13.647362407);
            result = lerp(loss, out * peak / (12. * pi), weight);
        }
        ++at;
        if (age > 0) age = min(12, age + 1);
        if (at == 24) {
            at = 0;
            if (age > 0)
                previous = next;
            else
                previous = work;
            if (rebuild) next = work;
            if (age == 0) age = 1;
        }
        return result;
    }
};

// Estimate the in-phase part of the spring force over a fast vibration.
// At the top of the band even a third harmonic folds straight back
// into the sound. Keep the pressure-dependent gain of the springs.
struct Friction {
    double contact = 0., live = 0., energy = 0., power = 0., inner = 0., smooth = 0., bias = 0.,
           rest = 0.;
    double sample(const Motion& m, double follow, double local, double bound) {
        const double f = .909 - m.cosine;
        if (f <= 0.) {
            energy = 0.;
            power = 0.;
            live = 0.;
            contact = 0.;
            inner = 0.;
            smooth = 0.;
            bias = 0.;
            rest = 0.;
            return local;
        }
        const double x = m.now.x;
        live += min(1., 8. * follow) * (x * x - live);
        energy += follow * (x * x - energy);
        power += follow * (energy - power);
        inner += follow * (x * local - inner);
        smooth += follow * (inner - smooth);
        // Least-squares gain of the change in force. The slower
        // residual keeps the offset from a displaced rest position.
        const double pressure = x * smooth / (power + 1.e-20);
        const double drift = .09 * follow;
        bias += drift * (local - pressure - bias);
        rest += drift * (bias - rest);
        const double y = pressure + rest;
        // A sharp hit loses the fast envelope before the slower one
        // has built up. Once engaged, allow the level to beat without
        // repeatedly switching in and out of the fit.
        const bool sustained = live > .04 * energy && power > (contact > 0. ? .4 : .8) * energy;
        contact = clamp(contact + (sustained ? .3 : -.28) * follow, 0., 1.);
        // Keep the local response when a sudden rise outruns the fit.
        const double t = clamp(min(min(contact, f * 3.8), 4. - 2. * abs(x + y) / bound), 0., 1.);
        return lerp(local, y, t * t * (3. - 2. * t));
    }
};

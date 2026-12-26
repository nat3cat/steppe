// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kWaves = 51;
constexpr int kHop = 32;
constexpr double kSixtyDb = 6.907755278982137;
double sq(double v) { return v * v; }

// x is displacement times angular frequency. With y the velocity,
// (x*x + y*y)/2 is the stored energy per unit mass. The contact and
// pickup look at different parts of this same moving surface.
struct Wave {
    double x = 0.0, y = 0.0;
    double pitch = 0.0, time = 0.0, radiation = 0.0;
    double place = 0.0, grip = 0.0, skew = 0.0, spread = 0.0;
    double along = 1.0, across = 0.0, driftA = 0.0, driftB = 0.0;
    double pan = 0.0, offset = 0.0, projection = 1.0, rise = 0.0;
    double tangent = 0.0, heel = 0.0, normal = 0.0;
    double slopeA = 0.0, slopeB = 0.0;
    double lip = 0.0, lipMove = 0.0, attenuation = 1.0;
    double c = 0.0, s = 0.0, outgoing = 0.0;

    void rotate(double scale, double dt, double ring) {
        const double q = pitch * scale * dt;
        const double taper = clamp((0.457 - q) * 11.0, 0.0, 1.0);
        outgoing = radiation * taper;
        attenuation = taper;
        const double angle = twoPi * min(q, 0.457);
        const double r = exp(-dt * (kSixtyDb / (ring * time) + (1.0 - taper) * 3100.0));
        s = r * sin(angle);
        c = r * cos(angle);
    }
};

struct Surface {
    Array<Wave, kWaves> waves;
    int count = 0, kind = 0;
    double rate = 48000.0, dt = 0.0, base = 1.0;
    double velocity = 0.0, loading = 0.0, middle = 0.0, side = 0.0;
    double scale = 0.0, span = 0.0, strain = 0.0, buckle = 0.0, lastBend = 0.0;
    double warp = 0.0, twist = 0.0;
    bool bowed = false;
    Contact contact, second;
    double catchLight = 0.0, distance = 0.0, yaw = 0.0;
    bool anchored = false;
    double other = 0.0, weight = 0.0, coupling = 0.0;
    double forceA = 0.0, forceB = 0.0, blow = 0.0;
    Random radiation;

    void pole(double f, double time, double out, double where, double ease) {
        if (count >= kWaves) return;
        Wave& w = waves[count];
        w.x = 0.0;
        w.y = 0.0;
        w.pitch = f;
        w.time = time;
        w.radiation = out;
        w.place = where;
        w.grip = ease;
        w.tangent = 0.0;
        w.normal = 0.0;
        w.heel = 0.0;
        w.slopeA = 0.0;
        w.slopeB = 0.0;
        w.lip = 0.0;
        w.lipMove = 0.0;
        w.skew = radiation.bipolar();
        w.spread = radiation.bipolar();
        const double edge = kind == 0 ? 0.91 : (kind == 1 ? 0.41 : (kind == 2 ? 0.075 : 0.64));
        const double corner = kind == 0 ? 1850.0 : 880.0;
        const double stereo = edge * (0.247 + 0.753 * f * f / (corner * corner + f * f));
        w.pan = w.skew * stereo;
        w.offset = w.spread * stereo;
        w.projection = 1.0;
        w.rise = 0.0;
        w.along = 1.0;
        w.across = 0.0;
        w.driftA = 0.0;
        w.driftB = 0.0;
        ++count;
    }

    // Relative side microphone response at a stable mode. The sine
    // state lags the cosine state by a quarter turn.
    void pickup(int which, double real, double imag) {
        waves[which].pan = real;
        waves[which].offset = -imag;
    }

    void hair() {
        // The hair follows the tangential motion of the rim.
        // A mallet on the bell sees a different set of lobes.
        bowed = true;
        waves[1].grip *= 1.36;
        waves[5].grip *= 1.28;
        waves[7].grip *= 1.03;
        waves[8].grip *= 1.19;
        waves[10].grip *= 1.34;
        waves[11].grip *= 0.22;
        waves[12].grip *= 0.96;
        waves[20].grip *= 1.22;
        waves[28].grip *= 0.69;
        waves[29].grip *= 0.69;
        waves[32].grip *= 1.28;
        waves[44].grip *= 2.42;
        waves[20].radiation *= 1.33;
        waves[4].radiation *= 0.86;
        pole(977.8, 9.53, 0.21, .68, .27);
        pole(775.6, 6.59, 0.46, .177, .44);
        pole(886.3, 5.12, 0.36, .165, .36);
        for (int i = 20; i < count; ++i) {
            waves[i].pan *= 0.32;
            waves[i].offset *= 0.31;
        }
    }

#include "shell.h"
#include "surfaces.h"

    void open(int body, double sr) {
        kind = body;
        rate = sr;
        dt = 1.0 / sr;
        count = 0;
        catchLight = 0.0;
        distance = 0.0;
        yaw = 0.0;
        anchored = false;
        bowed = false;
        radiation.seed(18421 + 41 * body);
        if (kind == 0) bronze();
        if (kind == 1) {
            gong();
            for (int i = 0; i < count; ++i) {
                if (i >= 16) waves[i].radiation *= i < 25 ? 1.73 : 1.36;
            }
        }
        if (kind == 2) hide();
        if (kind == 3) ring();
        velocity = 0.0;
        loading = 0.0;
        middle = 0.0;
        side = 0.0;
        scale = 0.0;
        strain = 0.0;
        buckle = 0.0;
        warp = 0.0;
        twist = 0.0;
        blow = 0.0;
        lastBend = 0.0;
        forceA = 0.0;
        forceB = 0.0;
        second.power = 0.0;
        second.slip = 0.0;
        contact.slip = 0.0;
        contact.power = 0.0;
    }

    void retune(double ratio, double decay) {
        const bool bent = blow > 0.0 && buckle > 0.0;
        if (!bent && ratio == scale && span == decay && buckle == lastBend) return;
        if (bent) deform();
        scale = ratio;
        span = decay;
        lastBend = buckle;
        for (int i = 0; i < count; ++i) {
            const double tuning = bent ? ratio * deflection(i) : ratio;
            waves[i].rotate(tuning, dt, decay);
        }
    }

    void location(double point, double hardness, double breadth, double travel, bool snap,
                  int tool) {
        // The two edges of the ribbon can sit either side of a nodal
        // line. A high mode sees several such lines across this span.
        const double reach = 6.69 - 2.7 * breadth;
        const double tip = 1120.0 + 12200.0 * hardness * hardness;
        const double otherPoint = abs(point - 0.221 * breadth);
        for (int i = 0; i < count; ++i) {
            Wave& w = waves[i];
            const double a = point - w.place, b = otherPoint - w.place;
            const double span = bowed && (i == 0 || i == 13) ? 1.37 * reach : reach;
            const double overlap = 1.0 / sq(1.0 + sq(a * span));
            const double heel = 1.0 / sq(1.0 + sq(b * span));
            const double f = w.pitch * scale;
            // Moving the source changes propagation time as well as
            // which lobe of each mode faces the microphones. Rotate
            // the pickup, leaving the contact and stored energy alone.
            const double lobes = 1.0 + 0.071 * sqrt(w.pitch);
            const double a1 = yaw * lobes;
            const double weight = cos(a1) + 1.34 * w.skew * sin(a1);
            const double delay = twoPi * distance * f / 343.0;
            const double real = weight * cos(delay), imag = weight * sin(delay);
            w.driftA = (real - w.along) * travel;
            w.driftB = (imag - w.across) * travel;
            // The head lands once. The struck surface can keep
            // swinging in front of the microphones for many seconds.
            if (tool == 3 && !snap) continue;
            const double high = 1.0 / (1.0 + sq(f / tip));
            const double ridge = kind == 2 ? 280.0 : (kind == 3 ? 1700.0 : 3100.0);
            const double upward = sq(w.pitch / ridge) / (1.0 + sq(w.pitch / ridge));
            const double passing = w.attenuation;
            double light = w.grip * (0.12 + 0.88 * high) * passing;
            if (tool == 0 && kind == 0) {
                // Increasing the angle of the hair favours the
                // fine corrugations of high bending modes.
                if (w.pitch > 2150.0) light *= 0.69 + 1.34 * sq(hardness);
                if (i == 12) light *= 1.19;
                if (i == 11) light *= 0.81;
                if (i == 0) light *= 1.16;
                if (bowed) {
                    if (i == 13) light *= 1.14 / (1.0 + sq(2.97 * a));
                    if (i >= 20) light *= 0.79 + 0.34 * sq(hardness);
                }
            }
            const double slope = 4.9 + i * 0.531 + 7.16 * w.spread;
            const double u = cos(a * slope);
            const double v = cos(b * slope);
            if (i >= 44 && i < 48)
                light *= 0.63 + (bowed ? 5.7 : 3.91) * catchLight;
            else if (i >= 20 && kind == 0 && tool == 0)
                light *= 1.0 + (bowed ? 2.03 : 1.52) * catchLight;
            if (kind == 2 && tool == 1 && !anchored) {
                const double local = sq(w.pitch / 174.0);
                light *= 0.93 + 0.74 * local / (1.0 + local);
                if (i == 1) light *= 1.88;
                if (i == 0) light *= 1.09;
            }
            double targetA = light * u * (0.026 + 0.974 * overlap);
            double targetB = light * v * (0.026 + 0.974 * heel);
            if (anchored && tool < 2) {
                // On the keyboard, bias the ribbon towards the first
                // mode. Moving the hand can still bring out harmonics.
                if (i == 0) {
                    targetA = light * (0.81 + 0.28 * overlap);
                    targetB = light * (0.67 + 0.295 * heel);
                } else {
                    targetA *= 0.73;
                    targetB *= 0.73;
                }
            }
            if (bowed) {
                // The inner edge of a wide ribbon reaches across
                // the nodal line before the leading edge.
                if (i == 1 || i == 5) targetB *= 1.17;
                if (i == 13) targetB *= 0.82;
            }
            w.normal = u * high * passing;
            // The edge of the scraper prefers short waves. The tip of
            // a mallet transfers most of its momentum to longer ones.
            double colour = 1.0;
            if (tool == 2) colour = kind == 0 ? 0.19 + 1.72 * upward : 1.0 + 0.16 * upward;
            if (tool == 2 && kind == 1) {
                colour = (i == 0 ? 1.01 : 1.0) + 2.31 * upward;
                if (i == 0 || i == 2 || i == 3) colour /= 0.51 + 0.49 * abs(u);
                if (i == 2 || i == 3) colour *= 1.42;
                if (i == 7) colour *= 0.76;
                if (i == 0) colour *= 0.31;
                if (i >= 8 && i <= 16) colour *= 0.78;
            }
            if (tool == 3 && kind == 3) {
                if (i == 0)
                    colour = 1.06 / (0.32 + 0.68 * abs(u));
                else if (i == 1)
                    colour = 1.64 / (0.23 + 0.77 * abs(u));
                else if (i == 9)
                    colour = 0.29;
                else
                    colour = (i == 2 || i == 4) ? 1.27 : 0.579;
            }
            if (tool == 3 && kind == 0) {
                // The short-lived bell modes radiate a bright attack.
                // The cymbal then settles to a small cluster near 906 Hz.
                const double bell = i == 9 ? 1.19 : 0.35;
                const double highBell = (0.64 + 1.38 * hardness) * max(0.0, 1.0 - 0.177 * w.time);
                colour = lerp(bell, highBell, clamp(2.1 * upward, 0.0, 1.0));
                if (i == 0 || i == 1 || i == 2 || i == 4 || i == 6 || i == 7 || i == 8)
                    colour *= 0.31;
                if (i == 9 || i == 10 || i == 12 || i == 15 || i >= 40) colour *= 1.62;
                if (i == 3) colour *= 0.43;
                if (i >= 44) colour *= 0.29;
                if (i == 9) colour *= 0.93;
                if (i == 10 || i == 12 || i == 15 || i == 41) colour *= 1.32;
                if (i == 30) colour *= 0.55;
            }
            if (tool == 3 && kind == 1) colour = hammer(i, hardness, abs(u));
            double lip = w.normal * colour;
            if (anchored && tool >= 2 && i == 0) lip = passing * (kind == 0 ? 2.19 : 1.78);
            if (snap) {
                w.tangent = targetA;
                w.heel = targetB;
                w.lip = lip;
            }
            w.slopeA = (targetA - w.tangent) * travel;
            w.slopeB = (targetB - w.heel) * travel;
            w.lipMove = (lip - w.lip) * travel;
        }
    }

    void step(double tap) {
        double u = 0.0, v = 0.0, aa = 0.0, ab = 0.0, bb = 0.0;
        double mid = 0.0, stereo = 0.0;
        for (int i = 0; i < count; ++i) {
            Wave& w = waves[i];
            const double launch = w.y + forceA * w.tangent + forceB * w.heel + tap * w.lip;
            const double x = w.x * w.c + launch * w.s;
            const double y = launch * w.c - w.x * w.s;
            w.x = x;
            w.y = y;
            w.tangent += w.slopeA;
            w.heel += w.slopeB;
            w.lip += w.lipMove;
            u += y * w.tangent;
            v += y * w.heel;
            aa += w.tangent * w.tangent;
            bb += w.heel * w.heel;
            ab += w.tangent * w.heel;
            w.projection += w.rise * (1.0 - w.projection);
            const double rad = w.outgoing * sq(w.projection);
            w.along += w.driftA;
            w.across += w.driftB;
            const double forward = w.along * y + w.across * x;
            const double lag = w.along * x - w.across * y;
            mid += forward * rad;
            stereo += rad * (w.pan * forward + w.offset * lag);
        }
        velocity = u;
        other = v;
        loading = aa;
        weight = bb;
        coupling = ab;
        middle = mid;
        side = stereo;
        forceA = 0.0;
        forceB = 0.0;
    }

    double energy() const {
        double e = 0.0;
        for (int i = 0; i < count; ++i) e += sq(waves[i].x) + sq(waves[i].y);
        return e;
    }

    // If B is near twice the frequency of A, A squared turns at
    // about the rate of B. More generally the difference B - A
    // can be a third wave. Use its phase to rotate the two
    // complex amplitudes into one another. This Cayley rotation keeps
    // |A|² + |B|² unchanged even on a large or highly detuned stroke.
    void exchange(int low, int high, int carrier, double amount) {
        Wave& a = waves[low];
        Wave& b = waves[high];
        const double r = 0.5 * dt * amount * a.attenuation * b.attenuation;
        const double x = r * waves[carrier].x, y = r * waves[carrier].y;
        const double u = x * x + y * y;
        const double k = 2.0 / (1.0 + u);
        const double ax = k * (x * b.x + y * b.y - u * a.x);
        const double ay = k * (x * b.y - y * b.x - u * a.y);
        const double bx = k * (y * a.y - x * a.x - u * b.x);
        const double by = k * (-x * a.y - y * a.x - u * b.y);
        a.x += ax;
        a.y += ay;
        b.x += bx;
        b.y += by;
        // The following friction calculation must see the transfer too.
        velocity += ay * a.tangent + by * b.tangent;
        other += ay * a.heel + by * b.heel;
    }

    void flex(double stress) {
        if (stress <= 0.0) return;
        if (kind == 0) {
            exchange(2, 4, 2, 32.0 * stress);
            exchange(14, 0, 14, 7.4 * stress);
            exchange(3, 6, 3, 8.7 * stress);
            exchange(15, 9, 15, 7.6 * stress);
            if (bowed) {
                exchange(1, 7, 3, 48.6 * stress);
                // Energy in the third harmonic of 652 Hz can
                // descend two octaves and wake the 488 Hz mode.
                exchange(4, 48, 2, 15.6 * stress);
                exchange(48, 20, 48, 54.5 * stress);
                exchange(5, 48, 5, 87.0 * stress);
                exchange(12, 49, 13, 19.4 * stress);
                exchange(13, 50, 13, 18.2 * stress);
                exchange(4, 19, 4, 21.8 * stress);
                exchange(19, 20, 4, 27.7 * stress);
                exchange(20, 34, 20, 36.2 * stress);
                exchange(44, 47, 45, 42.6 * stress);
                exchange(5, 8, 3, 19.7 * stress);
            }
        } else if (kind == 1) {
            exchange(0, 1, 0, 2.36 * stress);
            exchange(4, 12, 4, 1.1 * stress);
            // Three-wave interactions. At large excursions the
            // difference tone of two modes pumps a third. In this
            // cascade, 416 + 1119 = 1535 Hz is almost exact.
            if (strain > 0.0001) {
                const double drive = stress * strain;
                exchange(7, 20, 17, 376.0 * drive);
                exchange(5, 12, 4, 497.0 * drive);
                exchange(6, 9, 0, 763.0 * drive);
                exchange(10, 11, 0, (blow > 0.0 ? 327.0 : 611.0) * drive);
                if (blow > 0.0) {
                    exchange(14, 45, 3, 397.0 * drive);
                    exchange(12, 42, 3, 541.0 * drive);
                    exchange(44, 14, 0, 691.0 * drive);
                    exchange(46, 18, 4, 624.0 * drive);
                }
                exchange(9, 14, 5, 813.0 * drive);
                exchange(12, 16, 2, 552.0 * drive);
                exchange(16, 17, 5, 434.0 * drive);
                exchange(13, 17, 9, 438.0 * drive);
                exchange(17, 20, 7, 529.0 * drive);
                exchange(17, 21, 14, 751.0 * drive);
                exchange(21, 26, 18, 511.0 * drive);
                exchange(21, 22, 3, 447.0 * drive);
                exchange(22, 25, 16, 514.0 * drive);
            }
        } else if (kind == 2) {
            exchange(0, 10, 0, 12.4 * stress);
            exchange(3, 8, 3, 13.7 * stress);
            exchange(7, 15, 7, 7.9 * stress);
            exchange(5, 12, 5, 35.0 * stress);
            exchange(2, 6, 2, 23.6 * stress);
            exchange(4, 11, 4, 29.1 * stress);
            exchange(3, 10, 4, 35.0 * stress);
            exchange(3, 13, 8, 38.0 * stress);
            exchange(10, 16, 7, 42.0 * stress);
            exchange(5, 25, 12, 61.0 * stress);
            exchange(12, 24, 25, 82.0 * stress);
        } else {
            exchange(0, 1, 0, 8.3 * stress);
        }
    }

    void slide(double speed, double roll, double loadA, double loadB, double friction, double knee,
               double softness) {
        // The second patch already feels the impulse from the first.
        // Reading both from the undisturbed plate would count part of
        // the same momentum twice where the bow spans a single lobe.
        forceA = dt * contact.force(speed - velocity, softness + 0.5 * dt * loading, loadA,
                                    friction, knee);
        forceB = dt * second.force(roll - other - forceA * coupling, softness + 0.5 * dt * weight,
                                   loadB, friction, knee);
    }
};

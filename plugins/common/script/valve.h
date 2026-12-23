// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Integrate the valve over the triangle spanned by three successive
// inputs. At fixed radius r the curvature is r*u*(1+.5/(1+u^2))/sqrt(1+u^2).
// Twice the second divided difference of G gives this average,
// where G(x)=.75*r^2*x*(sqrt(1+u^2)-1), u=x/(1.5*r). The linear
// limit is (x+y+z)/3. Its delay is one sample.
struct Valve {
    double old = 0., older = 0.;
    double grad(double a, double b, double ra, double rb, double u, double v, double s,
                double t) const {
        // For two points on one branch, factor out (a-b) analytically.
        if (ra == rb) return ra * ra * (u * u / (1. + s) + v * (u + v) / (s + t));
        return (ra * ra * a * u * u / (1. + s) - rb * rb * b * v * v / (1. + t)) / (a - b);
    }
    double step(double z, double bias) {
        const double x = older, y = old;
        older = y;
        old = z;
        const double a = x < 0. ? 1. + bias : 1. - bias;
        const double b = y < 0. ? 1. + bias : 1. - bias;
        const double c = z < 0. ? 1. + bias : 1. - bias;
        const double u = x / (1.5 * a), v = y / (1.5 * b), w = z / (1.5 * c);
        const double s = sqrt(1. + u * u), t = sqrt(1. + v * v), h = sqrt(1. + w * w);
        if (a == b && a == c) {
            // Since s(u)^2 = 1 + u^2, (s0+s2) * s[0,1,2] +
            // s[0,1]*s[1,2] = 1. Neither division is by a difference.
            const double d = (u + v) / (s + t), e = (v + w) / (t + h);
            return a * (d + w * (1. - d * e) / (s + h));
        }
        // The divided difference is symmetric in its arguments. Put
        // the two most distant inputs on the outside.
        const double xy = abs(x - y), yz = abs(y - z), xz = abs(x - z);
        if (xz >= xy && xz >= yz)
            return 1.5 * (grad(x, y, a, b, u, v, s, t) - grad(y, z, b, c, v, w, t, h)) / (x - z);
        if (xy >= yz)
            return 1.5 * (grad(x, z, a, c, u, w, s, h) - grad(z, y, c, b, w, v, h, t)) / (x - y);
        return 1.5 * (grad(y, x, b, a, v, u, t, s) - grad(x, z, a, c, u, w, s, h)) / (y - z);
    }
};

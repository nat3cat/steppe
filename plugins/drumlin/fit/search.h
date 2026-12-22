// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The search over the free fields.
#pragma once

#include "seed.h"

namespace {

// Eigen decomposition of a symmetric matrix (Jacobi rotations): a = v diag(d) v'.
void eigen(std::vector<double> a, int n, std::vector<double>& d, std::vector<double>& v) {
    v.assign(static_cast<size_t>(n) * n, 0.0);
    for (int i = 0; i < n; ++i) v[i * n + i] = 1.0;
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0.0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j) off += a[i * n + j] * a[i * n + j];
        if (off < 1e-22) break;
        for (int p = 0; p < n; ++p)
            for (int q = p + 1; q < n; ++q) {
                const double apq = a[p * n + q];
                if (std::abs(apq) < 1e-30) continue;
                const double theta = (a[q * n + q] - a[p * n + p]) / (2.0 * apq);
                const double t =
                    (theta >= 0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
                const double cs = 1.0 / std::sqrt(t * t + 1.0), sn = t * cs;
                for (int k = 0; k < n; ++k) {
                    const double akp = a[k * n + p], akq = a[k * n + q];
                    a[k * n + p] = cs * akp - sn * akq;
                    a[k * n + q] = sn * akp + cs * akq;
                }
                for (int k = 0; k < n; ++k) {
                    const double apk = a[p * n + k], aqk = a[q * n + k];
                    a[p * n + k] = cs * apk - sn * aqk;
                    a[q * n + k] = sn * apk + cs * aqk;
                }
                for (int k = 0; k < n; ++k) {
                    const double vkp = v[k * n + p], vkq = v[k * n + q];
                    v[k * n + p] = cs * vkp - sn * vkq;
                    v[k * n + q] = sn * vkp + cs * vkq;
                }
            }
    }
    d.resize(n);
    for (int i = 0; i < n; ++i) d[i] = a[i * n + i];
}

double reflect(double u) {
    u = std::fmod(std::abs(u), 2.0);
    return u > 1.0 ? 2.0 - u : u;
}

struct Fitted {
    std::vector<double> u;
    double score = 1e300;
};

Fitted cmaes(const Problem& p, std::vector<double> mean, double sigma, int evals, unsigned seedOf,
             int threads) {
    const int n = static_cast<int>(mean.size());
    const int lambda = std::max(16, 4 + static_cast<int>(3.0 * std::log(n))) * 2;
    const int mu = lambda / 2;
    std::vector<double> w(mu);
    double wsum = 0.0, w2 = 0.0;
    for (int i = 0; i < mu; ++i) {
        w[i] = std::log(mu + 0.5) - std::log(i + 1.0);
        wsum += w[i];
    }
    for (double& x : w) {
        x /= wsum;
        w2 += x * x;
    }
    const double mueff = 1.0 / w2;
    const double cc = (4.0 + mueff / n) / (n + 4.0 + 2.0 * mueff / n);
    const double cs = (mueff + 2.0) / (n + mueff + 5.0);
    const double c1 = 2.0 / ((n + 1.3) * (n + 1.3) + mueff);
    const double cmu =
        std::min(1.0 - c1, 2.0 * (mueff - 2.0 + 1.0 / mueff) / ((n + 2.0) * (n + 2.0) + mueff));
    const double damps = 1.0 + 2.0 * std::max(0.0, std::sqrt((mueff - 1.0) / (n + 1.0)) - 1.0) + cs;
    const double chiN = std::sqrt(n) * (1.0 - 1.0 / (4.0 * n) + 1.0 / (21.0 * n * n));
    std::vector<double> pc(n, 0.0), ps(n, 0.0), C(static_cast<size_t>(n) * n, 0.0), B, Dg(n, 1.0);
    for (int i = 0; i < n; ++i) C[i * n + i] = 1.0;
    eigen(C, n, Dg, B);
    for (double& x : Dg) x = std::sqrt(std::max(x, 1e-30));
    std::mt19937_64 rng(seedOf);
    std::normal_distribution<double> gauss;
    std::vector<Context> contexts(threads);
    Fitted best;
    int done = 0, generation = 0, eigenAt = 0;
    std::vector<std::vector<double>> z(lambda, std::vector<double>(n)),
        y(lambda, std::vector<double>(n)), x(lambda, std::vector<double>(n));
    std::vector<double> f(lambda);
    while (done < evals) {
        for (int k = 0; k < lambda; ++k) {
            for (int i = 0; i < n; ++i) z[k][i] = gauss(rng);
            for (int i = 0; i < n; ++i) {
                double s = 0.0;
                for (int j = 0; j < n; ++j) s += B[i * n + j] * Dg[j] * z[k][j];
                y[k][i] = s;
                x[k][i] = reflect(mean[i] + sigma * s);
            }
        }
        parallel(lambda, threads, [&](int k, int t) {
            E::Kit kit = kitAt(*p.spec, x[k]);
            f[k] = evaluate(p, kit, contexts[t]).cost;
        });
        done += lambda;
        ++generation;
        std::vector<int> order(lambda);
        for (int k = 0; k < lambda; ++k) order[k] = k;
        std::sort(order.begin(), order.end(), [&](int a, int b) { return f[a] < f[b]; });
        if (f[order[0]] < best.score) {
            best.score = f[order[0]];
            best.u = x[order[0]];
        }
        // The new mean from the best half, through the reflected points.
        std::vector<double> old = mean, yw(n, 0.0);
        for (int i = 0; i < n; ++i) {
            double mm = 0.0;
            for (int k = 0; k < mu; ++k) mm += w[k] * x[order[k]][i];
            mean[i] = mm;
            yw[i] = (mean[i] - old[i]) / sigma;
        }
        std::vector<double> tmp(n), cinv(n);
        for (int j = 0; j < n; ++j) {
            double s = 0.0;
            for (int i = 0; i < n; ++i) s += B[i * n + j] * yw[i];
            tmp[j] = s / Dg[j];
        }
        for (int i = 0; i < n; ++i) {
            double s = 0.0;
            for (int j = 0; j < n; ++j) s += B[i * n + j] * tmp[j];
            cinv[i] = s;
        }
        double psn = 0.0;
        for (int i = 0; i < n; ++i) {
            ps[i] = (1.0 - cs) * ps[i] + std::sqrt(cs * (2.0 - cs) * mueff) * cinv[i];
            psn += ps[i] * ps[i];
        }
        psn = std::sqrt(psn);
        const bool hsig = psn / std::sqrt(1.0 - std::pow(1.0 - cs, 2.0 * generation)) / chiN <
                          1.4 + 2.0 / (n + 1.0);
        for (int i = 0; i < n; ++i)
            pc[i] = (1.0 - cc) * pc[i] + (hsig ? std::sqrt(cc * (2.0 - cc) * mueff) * yw[i] : 0.0);
        for (int i = 0; i < n; ++i)
            for (int j = 0; j <= i; ++j) {
                double rmu = 0.0;
                for (int k = 0; k < mu; ++k) {
                    const double yi = (x[order[k]][i] - old[i]) / sigma,
                                 yj = (x[order[k]][j] - old[j]) / sigma;
                    rmu += w[k] * yi * yj;
                }
                const double v =
                    (1.0 - c1 - cmu) * C[i * n + j] +
                    c1 * (pc[i] * pc[j] + (hsig ? 0.0 : cc * (2.0 - cc) * C[i * n + j])) +
                    cmu * rmu;
                C[i * n + j] = v;
                C[j * n + i] = v;
            }
        sigma *= std::exp((cs / damps) * (psn / chiN - 1.0));
        sigma = std::min(sigma, 0.5);
        if (done - eigenAt > lambda / (c1 + cmu) / n / 10.0) {
            eigenAt = done;
            eigen(C, n, Dg, B);
            for (double& v : Dg) v = std::sqrt(std::max(v, 1e-20));
        }
        if (generation % 20 == 0 || done >= evals)
            std::fprintf(stderr, "  %6d evals  best %.4f  gen best %.4f  sigma %.4f\n", done,
                         best.score, f[order[0]], sigma);
        if (sigma < 1e-5) break;
    }
    return best;
}

}  // namespace

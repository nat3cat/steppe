// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A cumulative power distribution with fixed depth. At ten insertions
// per second the running gates can still change at the end of a long mix.
// Clear by generation so even the first frame after Reset is bounded.
struct Distribution {
    Array<double, 8192> power, count;
    Array<int, 8192> generation;
    int current = 1;
    void clear() {
        if (current >= 2147483646) {
            generation.fill(0);
            current = 1;
        } else
            ++current;
    }
    double weight(int i) const { return generation[i] == current ? count[i] : 0.0; }
    double sum(int i) const { return generation[i] == current ? power[i] : 0.0; }
    void add(double level, double energy) {
        if (level < -70.0) return;
        int i = 4096 + clamp(floorToInt((level + 70.0) * 40.0), 0, 4095);
        for (int j = 0; j < 13; ++j) {
            if (generation[i] != current) {
                generation[i] = current;
                count[i] = 0.0;
                power[i] = 0.0;
            }
            count[i] += 1.0;
            power[i] += energy;
            i = i >> 1;
        }
    }
    // Sum the subtrees to the right of the boundary. Resolve a partly
    // covered 0.025 LU cell by its actual mean energy.
    double above(double boundary, double& energy) const {
        if (boundary <= -70.0) {
            energy = sum(1);
            return weight(1);
        }
        int i = 4096 + clamp(floorToInt((boundary + 70.0) * 40.0), 0, 4095);
        double n = weight(i);
        energy = sum(i);
        if (n > 0.0 && lufs(energy / n) < boundary) {
            n = 0.0;
            energy = 0.0;
        }
        for (int j = 0; j < 12; ++j) {
            if ((i & 1) == 0) {
                n += weight(i + 1);
                energy += sum(i + 1);
            }
            i = i >> 1;
        }
        return n;
    }
    double level(double below) const {
        const double n = weight(1);
        if (n <= 0.0) return -120.0;
        return max(-70.0, lufs(sum(1) / n) - below);
    }
    double integrated() const {
        double energy = 0.0;
        const double n = above(level(10.0), energy);
        return n > 0.0 ? lufs(energy / n) : -120.0;
    }
    double rank(double order) const {
        int node = 1;
        for (int j = 0; j < 12; ++j) {
            node *= 2;
            const double n = weight(node);
            if (order > n) {
                order -= n;
                ++node;
            }
        }
        return lufs(sum(node) / max(1.0, weight(node)));
    }
    double spread() const {
        double energy = 0.0;
        const double n = above(level(20.0), energy);
        if (n < 2.0) return 0.0;
        const double start = weight(1) - n;
        // Nearest observations, counting the first from zero.
        const double hi = start + 1.0 + floor((n - 1.0) * .95 + .5);
        const double lo = start + 1.0 + floor((n - 1.0) * .10 + .5);
        return max(0.0, rank(hi) - rank(lo));
    }
};

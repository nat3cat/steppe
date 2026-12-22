// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Lvalues : Effect {
    static constexpr Info info = {.name = "Lvalues", .id = "com.example.lvalues"};

    struct Pair {
        double a = 0.0, b = 0.0;
    };

    double defaultValue(const double& value = 0.5) { return value; }

    void process(Block& io) {
        Array<int, 4> a;
        int i = 1;
        a[++i] = 7;
        io[0][0] = a[2];
        i = 0;
        (a[++i] = 1) = 2;
        io[0][1] = i;
        io[0][2] = a[1];
        i = 0;
        (++a[++i]) = 4;
        io[0][3] = i;
        io[0][4] = a[1];
        double x = 1.0;
        double y = 2.0;
        (io.frames > 0 ? x : y) = 3.0;
        io[0][5] = x;
        int n = 7;
        int& r = (n = 8);
        r = 9;
        io[0][6] = n;
        const double& d = n;
        n = 10;
        io[0][7] = d;
        i = 0;
        a[++i] += 3;
        io[0][8] = a[1];
        io[0][9] = defaultValue();
        Array<Array<int, 2>, 2> nested;
        int row = 0;
        int width = nested[row++].size() + 1;
        io[0][10] = row;
        io[0][11] = width;
        // A step runs for its effects, a struct's copy included.
        Pair from;
        Pair to;
        from.b = 5.0;
        for (int k = 0; k < 2; to = from, ++k) from.a += 1.0;
        io[0][12] = to.a;
        io[0][13] = to.b;
    }
};

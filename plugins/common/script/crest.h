// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Sliding maximum of a nonnegative signal in constant worst-case time.
// A window of 2b or 2b+1 frames always spans a complete middle block of b.
// While appending to the newest block, build one suffix maximum from the
// other end of the middle one. By the time we need a suffix it is ready.
struct Crest {
    Buffer<double> values;
    int width = 1, block = 1, oldest = 0, middle = 1, newest = 2, at = 0;
    double leading = 0.0, whole = 0.0, trailing = 0.0;

    void prepare(int frames) {
        width = max(1, frames);
        block = max(1, idiv(width, 2));
        values.resize(3 * block);
        values.fill(0.0);
        oldest = 0;
        middle = block;
        newest = 2 * block;
        at = 0;
        leading = 0.0;
        whole = 0.0;
        trailing = 0.0;
    }
    double push(double x) {
        if (width == 1) return x;
        values[newest + at] = x;
        leading = max(leading, x);
        const int backwards = middle + block - 1 - at;
        trailing = max(trailing, values[backwards]);
        values[backwards] = trailing;
        ++at;
        const int count = width - block - at;
        double result = max(leading, whole);
        if (count > 0) result = max(result, values[oldest + block - count]);
        if (at == block) {
            const int freeBlock = oldest;
            oldest = middle;
            middle = newest;
            newest = freeBlock;
            whole = leading;
            leading = 0.0;
            trailing = 0.0;
            at = 0;
        }
        return result;
    }
};

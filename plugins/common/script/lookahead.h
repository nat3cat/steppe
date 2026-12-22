// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What a gain computer that looks ahead is made of: the highest of the last
// values, a moving average and a delay of whole samples. Included in a
// script's namespace.

// The largest of the last `hold` values, for a hold that changes as it
// goes: a monotonic queue, its times and values in rings.
struct PeakHold {
    Buffer<double> value;
    Buffer<int> time;
    int size = 1, head = 0, tail = 0, clock = 0;

    void prepare(int n) {
        size = max(2, n);
        value.resize(size);
        time.resize(size);
        clear();
    }
    void clear() {
        value.fill(0.0);
        time.fill(0);
        head = 0;
        tail = 0;
        clock = 0;
    }
    double push(double x, int hold) {
        while (head != tail && clock - time[head] >= hold) head = head + 1 == size ? 0 : head + 1;
        while (head != tail) {
            const int back = tail == 0 ? size - 1 : tail - 1;
            if (value[back] > x) break;
            tail = back;
        }
        value[tail] = x;
        time[tail] = clock;
        tail = tail + 1 == size ? 0 : tail + 1;
        clock += 1;
        return value[head];
    }
};

// A moving average over the last `length` values: one box of a cascade.
struct Box {
    Buffer<double> ring;
    int length = 1;
    int at = 0;
    int age = 0;
    double sum = 0.0;

    void prepare(int n) {
        ring.resize(max(1, n));
        length = max(1, n);
        clear();
    }
    void clear() {
        ring.fill(0.0);
        at = 0;
        age = 0;
        sum = 0.0;
    }
    double step(double x) {
        sum += x - ring[at];
        ring[at] = x;
        at = at + 1 == length ? 0 : at + 1;
        // Now and then, the sum afresh, so rounding never builds up.
        age += 1;
        if (age >= 65536) {
            age = 0;
            sum = 0.0;
            for (int k = 0; k < length; ++k) sum += ring[k];
        }
        return sum / length;
    }
};

// The last n samples: no delay here falls between two, so it needs none of
// DelayLine's interpolation.
struct SampleDelay {
    Buffer<double> ring;
    int size = 1, at = 0;

    void prepare(int n) {
        size = max(1, n + 1);
        ring.resize(size);
        clear();
    }
    void clear() {
        ring.fill(0.0);
        at = 0;
    }
    void push(double x) {
        at = at + 1 == size ? 0 : at + 1;
        ring[at] = x;
    }
    // The sample `delay` before the last one pushed.
    double read(int delay) const {
        const int i = at - delay;
        return ring[i < 0 ? i + size : i];
    }
    // Pushes x; the sample n before it.
    double step(double x) {
        push(x);
        return ring[at + 1 == size ? 0 : at + 1];
    }
};

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Every Fft method, valid and invalid uses alike, writing what it reads to
// the output, so the JIT, the interpreter and C++ can be compared value for
// value and refusal for refusal.
struct FftSurface : Effect {
    static constexpr Info info = {.name = "Fft surface", .id = "com.example.fft-surface"};
    Fft a;
    Fft b;
    Fft narrow;
    Fft never;    // not prepared
    Fft refused;  // asked for a size that is not a power of two
    Array<Fft, 1> held;
    int size = 1000;  // not constant, so the compiler cannot refuse it
    int at = 0;

    void put(Block& io, double x) {
        io[0][at] = x;
        at += 1;
    }

    void prepare() {
        a.prepare(64);
        b.prepare(64);
        narrow.prepare(16);
        refused.prepare(size);
        held[0].prepare(32);
    }

    void process(Block& io) {
        at = 0;
        put(io, a.size());
        put(io, a.bins());
        put(io, a.binHz(3));
        put(io, refused.size());
        put(io, never.bins());
        // A sine on bin 5 and a constant.
        for (int n = 0; n < a.size(); ++n) a.setSample(n, 0.25 + sin(twoPi * 5.0 * n / a.size()));
        put(io, a.energy());
        a.forward();
        put(io, a.real(0));
        put(io, a.magnitude(5));
        put(io, a.phase(5));
        put(io, a.imag(5));
        put(io, a.peakBin());
        // A delta at 3 in b: multiplying delays a's frame by 3, circularly.
        b.clear();
        b.setSample(3, 1.0);
        b.forward();
        a.multiply(b);
        a.inverse();
        put(io, a.sample(3));
        put(io, a.sample(13));
        // Correlating b with itself: everything at lag 0.
        b.multiplyConjugate(b);
        b.inverse();
        put(io, b.sample(0));
        put(io, b.sample(1));
        // Windows, bin edits, copies.
        b.clear();
        for (int n = 0; n < b.size(); ++n) b.setSample(n, 1.0);
        b.applyWindow(Fft::Window::Blackman);
        put(io, b.sample(16));
        b.applyWindow(Fft::Window::Hamming);
        put(io, b.sample(32));
        b.applyWindow(Fft::Window::Hann);
        put(io, b.sample(8));
        b.forward();
        b.setPolar(2, 3.0, 0.5);
        b.set(4, -1.0, 2.0);
        b.scale(4, 0.5);
        b.scaleAll(2.0);
        put(io, b.real(2));
        put(io, b.imag(4));
        a.copyFrom(b);
        put(io, a.imag(4));
        put(io, held[0].bins());
        // Invalid uses: each refused, read as zero, reported.
        put(io, a.sample(64));
        put(io, a.real(33));
        put(io, a.magnitude(-1));
        a.set(40, 1.0, 1.0);
        a.multiply(narrow);
        a.copyFrom(narrow);
        put(io, a.imag(4));
        never.forward();
        never.inverse();
        put(io, never.peakBin());
        put(io, never.energy());
        put(io, held[3].size());
    }
};

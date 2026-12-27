// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Filtering in the frequency domain with a prepared Fft, framed by hand:
// every hop the newest 1024 samples are windowed, transformed, changed and
// transformed back, and the frames overlap and add into the output. Band
// keeps the bins between Low and High (a brick-wall band-pass no ordinary
// filter can match); Peak keeps only the loudest bin in that band and its
// neighbours, pulling the strongest tone out of a mix.
enum class Keep { Band, Peak };

struct Brickwall : Effect {
    static constexpr Info info = {
        .name = "Brickwall", .id = "com.example.brickwall", .vendor = "Example", .tail = 1024};

    Param keep = choice("Keep", {"Band", "Peak"}, 0);
    Param low = frequency("Low", 20, 20000, 200).help("Bins below this go.");
    Param high = frequency("High", 20, 20000, 4000).help("Bins above this go.");
    Param level = decibels("Level", -24, 12, 0).smoothed(20).help("The filtered signal's level.");
    Param mix = percent("Mix", 100).smoothed(20);

    static constexpr int kSize = 1024;
    static constexpr int kHop = 256;  // four frames over each sample
    static constexpr int kMask = kSize - 1;
    // A Hann window on the way in and again on the way out, four frames
    // deep, sums to 1.5 at every sample.
    static constexpr double kOverlapGain = 1.0 / 1.5;

    Array<Fft, 2> fft;
    Array<Buffer<double>, 2> input;   // the newest kSize samples, a ring
    Array<Buffer<double>, 2> output;  // frames added up, read as they fall due
    Array<DelayLine, 2> dry;
    int position = 0;
    int untilFrame = kHop;
    Keep mode = Keep::Band;

    void prepare() {
        for (int c = 0; c < 2; ++c) {
            fft[c].prepare(kSize);
            input[c].resize(kSize);
            output[c].resize(kSize);
            dry[c].prepare(kSize);
        }
        // A sample enters a frame as it arrives and leaves kSize samples later.
        setLatency(kSize);
    }

    void update() { mode = static_cast<Keep>(keep.index()); }

    // One channel's frame: the ring, oldest first, through the transform
    // and back into the output ring, starting at the next sample out.
    void frame(int c) {
        Fft& f = fft[c];
        for (int n = 0; n < kSize; ++n) f.setSample(n, input[c][(position + n) & kMask]);
        f.applyWindow(Fft::Window::Hann);
        f.forward();
        int centre = -1;
        if (mode == Keep::Peak) {
            // The loudest bin inside the band, found after clearing the rest.
            for (int k = 0; k < f.bins(); ++k)
                if (f.binHz(k) < low || f.binHz(k) > high) f.set(k, 0.0, 0.0);
            centre = f.peakBin();
        }
        for (int k = 0; k < f.bins(); ++k) {
            const bool inBand = f.binHz(k) >= low && f.binHz(k) <= high;
            const bool kept = mode == Keep::Band ? inBand : abs(k - centre) <= 2;
            f.scale(k, kept ? kOverlapGain : 0.0);
        }
        f.inverse();
        f.applyWindow(Fft::Window::Hann);
        for (int n = 0; n < kSize; ++n) output[c][(position + n) & kMask] += f.sample(n);
    }

    void process(Block& io) {
        // Where the frames begin goes on while the host lets the plugin rest.
        untilFrame = kHop - wrap(kHop - untilFrame + toInt(fmod(io.slept, kHop)), kHop);
        for (int i = 0; i < io.frames; ++i) {
            for (int c = 0; c < io.channels && c < 2; ++c) {
                const double x = io[c][i];
                input[c][position] = x;
                dry[c].push(x);
                const double wet = output[c][position];
                output[c][position] = 0.0;
                io[c][i] = lerp(dry[c].read(kSize), wet * dbToGain(level.at(i)), mix.at(i));
            }
            position = (position + 1) & kMask;
            if (--untilFrame == 0) {
                untilFrame = kHop;
                for (int c = 0; c < io.channels && c < 2; ++c) frame(c);
            }
        }
    }
};

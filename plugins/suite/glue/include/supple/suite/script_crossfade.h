// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Two builds of a script meeting along a linear fade of 10 ms
// (script_processor.h): the old one plays into buffers of its own.
#pragma once

#include <algorithm>
#include <vector>

#include "core/ProcessorBase.h"

namespace supple::suite {

class Crossfade {
  public:
    // Main thread.
    void prepare(const ProcessSetup& setup, size_t auxiliaries) {
        const auto channels = static_cast<size_t>(std::max(setup.channels, 0));
        const auto frames = static_cast<size_t>(std::max(setup.maxBlockSize, 1));
        main_.prepare(channels, frames);
        aux_.prepare(auxiliaries * channels, frames);
        buses_.resize(auxiliaries);
        for (size_t b = 0; b < auxiliaries; ++b) buses_[b] = aux_.pointers.data() + b * channels;
        length_ = std::max(1, static_cast<int>(setup.sampleRate * 0.01));
    }

    void start() { done_ = 0; }
    bool over() const { return done_ >= length_; }

    // The block for the old build: a copy of the input, and extra outputs of
    // its own. They arrive silent for each build and need the same fade, and
    // sharing the host's would let the old code's writes into the new code's.
    Block old(const Block& block) {
        const size_t channels =
            std::min(main_.pointers.size(), static_cast<size_t>(std::max(block.channels, 0)));
        for (size_t c = 0; c < channels; ++c)
            std::copy_n(block.data[c], block.frames, main_.pointers[c]);
        for (double* channel : aux_.pointers) std::fill_n(channel, block.frames, 0.0);
        Block copy = block;
        copy.data = main_.pointers.data();
        copy.auxData = buses_.data();
        return copy;
    }
    // Both played: the new build's block becomes the fade between the two.
    void mix(const Block& old, Block& block) {
        const int channels = std::min(block.channels, static_cast<int>(main_.pointers.size()));
        for (int i = 0; i < block.frames; ++i) {
            const double t = std::min(1.0, static_cast<double>(done_ + i) / length_);
            const auto fade = [&](const double* from, double* to) {
                to[i] = from[i] * (1.0 - t) + to[i] * t;
            };
            for (int c = 0; c < channels; ++c) fade(old.data[c], block.data[c]);
            for (int b = 0; b < block.auxOutputs; ++b)
                for (int c = 0; c < block.channels; ++c) fade(old.aux(b)[c], block.aux(b)[c]);
        }
        done_ += block.frames;
    }

  private:
    struct Channels {
        std::vector<std::vector<double>> samples;
        std::vector<double*> pointers;
        void prepare(size_t count, size_t frames) {
            samples.assign(count, std::vector<double>(frames, 0.0));
            pointers.clear();
            for (auto& channel : samples) pointers.push_back(channel.data());
        }
    };
    Channels main_, aux_;
    std::vector<double* const*> buses_;
    int length_ = 480, done_ = 0;
};

}  // namespace supple::suite

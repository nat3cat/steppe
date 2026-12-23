// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Audio files and impulse responses as a script reads them.
#include <algorithm>
#include <cmath>
#include <vector>

#include "dsp/Math.h"
#include "supple/script.h"
#include "supple/script_files.h"

namespace supple::script {

bool AudioFile::loaded() const { return contents_ && contents_->audio.frames() > 0; }
int AudioFile::channels() const { return contents_ ? contents_->audio.channels() : 0; }
int AudioFile::frames() const {
    return contents_ ? static_cast<int>(contents_->audio.frames()) : 0;
}
double AudioFile::sample(int channel, int frame) const {
    if (!contents_ || channel < 0) return 0.0;
    const auto& all = contents_->audio.channel;
    if (all.empty()) return 0.0;
    const std::vector<float>& c = all[std::min(static_cast<size_t>(channel), all.size() - 1)];
    return static_cast<unsigned>(frame) < c.size()
               ? static_cast<double>(c[static_cast<size_t>(frame)])
               : 0.0;
}
double AudioFile::read(int channel, double frame) const {
    if (!(frame == frame) || frame < -2.0 || frame > 2147483000.0) return 0.0;
    const double whole = std::floor(frame);
    const int i = static_cast<int>(whole);
    return dsp::hermite(sample(channel, i - 1), sample(channel, i), sample(channel, i + 1),
                        sample(channel, i + 2), frame - whole);
}

double AudioFile::peak(int channel, int from, int to) const {
    return contents_ ? contents_->peak(channel, from, to) : 0.0;
}
double AudioFile::rms(int channel, int from, int to) const {
    return contents_ ? contents_->rms(channel, from, to) : 0.0;
}

void detail::MeasuredAudio::measure() {
    levels.assign(audio.channel.size(), Levels{});
    for (size_t c = 0; c < audio.channel.size(); ++c) {
        const std::vector<float>& x = audio.channel[c];
        Levels& l = levels[c];
        const size_t blocks = (x.size() + kBlock - 1) / kBlock;
        l.energy.assign(blocks + 1, 0.0);
        std::vector<float> top(blocks, 0.0f);
        for (size_t b = 0; b < blocks; ++b) {
            double sum = 0.0;
            float most = 0.0f;
            for (size_t i = b * kBlock; i < std::min(x.size(), (b + 1) * kBlock); ++i) {
                sum += static_cast<double>(x[i]) * static_cast<double>(x[i]);
                most = std::max(most, std::abs(x[i]));
            }
            l.energy[b + 1] = l.energy[b] + sum;
            top[b] = most;
        }
        l.peak.push_back(std::move(top));
        while (l.peak.back().size() > kBlock) {
            const std::vector<float>& below = l.peak.back();
            std::vector<float> above((below.size() + kBlock - 1) / kBlock, 0.0f);
            for (size_t i = 0; i < below.size(); ++i)
                above[i / kBlock] = std::max(above[i / kBlock], below[i]);
            l.peak.push_back(std::move(above));
        }
    }
}

namespace {

// [from, to) within a channel of `frames`, or false when that holds nothing.
bool clampRange(int from, int to, size_t frames, size_t& lo, size_t& hi) {
    lo = static_cast<size_t>(std::max(from, 0));
    hi = std::min(static_cast<size_t>(std::max(to, 0)), frames);
    return lo < hi;
}

}  // namespace

double detail::MeasuredAudio::peak(int channel, int from, int to) const {
    if (channel < 0 || levels.empty()) return 0.0;
    const size_t c = std::min(static_cast<size_t>(channel), levels.size() - 1);
    const std::vector<float>& x = audio.channel[c];
    size_t lo = 0, hi = 0;
    if (!clampRange(from, to, x.size(), lo, hi)) return 0.0;
    // The ends sample by sample to block edges, then each level's ends to
    // its own, and the top level's middle whole.
    float most = 0.0f;
    while (lo < hi && lo % kBlock) most = std::max(most, std::abs(x[lo++]));
    while (hi > lo && hi % kBlock) most = std::max(most, std::abs(x[--hi]));
    lo /= kBlock;
    hi /= kBlock;
    for (const std::vector<float>& p : levels[c].peak) {
        if (lo >= hi) break;
        if (&p == &levels[c].peak.back()) {
            for (size_t i = lo; i < hi; ++i) most = std::max(most, p[i]);
            break;
        }
        while (lo < hi && lo % kBlock) most = std::max(most, p[lo++]);
        while (hi > lo && hi % kBlock) most = std::max(most, p[--hi]);
        lo /= kBlock;
        hi /= kBlock;
    }
    return static_cast<double>(most);
}

double detail::MeasuredAudio::rms(int channel, int from, int to) const {
    if (channel < 0 || levels.empty() || to <= from) return 0.0;
    const size_t c = std::min(static_cast<size_t>(channel), levels.size() - 1);
    const std::vector<float>& x = audio.channel[c];
    size_t lo = 0, hi = 0;
    double sum = 0.0;
    if (clampRange(from, to, x.size(), lo, hi)) {
        auto square = [&](size_t i) {
            return static_cast<double>(x[i]) * static_cast<double>(x[i]);
        };
        while (lo < hi && lo % kBlock) sum += square(lo++);
        while (hi > lo && hi % kBlock) sum += square(--hi);
        sum += levels[c].energy[hi / kBlock] - levels[c].energy[lo / kBlock];
    }
    // Frames outside the file are silence, as sample() reads them.
    return std::sqrt(std::max(sum, 0.0) / (static_cast<double>(to) - from));
}

bool Convolver::loaded() const { return contents_ && contents_->convolution; }
int Convolver::length() const { return contents_ ? contents_->length : 0; }
double Convolver::process(int channel, double x) {
    if (!contents_ || !contents_->convolution || channel < 0 ||
        channel >= contents_->convolution->channels())
        return 0.0;
    if (!(x == x)) x = 0.0;
    contents_->convolution->process(channel, &x, 1);
    return x;
}

}  // namespace supple::script

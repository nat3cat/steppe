// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/same_sound.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>
#include <numeric>
#include <set>

#include "supple/audio/audio_file.h"
#include "supple/dsp/dsp.h"

namespace supple::engine {
namespace {

// Two microphones that hear one source keep one relation in level and phase at each frequency,
// whatever room and distance do to it. Two other sounds have another in every window. The
// magnitude-squared coherence measures it: over the frequencies where both files have sound, it is
// near 1 for the first and near 0 for the second. The close microphones of a drum kit have at least
// .7 with the overheads, instruments that were recorded apart less than .1. Parts of a programmed
// song that hit together with the same samples come up to .5, though they are no recording.
constexpr double kSameSound = .5;
// Fewer windows of sound than this agree by chance.
constexpr double kLeastWindows = 8;
constexpr std::size_t kMostWindows = 256;
// What is held of all files that are compared, in windows: 128 MB. Of so many files that each has
// less than 64, none are compared; they are a library, and not a recording.
constexpr std::size_t kHeldWindows = 16384, kMostFiles = kHeldWindows / 64;
// Below is rumble, and above two microphones agree the least.
constexpr double kLowest = 20, kHighest = 6000;  // Hz

struct Windows {
    std::size_t size = 0;             // frames, about as long as a room rings
    std::vector<std::int64_t> first;  // of each
    std::size_t bin = 0, bins = 0;    // from kLowest to kHighest
};

Windows windowsOver(std::int64_t frames, double rate, std::size_t most) {
    Windows out;
    out.size = std::bit_floor(std::max<std::size_t>(64, static_cast<std::size_t>(rate / 4)));
    const auto size = static_cast<std::int64_t>(out.size);
    if (frames < size) return out;
    const auto count = std::min(static_cast<std::int64_t>(most), (frames - size) / (size / 2) + 1);
    const double each = static_cast<double>(frames) / static_cast<double>(count);
    for (std::int64_t i = 0; i < count; ++i) {
        const auto at = static_cast<double>(i);
        if (each < static_cast<double>(size)) {
            out.first.push_back(count == 1 ? 0 : (frames - size) * i / (count - 1));
            continue;
        }
        // Each somewhere else in its share of the file, or a steady beat puts them all on a drum.
        const double turn = at * std::numbers::phi;
        out.first.push_back(static_cast<std::int64_t>(
            at * each + (turn - std::floor(turn)) * (each - static_cast<double>(size))));
    }
    const double bin = rate / static_cast<double>(out.size);
    out.bin = static_cast<std::size_t>(std::ceil(kLowest / bin));
    const auto end = std::min(out.size / 2, static_cast<std::size_t>(kHighest / bin));
    out.bins = end > out.bin ? end - out.bin : 0;
    return out;
}

struct Spectra {
    std::vector<std::complex<float>> values;  // the bins of one window after the other
    std::vector<double> windows, bins;        // the energy in each
    double all = 0;
};

// Of the sum of its channels: what one of them holds, that does.
Result<Spectra> spectraOf(const std::filesystem::path& file, const Windows& windows) {
    auto reader = audio::SeekReader::open(file);
    if (!reader) return std::move(reader).error();
    const auto channels = static_cast<std::size_t>(reader->channels());
    std::vector<std::vector<float>> run(channels, std::vector<float>(windows.size));
    std::vector<float*> to;
    for (auto& channel : run) to.push_back(channel.data());
    dsp::RealFft fft;
    fft.prepare(windows.size);
    std::vector<double> frame(windows.size);
    std::vector<std::complex<double>> spectrum(windows.size / 2 + 1);
    Spectra out;
    out.values.reserve(windows.first.size() * windows.bins);
    out.bins.resize(windows.bins);
    for (const std::int64_t first : windows.first) {
        SUPPLE_TRY(reader->read(first, windows.size, to.data()));
        for (std::size_t n = 0; n < windows.size; ++n) {
            const double turn = static_cast<double>(n) / static_cast<double>(windows.size);
            double sum = 0;
            for (const auto& channel : run) sum += static_cast<double>(channel[n]);
            frame[n] = sum * (.5 - .5 * std::cos(2 * std::numbers::pi * turn));
        }
        fft.forward(frame, spectrum);
        double energy = 0;
        for (std::size_t k = 0; k < windows.bins; ++k) {
            const auto value = static_cast<std::complex<float>>(spectrum[windows.bin + k]);
            const auto power = static_cast<double>(std::norm(value));
            out.values.push_back(value);
            out.bins[k] += power;
            energy += power;
        }
        out.windows.push_back(energy);
        out.all += energy;
    }
    if (!std::isfinite(out.all)) return Spectra{};
    return out;
}

bool sameSound(const Spectra& a, const Spectra& b, std::vector<std::complex<float>>& cross) {
    if (!(a.all > 0 && b.all > 0)) return false;
    double windows = 0, squares = 0;  // where both have sound
    for (std::size_t w = 0; w < a.windows.size(); ++w) {
        const double both = a.windows[w] / a.all * (b.windows[w] / b.all);
        windows += std::sqrt(both);
        squares += both;
    }
    if (windows * windows < kLeastWindows * squares || squares == 0) return false;
    const std::size_t bins = a.bins.size();
    cross.assign(bins, {});
    for (std::size_t at = 0; at < a.values.size(); at += bins)
        for (std::size_t k = 0; k < bins; ++k) {
            const auto x = a.values[at + k], y = b.values[at + k];
            cross[k] += std::complex(x.real() * y.real() + x.imag() * y.imag(),
                                     x.imag() * y.real() - x.real() * y.imag());
        }
    double coherence = 0, weights = 0;
    for (std::size_t k = 0; k < bins; ++k) {
        const double power = a.bins[k] * b.bins[k];
        if (!(power > 0)) continue;
        const double weight = std::sqrt(power);
        coherence += weight * static_cast<double>(std::norm(cross[k])) / power;
        weights += weight;
    }
    return coherence > kSameSound * weights;
}

bool canBeOneRecording(const SoundFile& a, const SoundFile& b) {
    if (a.sampleRate != b.sampleRate) return false;
    if (a.timeReference && b.timeReference) return a.timeReference == b.timeReference;
    return a.frames == b.frames;
}

// The files that can be of one recording, with those that can be with one of them. A new one is
// among each.
std::vector<std::vector<std::size_t>> groupsOf(const std::vector<SoundFile>& files) {
    std::vector<std::vector<std::size_t>> out;
    std::set<std::size_t> left;
    for (std::size_t i = 0; i < files.size(); ++i)
        if (files[i].frames > 0) left.insert(i);
    while (!left.empty()) {
        std::vector<std::size_t> group{*left.begin()};
        left.erase(left.begin());
        for (std::size_t i = 0; i < group.size(); ++i)
            std::erase_if(left, [&](std::size_t other) {
                const bool with = canBeOneRecording(files[group[i]], files[other]);
                if (with) group.push_back(other);
                return with;
            });
        const bool fresh = std::ranges::any_of(group, [&](auto i) { return !files[i].known; });
        if (!fresh || group.size() < 2 || group.size() > kMostFiles) continue;
        std::ranges::sort(group);
        out.push_back(std::move(group));
    }
    return out;
}

}  // namespace

Result<std::vector<FilePair>> filesOfOneSound(const std::vector<SoundFile>& files,
                                              const std::function<bool(double)>& step) {
    std::vector<FilePair> out;
    const auto groups = groupsOf(files);
    // Reading a file takes about as long as comparing it with ten others.
    const auto work = [](double count) { return count * 10 + count * (count - 1) / 2; };
    double all = 0, done = 0;
    for (const auto& group : groups) all += work(static_cast<double>(group.size()));
    const auto go = [&](double more) {
        done += more;
        return step(std::min(1., done / all));
    };
    const auto stopped = [] { return Error("file.cancelled", "stopped"); };
    std::vector<std::complex<float>> cross;
    for (const auto& group : groups) {
        std::int64_t frames = 0;
        for (const auto i : group) frames = std::max(frames, files[i].frames);
        const Windows windows = windowsOver(frames, files[group.front()].sampleRate,
                                            std::min(kMostWindows, kHeldWindows / group.size()));
        std::vector<Spectra> spectra;
        for (const auto i : group) {
            auto read = spectraOf(files[i].path, windows);
            spectra.push_back(read ? std::move(*read) : Spectra{});
            if (!go(10)) return stopped();
        }
        for (std::size_t a = 0; a < group.size(); ++a)
            for (std::size_t b = a + 1; b < group.size(); ++b) {
                const SoundFile &x = files[group[a]], &y = files[group[b]];
                if (!(x.known && y.known) && canBeOneRecording(x, y) &&
                    sameSound(spectra[a], spectra[b], cross))
                    out.emplace_back(group[a], group[b]);
                if (!go(1)) return stopped();
            }
    }
    return out;
}

}  // namespace supple::engine

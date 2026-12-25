// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/transients.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <optional>
#include <span>
#include "supple/dsp/dsp.h"
#include "supple/dsp/kernels.h"
#include "supple/model/objects.h"

namespace supple::engine {
namespace {

// Finds the hits of a sound that comes a run of frames at a time, and keeps only
// what is around the place it has reached.
class HitFinder {
  public:
    HitFinder(double sampleRate, std::size_t channels, double sensitivity,
              const std::function<bool()>& cancelled)
        : rate_(sampleRate),
          sensitivity_(sensitivity),
          cancelled_(cancelled),
          n_(static_cast<std::size_t>(1) << static_cast<int>(
                 std::round(std::log2(std::clamp(sampleRate * .0213, 64., 8192.))))),
          hop_(n_ / 4),
          width_(static_cast<std::size_t>(sampleRate * .025)),
          recent_(channels, std::vector<float>(n_ / 2)),
          frame_(n_),
          window_(n_),
          previous_(n_ / 2 + 1),
          power_(n_ / 2 + 1),
          spectrum_(n_ / 2 + 1) {
        fft_.prepare(n_);
        for (std::size_t i = 0; i < n_; ++i) window_[i] = dsp::kernel::hann(i, n_);
    }

    Status add(std::span<const float> interleaved) {
        const auto channels = recent_.size();
        const auto count = interleaved.size() / channels;
        for (std::size_t i = 0; i < count; ++i) {
            double loudest = 0;
            for (std::size_t c = 0; c < channels; ++c) {
                const float x = interleaved[i * channels + c];
                recent_[c].push_back(x);
                loudest = std::max(loudest, std::abs(static_cast<double>(x)));
            }
            envelope_.push_back(loudest);
        }
        frames_ += count;
        return advance(frames_ > n_ / 2 ? (frames_ - n_ / 2) / hop_ + 1 : 0, false);
    }

    Result<std::vector<double>> finish() {
        for (auto& channel : recent_) channel.resize(channel.size() + n_, 0.f);
        SUPPLE_TRY(advance((frames_ + hop_ - 1) / hop_, true));
        std::vector<double> hits;
        const auto refractory = static_cast<std::size_t>(std::ceil(rate_ * .015));
        std::size_t last = 0;
        for (const Peak& peak : peaks_) {
            if (!stands(peak.flux, peak.around)) continue;
            if (!hits.empty() && peak.attack < last + refractory) continue;
            hits.push_back(static_cast<double>(peak.attack) / rate_);
            last = peak.attack;
            if (hits.size() > model::kMaxAudioMarkers)
                return Error("audio.hit_budget", "too many detected hits", {},
                             "lower sensitivity or split the source");
        }
        return hits;
    }

  private:
    struct Peak {
        double flux = 0, around = 0;
        std::size_t attack = 0;
    };

    // Whether a peak rises above what surrounds it, by the largest flux so far.
    bool stands(double flux, double around) const {
        return maximum_ > 1e-9 && flux > around + maximum_ * (.30 - .28 * sensitivity_);
    }

    // Transforms the windows before `count`, then judges those whose surroundings
    // are all here.
    Status advance(std::size_t count, bool ended) {
        while (flux_.size() < count) {
            if (cancelled_ && cancelled_())
                return Error("job.cancelled", "hit detection cancelled", {},
                             "start detection again");
            transform();
        }
        while (judged_ < flux_.size() && (ended || (judged_ + 8 < flux_.size() &&
                                                    judged_ * hop_ + n_ / 2 + width_ <= frames_)))
            judge(judged_++);

        const auto first = flux_.size() * hop_;  // of the next window, n/2 in
        const auto heard = std::min(first - recentFrom_, recent_.front().size());
        for (auto& channel : recent_)
            channel.erase(channel.begin(), channel.begin() + static_cast<std::ptrdiff_t>(heard));
        recentFrom_ += heard;
        const auto reach = n_ / 2 + width_;
        const auto needed = judged_ * hop_ > reach ? judged_ * hop_ - reach : 0;
        const auto past =
            std::min(std::max(needed, envelopeFrom_) - envelopeFrom_, envelope_.size());
        envelope_.erase(envelope_.begin(), envelope_.begin() + static_cast<std::ptrdiff_t>(past));
        envelopeFrom_ += past;
        return okStatus();
    }

    // The next window, centred on its hop.
    void transform() {
        const auto from = flux_.size() * hop_ - recentFrom_;
        std::fill(power_.begin(), power_.end(), 0.);
        for (const auto& channel : recent_) {
            for (std::size_t i = 0; i < n_; ++i)
                frame_[i] = static_cast<double>(channel[from + i]) * window_[i];
            fft_.forward(frame_, spectrum_);
            for (std::size_t k = 1; k < power_.size(); ++k) power_[k] += std::norm(spectrum_[k]);
        }
        double flux = 0, energy = 0;
        for (std::size_t k = 1; k < power_.size(); ++k) {
            const double magnitude = std::sqrt(power_[k]) * 4 / static_cast<double>(n_);
            const double log = std::log1p(100 * magnitude);
            // Bass bins contribute more, without excluding ringing-note attacks.
            const double weight =
                static_cast<double>(k) * rate_ / static_cast<double>(n_) < 250 ? 2 : 1;
            flux += weight * std::max(0., log - previous_[k]);
            energy += power_[k];
            previous_[k] = log;
        }
        flux_.push_back(flux);
        energy_.push_back(energy);
        maximum_ = std::max(maximum_, flux);
    }

    double envelope(std::size_t frame) const { return envelope_[frame - envelopeFrom_]; }

    void judge(std::size_t f) {
        const auto count = flux_.size();
        if (energy_[f] < 1e-10 || (f && flux_[f] <= flux_[f - 1]) ||
            (f + 1 < count && flux_[f] < flux_[f + 1]))
            return;
        around_.assign(flux_.begin() + static_cast<std::ptrdiff_t>(f > 8 ? f - 8 : 0),
                       flux_.begin() + static_cast<std::ptrdiff_t>(std::min(count, f + 9)));
        std::sort(around_.begin(), around_.end());
        const double around = around_[around_.size() / 2];
        // The largest flux can still grow, so finish() asks again.
        if (!stands(flux_[f], around)) return;
        const auto from = f * hop_ > n_ / 2 ? f * hop_ - n_ / 2 : 0;
        const auto to = std::min(frames_, f * hop_ + n_ / 2);
        auto peak = from;
        for (auto i = from; i < to; ++i)
            if (envelope(i) > envelope(peak)) peak = i;
        const double threshold = envelope(peak) * .12;
        auto attack = peak;
        // Backtrack over a short smoothed envelope, rather than choosing a
        // zero crossing in the middle of a bass attack.
        const auto smooth = std::max<std::size_t>(1, static_cast<std::size_t>(rate_ * .001));
        for (auto i = peak; i > from; --i) {
            double local = 0;
            for (auto j = i; j < std::min(to, i + smooth); ++j)
                local = std::max(local, envelope(j));
            attack = i;
            if (local < threshold) break;
        }
        // A short FFT window can produce periodic flux peaks on a sustained
        // bass note. Require an energy attack as well as a spectral change.
        const auto before = attack > width_ ? attack - width_ : 0;
        const auto after = std::min(frames_, attack + width_);
        double preceding = 0, following = 0;
        for (auto i = before; i < attack; ++i) preceding += envelope(i) * envelope(i);
        for (auto i = attack; i < after; ++i) following += envelope(i) * envelope(i);
        preceding /= static_cast<double>(std::max<std::size_t>(1, attack - before));
        following /= static_cast<double>(std::max<std::size_t>(1, after - attack));
        if (following <= preceding * (2. - .8 * sensitivity_)) return;
        peaks_.push_back({flux_[f], around, attack});
    }

    double rate_, sensitivity_;
    const std::function<bool()>& cancelled_;
    std::size_t n_, hop_;  // a window, and the step between two
    std::size_t width_;    // the energy before and after an attack
    std::size_t frames_ = 0;
    dsp::RealFft fft_;
    // Each channel from n/2 before the next window's centre; silence before the start.
    std::vector<std::vector<float>> recent_;
    std::size_t recentFrom_ = 0;    // its first frame, plus n/2
    std::vector<double> envelope_;  // the loudest channel, from envelopeFrom_
    std::size_t envelopeFrom_ = 0;
    std::vector<double> frame_, window_, previous_, power_, around_;
    std::vector<std::complex<double>> spectrum_;
    std::vector<double> flux_, energy_;  // of every window
    double maximum_ = 0;
    std::size_t judged_ = 0;
    std::vector<Peak> peaks_;
};

Status checkInput(double sensitivity, double sampleRate) {
    if (!std::isfinite(sensitivity) || sensitivity < 0 || sensitivity > 1 || !(sampleRate > 0))
        return Error("audio.sensitivity", "invalid sensitivity or sample rate", "/sensitivity",
                     "use sensitivity 0..1");
    return okStatus();
}

}  // namespace

Result<std::vector<double>> detectTransients(const audio::AudioData& audio, double sensitivity,
                                             const std::function<bool()>& cancelled) {
    SUPPLE_TRY(checkInput(sensitivity, audio.sampleRate));
    if (audio.frames() == 0) return std::vector<double>{};
    const auto channels = audio.channelCount();
    HitFinder finder(audio.sampleRate, channels, sensitivity, cancelled);
    constexpr std::size_t kRun = 4096;
    std::vector<float> run;
    for (std::size_t from = 0; from < audio.frames(); from += kRun) {
        const auto count = std::min(kRun, audio.frames() - from);
        run.resize(count * channels);
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t i = 0; i < count; ++i)
                run[i * channels + c] = audio.channels[c][from + i];
        SUPPLE_TRY(finder.add(run));
    }
    return finder.finish();
}

Result<std::vector<double>> detectFileTransients(const std::filesystem::path& file,
                                                 double sensitivity,
                                                 const std::function<bool()>& cancelled) {
    std::optional<HitFinder> finder;
    auto decoded = audio::decodeAudio(
        file, {.begin = [&](double sampleRate, int channels, std::int64_t) -> Status {
                   SUPPLE_TRY(checkInput(sensitivity, sampleRate));
                   finder.emplace(sampleRate, static_cast<std::size_t>(channels), sensitivity,
                                  cancelled);
                   return okStatus();
               },
               .frames = [&](std::span<const float> run) { return finder->add(run); },
               .stop = {}});
    if (!decoded) return std::move(decoded).error();
    return finder->finish();
}
}  // namespace supple::engine

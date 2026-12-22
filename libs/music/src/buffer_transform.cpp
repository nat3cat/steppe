// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Filters, Fourier transforms, convolution and resampling of buffers.
#include "buffer_binding.h"

#include <supple/dsp/dsp.h>
#include <supple/dsp/kernels.h>

namespace supple::music::detail {
using namespace binding;
namespace {

// Filters

// Coefficients from a buffer or a Lua list of finite numbers.
std::vector<double> coefficients(lua_State* L, int index, const char* name) {
    const auto* d = toBuffer(L, index);
    if (!d && lua_type(L, index) != LUA_TTABLE)
        luaL_argerror(L, index, "expected a buffer or a list of numbers");
    const auto n = d ? d->size() : static_cast<std::size_t>(lua_rawlen(L, index));
    if (n < 1 || n > 65536)
        tooMany(L, std::string("filter ") + name + " needs 1 to 65536 coefficients",
                "use a shorter filter, or buffer.convolve for a long FIR");
    std::vector<double> out;
    if (d) {
        if (d->complex) misuse(L, std::string("filter ") + name + " must be real", "use real taps");
        out = d->values;
    } else {
        for (std::size_t i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, static_cast<lua_Integer>(i));
            const bool ok = lua_type(L, -1) == LUA_TNUMBER && std::isfinite(lua_tonumber(L, -1));
            out.push_back(lua_tonumber(L, -1));
            lua_pop(L, 1);
            if (!ok)
                misuse(L, std::string("filter ") + name + " needs a list of finite numbers",
                       "e.g. buffer.filter({0.1}, {1, -0.9}, x)");
        }
    }
    return out;
}

// scipy.signal.lfilter(b, a, x) in transposed direct form II, from rest:
// a[1] y[n] = sum b[k+1] x[n-k] - sum_{k>=1} a[k+1] y[n-k].
int filter(lua_State* L) {
    arity(L, 3, 3, "use buffer.filter(b, a, x), e.g. buffer.filter({0.1}, {1, -0.9}, x)");
    auto num = coefficients(L, 1, "b");
    auto den = coefficients(L, 2, "a");
    const auto* x = checkRealBuffer(L, 3);
    if (den[0] == 0)
        return misuse(L, "buffer.filter needs a[1] different from 0",
                      "a[1] scales the output; write the feedback taps after it, e.g. {1, -0.9}");
    const std::size_t m = std::max(num.size(), den.size());
    const double n = static_cast<double>(x->size());
    admitBuffer(L, n * 2 * static_cast<double>(m), 8 * n + 24 * static_cast<double>(m));
    return produceBuffer(
        L, "buffer.filter",
        [&] {
            num.resize(m), den.resize(m);
            const double a0 = den[0];
            for (auto& c : num) c /= a0;
            for (auto& c : den) c /= a0;
            std::vector<double> z(m);  // z[m - 1] stays 0
            auto out = make(L, x->size(), x->rate);
            Pacer pace(L);
            for (std::size_t i = 0; i < x->size(); ++i) {
                const double in = x->values[i];
                const double y = num[0] * in + z[0];
                for (std::size_t k = 1; k < m; ++k) z[k - 1] = num[k] * in - den[k] * y + z[k];
                out->values[i] = y;
                pace.step(m);
            }
            return out;
        },
        "the filter is unstable or overflowed: keep the roots of a inside the unit circle "
        "(for a one-pole {1, -p}, |p| < 1)");
}

// ---------------------------------------------------------------------------
// Transforms

double fftWork(double n) { return 6 * n * std::max(1., std::ceil(std::log2(n))) + 4 * n; }
constexpr double kFftMax = 1 << 22;
constexpr std::size_t kFrameMax = 65536;
// Frames one streamed istft may ask for.
constexpr std::size_t kStreamFrames = std::size_t{1} << 20;

// Bytes one RealFft transform of n points holds at its peak, beyond the
// caller's own input and output. RealFft keeps 16n of scratch and, for
// powers of two, 16n of tables. PocketFFT's real plan holds n twiddles and
// copies the input and a work array (24n). For sizes with a large prime
// factor it may choose Bluestein instead: a complex plan of
// m = good_size(2n - 1) <= 2.5n points, its chirp tables and two work
// arrays (56m + 40n), charged here whenever that choice is possible.
double fftScratch(std::size_t n) {
    const double s = static_cast<double>(n);
    double bytes = 16 * s + 24 * s + ((n & (n - 1)) == 0 ? 16 * s : 0) + 4096;
    std::size_t rest = n, largest = 1;
    for (std::size_t p = 2; p * p <= rest; ++p)
        while (rest % p == 0) rest /= p, largest = p;
    largest = std::max(largest, rest);
    if (n >= 50 && static_cast<double>(largest) * static_cast<double>(largest) > s)
        bytes += 56 * 2.5 * s + 40 * s;
    return bytes;
}

// Full complex DFT through the shared real FFT kernel: transform the real
// and imaginary parts separately and combine them by symmetry.
bool complexDft(const double* re, const double* im, std::size_t n, bool inverse,
                std::vector<double>& out) {
    dsp::RealFft fft;
    fft.prepare(n);
    std::vector<double> part(n);
    std::vector<Complex> a(n / 2 + 1), c(n / 2 + 1);
    const double sign = inverse ? -1 : 1;
    for (std::size_t i = 0; i < n; ++i) part[i] = re[i];
    if (!fft.forward(part, a)) return false;
    for (std::size_t i = 0; i < n; ++i) part[i] = im ? sign * im[i] : 0;
    if (!fft.forward(part, c)) return false;
    const auto full = [&](const std::vector<Complex>& h, std::size_t k) {
        return k <= n / 2 ? h[k] : std::conj(h[n - k]);
    };
    const double scale = inverse ? 1 / static_cast<double>(n) : 1;
    for (std::size_t k = 0; k < n; ++k) {
        const Complex x = full(a, k), y = full(c, k);
        // conj(X) is applied to the input for the inverse, and to the output.
        Complex z{x.real() - y.imag(), x.imag() + y.real()};
        if (inverse) z = std::conj(z);
        out[2 * k] = z.real() * scale;
        out[2 * k + 1] = z.imag() * scale;
    }
    return true;
}

int fftFailed(lua_State* L, const char* what) {
    return misuse(L, std::string(what) + " failed", "check the input size");
}

int fft(lua_State* L) {
    enum { Forward, Inverse, RealForward, RealInverse };
    const int kind = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    const char* names[] = {"buffer.fft", "buffer.ifft", "buffer.rfft", "buffer.irfft"};
    arity(L, 1, kind == RealInverse ? 2 : 1,
          kind == RealInverse ? "use buffer.irfft(bins [, size])" : "use buffer.fft(x)");
    const auto* d = kind == RealForward ? checkRealBuffer(L, 1) : checkBuffer(L, 1);
    if (kind == RealInverse && !d->complex)
        return misuse(L, "buffer.irfft needs complex bins", "use the result of buffer.rfft");
    std::size_t n = d->size();
    if (kind == RealInverse)
        n = lua_isnoneornil(L, 2) ? 2 * (d->size() - 1)
                                  : count(L, 2, 1, kFftMax, "use a whole FFT size of at least 1");
    if (n < 1) return misuse(L, "buffer.irfft needs a size", "pass the original length");
    if (static_cast<double>(n) > kFftMax)
        return tooMany(L, "FFT size is limited to 4194304",
                       "transform shorter sections, e.g. with buffer.stft");
    const double size = static_cast<double>(n);
    const double outValues = kind == RealForward   ? 2 * (size / 2 + 1)
                             : kind == RealInverse ? size
                                                   : 2 * size;
    admitBuffer(L, fftWork(size) * (kind <= Inverse ? 2 : 1),
                8 * outValues + (kind <= Inverse ? 40 * size : 8 * size + 16) + fftScratch(n));
    return produceBuffer(L, names[kind], [&]() -> Data {
        if (kind == Forward || kind == Inverse) {
            auto out = make(L, n, d->rate, true);
            std::vector<double> re(n), im(n);
            for (std::size_t i = 0; i < n; ++i) {
                re[i] = d->complex ? d->values[2 * i] : d->values[i];
                im[i] = d->complex ? d->values[2 * i + 1] : 0;
            }
            if (!complexDft(re.data(), im.data(), n, kind == Inverse, out->values))
                fftFailed(L, names[kind]);
            return out;
        }
        dsp::RealFft fft;
        fft.prepare(n);
        std::vector<Complex> bins(n / 2 + 1);
        if (kind == RealForward) {
            if (!fft.forward(d->values, bins)) fftFailed(L, names[kind]);
            auto out = make(L, bins.size(), d->rate, true);
            for (std::size_t k = 0; k < bins.size(); ++k) {
                out->values[2 * k] = bins[k].real();
                out->values[2 * k + 1] = bins[k].imag();
            }
            return out;
        }
        // Missing bins are zero and extra bins are ignored, as in NumPy.
        for (std::size_t k = 0; k < std::min(bins.size(), d->size()); ++k)
            bins[k] = {d->values[2 * k], d->values[2 * k + 1]};
        auto out = make(L, n, d->rate);
        if (!fft.inverse(bins, out->values)) fftFailed(L, names[kind]);
        return out;
    });
}

std::size_t smooth(std::size_t n) {
    for (;; ++n) {
        auto m = n;
        for (std::size_t p : {2, 3, 5})
            while (m % p == 0) m /= p;
        if (m == 1) return n;
    }
}

// The same result as numpy.convolve. Small kernels use the direct sum and
// longer ones the FFT. The choice depends only on the two lengths.
int convolve(lua_State* L) {
    arity(L, 2, 3, "use buffer.convolve(a, b [, 'full' | 'same' | 'valid'])");
    const auto *x = checkRealBuffer(L, 1), *y = checkRealBuffer(L, 2);
    if (x->rate != y->rate)
        return misuse(L, "buffer.convolve needs one sample rate",
                      "resample the impulse response to the signal's rate first");
    int mode = 0;
    if (!lua_isnoneornil(L, 3)) {
        const std::string_view text = luaL_checkstring(L, 3);
        if (text == "same")
            mode = 1;
        else if (text == "valid")
            mode = 2;
        else if (text != "full")
            return luaL_argerror(L, 3, "choose 'full', 'same' or 'valid'");
    }
    const auto na = x->size(), nb = y->size();
    const auto total = na + nb - 1;
    const auto longer = std::max(na, nb), shorter = std::min(na, nb);
    const std::size_t n = mode == 0 ? total : mode == 1 ? longer : longer - shorter + 1;
    const std::size_t from = mode == 0 ? 0 : mode == 1 ? (shorter - 1) / 2 : shorter - 1;
    if (static_cast<double>(total) > kFftMax)
        return tooMany(L, "convolution length is limited to 4194304",
                       "shorten the signal or the impulse response");
    const auto padded = smooth(total);
    const double direct = static_cast<double>(na) * static_cast<double>(nb);
    const double spectral = 3 * fftWork(static_cast<double>(padded)) + 4. * double(padded);
    const bool viaFft = spectral < direct;
    admitBuffer(L, std::min(direct, spectral) + static_cast<double>(n),
                8. * static_cast<double>(n) +
                    (viaFft ? 32. * double(padded) + 16 + fftScratch(padded) : 8. * double(total)));
    return produceBuffer(L, "buffer.convolve", [&] {
        std::vector<double> full(viaFft ? padded : total);
        if (!viaFft) {
            for (std::size_t i = 0; i < na; ++i) {
                const double a = x->values[i];
                for (std::size_t j = 0; j < nb; ++j) full[i + j] += a * y->values[j];
            }
        } else {
            dsp::RealFft fft;
            fft.prepare(padded);
            std::vector<double> p(padded);
            std::vector<Complex> sa(padded / 2 + 1), sb(padded / 2 + 1);
            std::copy(x->values.begin(), x->values.end(), p.begin());
            bool ok = fft.forward(p, sa);
            std::fill(p.begin(), p.end(), 0.);
            std::copy(y->values.begin(), y->values.end(), p.begin());
            ok = ok && fft.forward(p, sb);
            for (std::size_t k = 0; k < sa.size(); ++k) sa[k] *= sb[k];
            ok = ok && fft.inverse(sa, full);
            if (!ok) fftFailed(L, "buffer.convolve");
        }
        auto out = make(L, n, x->rate);
        std::copy_n(full.begin() + static_cast<std::ptrdiff_t>(from), n, out->values.begin());
        return out;
    });
}

// The offline windowed-sinc resampler shared with the rest of the host
// (audio::resample, ADR-0149).
// It works in 32-bit floats. Equal rates copy the values exactly.
int resample(lua_State* L) {
    arity(L, 2, 2, "use b:resample(rate)");
    const auto* d = checkRealBuffer(L, 1);
    const double target = rateArgument(L, 2);
    const double ratio = target / d->rate;
    if (ratio < .125 || ratio > 8)
        return misuse(L, "resample by a factor from 1/8 to 8 at a time",
                      "resample in two steps for a larger change");
    const double size = static_cast<double>(d->size());
    const double n = target == d->rate ? size : std::round(size * ratio);
    if (n < 1) return misuse(L, "the resampled buffer would be empty", "use a longer buffer");
    if (n > kMaxValues) return tooMany(L, "the resampled buffer would hold too many values");
    const double taps = std::min(4096., 2 * std::ceil(32 / std::min(1., ratio)));
    admitBuffer(L, target == d->rate ? size : 2 * taps * 2048 + n * taps + size,
                8 * n + 8 * taps * 2048 + 4 * (size + n));
    for (const double v : d->values)
        if (std::abs(v) > 1e30)
            return misuse(L, "values are too large to resample", "scale the buffer down first");
    return produceBuffer(L, "resample", [&] {
        if (target == d->rate) {
            auto out = make(L, d->size(), target);
            out->values = d->values;
            return out;
        }
        audio::AudioData in;
        in.sampleRate = d->rate;
        in.channels.emplace_back(d->values.begin(), d->values.end());
        const auto result = audio::resample(in, target);
        if (!result || result->channels.front().empty())
            misuse(L, "resampling failed", "check the rates");
        const auto& samples = result->channels.front();
        auto out = make(L, samples.size(), target);
        std::copy(samples.begin(), samples.end(), out->values.begin());
        return out;
    });
}

// numpy.interp: piecewise linear through (xp, fp), holding the end values.
int interp(lua_State* L) {
    arity(L, 3, 3, "use buffer.interp(x, xp, fp)");
    const bool scalar = lua_type(L, 1) == LUA_TNUMBER;
    const double at = scalar ? number(L, 1) : 0;
    const auto* x = scalar ? nullptr : checkRealBuffer(L, 1);
    const auto *xp = checkRealBuffer(L, 2), *fp = checkRealBuffer(L, 3);
    if (xp->size() != fp->size())
        return misuse(L, "xp and fp need the same length", "pair each position with a value");
    const auto m = xp->size();
    for (std::size_t i = 1; i < m; ++i)
        if (!(xp->values[i] > xp->values[i - 1]))
            return misuse(L, "xp must increase strictly", "sort the positions and remove repeats");
    const double n = scalar ? 1 : static_cast<double>(x->size());
    admitBuffer(L, static_cast<double>(m) + n * (2 + std::ceil(std::log2(double(m) + 1))),
                scalar ? 0 : 8 * n);
    const auto value = [xp, fp, m](double v) {
        const auto& p = xp->values;
        if (v <= p[0]) return fp->values[0];
        if (v >= p[m - 1]) return fp->values[m - 1];
        const auto j =
            static_cast<std::size_t>(std::upper_bound(p.begin(), p.end(), v) - p.begin());
        const double x0 = p[j - 1], x1 = p[j], y0 = fp->values[j - 1], y1 = fp->values[j];
        return v == x0 ? y0 : y0 + (v - x0) * (y1 - y0) / (x1 - x0);
    };
    if (scalar) {
        lua_pushnumber(L, value(at));
        return 1;
    }
    return produceBuffer(L, "buffer.interp", [&] {
        auto out = make(L, x->size(), x->rate);
        for (std::size_t i = 0; i < x->size(); ++i) out->values[i] = value(x->values[i]);
        return out;
    });
}

// Short-time spectra centred on multiples of hop, with a periodic Hann
// window. With hop <= size/2 every sample lies between two frame centres,
// so the overlap-add in istft always divides by at least one half.
double window(std::size_t j, std::size_t size) { return dsp::kernel::hann(j, size + 1); }

int stft(lua_State* L) {
    arity(L, 3, 3, "use buffer.stft(x, size, hop)");
    const auto* d = checkRealBuffer(L, 1);
    const auto size = count(L, 2, 16, double(kFrameMax), "use an even frame size from 16 to 65536");
    if (size % 2) return luaL_argerror(L, 2, "use an even frame size from 16 to 65536");
    const auto hop = count(L, 3, 1, static_cast<double>(size / 2), "use a hop of 1 to size/2");
    const auto frames = (d->size() + hop - 1) / hop + 1;
    if (frames > 16384)
        return tooMany(L, "buffer.stft makes at most 16384 frames",
                       "use a larger hop or a shorter signal");
    const double bins = static_cast<double>(size / 2 + 1);
    admitBuffer(L, static_cast<double>(frames) * (fftWork(double(size)) + 2. * double(size)),
                static_cast<double>(frames) * 16 * bins + 16. * bins + 8. * double(size) +
                    fftScratch(size));
    lua_createtable(L, static_cast<int>(frames), 0);
    dsp::RealFft fft;
    std::vector<double> frame(size);
    std::vector<Complex> spectrum(size / 2 + 1);
    fft.prepare(size);
    const auto n = static_cast<std::ptrdiff_t>(d->size());
    for (std::size_t k = 0; k < frames; ++k) {
        const auto name = "buffer.stft frame " + std::to_string(k + 1);
        produceBuffer(L, name.c_str(), [&] {
            const auto start =
                static_cast<std::ptrdiff_t>(k * hop) - static_cast<std::ptrdiff_t>(size / 2);
            for (std::size_t j = 0; j < size; ++j) {
                const auto s = start + static_cast<std::ptrdiff_t>(j);
                frame[j] =
                    s >= 0 && s < n ? d->values[static_cast<std::size_t>(s)] * window(j, size) : 0.;
            }
            if (!fft.forward(frame, spectrum)) fftFailed(L, "buffer.stft");
            auto out = make(L, spectrum.size(), d->rate, true);
            for (std::size_t i = 0; i < spectrum.size(); ++i) {
                out->values[2 * i] = spectrum[i].real();
                out->values[2 * i + 1] = spectrum[i].imag();
            }
            return out;
        });
        lua_rawseti(L, -2, static_cast<lua_Integer>(k + 1));
    }
    return 1;
}

// Overlap-adds inverse frames into `sum`, dividing by the summed squared
// window at the end (istft below).
class Synthesis {
  public:
    Synthesis(std::size_t bins, std::size_t hop, std::vector<double>& sum)
        : bins_(bins),
          size_(2 * (bins - 1)),
          hop_(hop),
          sum_(sum),
          weight_(sum.size()),
          frame_(size_),
          spectrum_(bins) {
        fft_.prepare(size_);
    }
    // Frame k counts from 0.
    bool add(const BufferData& f, std::size_t k) {
        for (std::size_t i = 0; i < bins_; ++i)
            spectrum_[i] = {f.values[2 * i], f.values[2 * i + 1]};
        if (!fft_.inverse(spectrum_, frame_)) return false;
        const auto start =
            static_cast<std::ptrdiff_t>(k * hop_) - static_cast<std::ptrdiff_t>(size_ / 2);
        const auto n = static_cast<std::ptrdiff_t>(sum_.size());
        for (std::size_t j = 0; j < size_; ++j) {
            const auto s = start + static_cast<std::ptrdiff_t>(j);
            if (s < 0 || s >= n) continue;
            const double w = window(j, size_);
            sum_[static_cast<std::size_t>(s)] += frame_[j] * w;
            weight_[static_cast<std::size_t>(s)] += w * w;
        }
        return true;
    }
    void finish() {
        for (std::size_t i = 0; i < sum_.size(); ++i) sum_[i] /= weight_[i];
    }

  private:
    std::size_t bins_, size_, hop_;
    std::vector<double>& sum_;
    std::vector<double> weight_, frame_;
    std::vector<Complex> spectrum_;
    dsp::RealFft fft_;
};

// The frame sizes istft accepts, checked on the first frame.
void checkSynthesisBins(lua_State* L, std::size_t bins) {
    if (bins < 9) misuse(L, "the frames are too short", "use a frame size of at least 16");
    if (bins > kFrameMax / 2 + 1)
        tooMany(L, "buffer.istft frames are limited to size 65536",
                "use frames from buffer.stft, at most 32769 bins each");
}

// Charges an inverse of `frames` frames into `n` values: the result
// accumulates the windowed sum in place; the weights, one frame and its
// spectrum are scratch.
void admitSynthesis(lua_State* L, std::size_t frames, std::size_t size, std::size_t n) {
    if (static_cast<double>(n) > kMaxValues)
        tooMany(L, "buffer.istft would hold too many values",
                "pass a shorter length, or use fewer frames or a smaller hop");
    admitBuffer(
        L, static_cast<double>(frames) * (fftWork(double(size)) + 3. * double(size)) + double(n),
        16. * static_cast<double>(n) + 8. * double(size) + 8. * double(size / 2 + 1) * 2 +
            fftScratch(size));
}

// buffer.istft(count, hop, fn [, length]): frame k comes from fn(k) and is
// added as soon as it arrives, so only the result and one frame need to be
// alive. Long freezes and stretches no longer keep a list of every frame.
int istftStream(lua_State* L) {
    arity(L, 3, 4, "use buffer.istft(count, hop, function(k) return frame end [, length])");
    const auto frames =
        count(L, 1, 2, double(kStreamFrames), "use a whole count of 2 to 1048576 frames");
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_settop(L, 4);  // frames go above the arguments; slot 4 stays the length
    constexpr const char* kSame =
        "return complex bins of one size and rate from every call, as buffer.stft makes them";
    const auto next = [&](std::size_t k) {
        lua_pushvalue(L, 3);
        lua_pushinteger(L, static_cast<lua_Integer>(k));
        lua_call(L, 1, 1);
        const auto* f = toBuffer(L, -1);
        if (!f || !f->complex)
            misuse(L, "buffer.istft frame " + std::to_string(k) + " is not complex bins", kSame);
        return f;
    };
    // The first frame fixes the size and rate; it stays on the stack.
    const auto* first = next(1);
    const auto bins = first->size();
    const double rate = first->rate;
    checkSynthesisBins(L, bins);
    const auto size = 2 * (bins - 1);
    const auto hop = count(L, 2, 1, static_cast<double>(size / 2), "use the hop given to stft");
    const auto most = (frames - 1) * hop;
    const auto n = lua_isnoneornil(L, 4) ? most
                                         : count(L, 4, 1, static_cast<double>(most),
                                                 "use a length up to the last centre");
    admitSynthesis(L, frames, size, n);
    return produceBuffer(L, "buffer.istft", [&] {
        auto out = make(L, n, rate);
        Synthesis synth(bins, hop, out->values);
        if (!synth.add(*first, 0)) fftFailed(L, "buffer.istft");
        lua_pop(L, 1);
        for (std::size_t k = 2; k <= frames; ++k) {
            const auto* f = next(k);
            if (f->size() != bins || f->rate != rate)
                misuse(L,
                       "buffer.istft frame " + std::to_string(k) + " has " +
                           std::to_string(f->size()) + " bins at " + show(f->rate) +
                           " Hz; the first had " + std::to_string(bins) + " at " + show(rate) +
                           " Hz",
                       kSame);
            if (!synth.add(*f, k - 1)) fftFailed(L, "buffer.istft");
            const auto bytes = f->bytes;
            lua_pop(L, 1);
            // The frame's own operations checked cancellation; check here too
            // for a function that returns one prepared frame every time.
            admitBuffer(L, 0, 0);
            releasePart(L, bytes);
        }
        synth.finish();
        return out;
    });
}

int istft(lua_State* L) {
    if (lua_type(L, 1) == LUA_TNUMBER) return istftStream(L);
    arity(L, 2, 3, "use buffer.istft(frames, hop [, length])");
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto frames = static_cast<std::size_t>(lua_rawlen(L, 1));
    if (frames < 2 || frames > 16384)
        return misuse(L, "buffer.istft needs 2 to 16384 frames", "use the list from buffer.stft");
    // The list stays an argument, so its handles outlive this call.
    std::vector<const BufferData*> list;
    for (std::size_t k = 1; k <= frames; ++k) {
        lua_rawgeti(L, 1, static_cast<lua_Integer>(k));
        const auto* f = toBuffer(L, -1);
        lua_pop(L, 1);
        if (!f || !f->complex ||
            (k > 1 && (f->size() != list[0]->size() || f->rate != list[0]->rate)))
            return misuse(L, "buffer.istft needs a list of complex frames of one size and rate",
                          "keep each edited frame the same length as buffer.stft made it");
        list.push_back(f);
    }
    const auto bins = list[0]->size();
    const double rate = list[0]->rate;
    checkSynthesisBins(L, bins);
    const auto size = 2 * (bins - 1);
    const auto hop = count(L, 2, 1, static_cast<double>(size / 2), "use the hop given to stft");
    const auto most = (frames - 1) * hop;
    const auto n = lua_isnoneornil(L, 3) ? most
                                         : count(L, 3, 1, static_cast<double>(most),
                                                 "use a length up to the last centre");
    admitSynthesis(L, frames, size, n);
    return produceBuffer(L, "buffer.istft", [&] {
        auto out = make(L, n, rate);
        Synthesis synth(bins, hop, out->values);
        for (std::size_t k = 0; k < frames; ++k)
            if (!synth.add(*list[k], k)) fftFailed(L, "buffer.istft");
        synth.finish();
        return out;
    });
}
}  // namespace

void binding::addTransforms(lua_State* L) {
    method(L, "filter", guarded<filter>);
    method(L, "fft", guarded<fft>, 0);
    method(L, "ifft", guarded<fft>, 1);
    method(L, "rfft", guarded<fft>, 2);
    method(L, "irfft", guarded<fft>, 3);
    method(L, "convolve", guarded<convolve>);
    method(L, "resample", guarded<resample>);
    method(L, "interp", guarded<interp>);
    method(L, "stft", guarded<stft>);
    method(L, "istft", guarded<istft>);
}

}  // namespace supple::music::detail

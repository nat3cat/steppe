// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One stereo block and the fixed delays a plan's signals run through.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "playback/buffer_pool.h"
#include "supple/base/rt.h"
#include "supple/model/objects.h"

namespace supple::engine::detail {

inline double dbToGain(double db) {
    return db <= model::kSilenceDb ? 0.0 : std::pow(10.0, db / 20.0);
}

// A take's channel mode on one frame of its source.
inline void applyChannelMode(model::ChannelMode mode, float& l, float& r) SUPPLE_RT {
    switch (mode) {
        case model::ChannelMode::Normal:
            break;
        case model::ChannelMode::ReverseStereo:
            std::swap(l, r);
            break;
        case model::ChannelMode::MonoMix:
            l = r = 0.5f * (l + r);
            break;
        case model::ChannelMode::Left:
            r = l;
            break;
        case model::ChannelMode::Right:
            l = r;
            break;
    }
}

// What waits in a full line of `length`, whose oldest sample is at `pos`, into an empty one of
// another length: the newest of it, at the end, so that each sample arrives when the new length
// says.
inline void takeWaiting(std::vector<float>& to, std::int64_t length, const std::vector<float>& from,
                        std::int64_t fromLength, std::size_t pos) SUPPLE_RT {
    const auto n = static_cast<std::size_t>(fromLength);
    const auto kept = static_cast<std::size_t>(std::min(length, fromLength));
    const std::size_t first = n == 0 ? 0 : (pos + n - kept) % n;
    const std::size_t run = std::min(kept, n - first);
    float* const out = to.data() + (static_cast<std::size_t>(length) - kept);
    std::copy_n(from.data() + first, run, out);
    std::copy_n(from.data(), kept - run, out + run);
}

// A fixed-length delay for one stereo signal (allocated at compile time).
struct Delay {
    std::int64_t length = 0;
    std::vector<float> buf[2];
    std::size_t pos = 0;
    void init(std::int64_t n) {
        length = n;
        for (auto& b : buf) zeroed(b, static_cast<std::size_t>(std::max<std::int64_t>(n, 1)));
        pos = 0;
    }
    void clear() SUPPLE_RT {
        for (auto& b : buf) std::fill(b.begin(), b.end(), 0.0f);
        pos = 0;
    }
    void takeFrom(const Delay& o) SUPPLE_RT {
        for (int c = 0; c < 2; ++c) takeWaiting(buf[c], length, o.buf[c], o.length, o.pos);
    }
    // Takes `frames` samples of L/R and hands each delayed pair, in order, to
    // `out(i, l, r)`; frame i's input is stored before `out` sees frame i.
    // The line advances once a call, a run up to each wrap at a time.
    template <class Out>
    void stream(const float* l, const float* r, std::uint32_t frames, Out&& out) SUPPLE_RT {
        if (length == 0) {
            for (std::uint32_t i = 0; i < frames; ++i) out(i, l[i], r[i]);
            return;
        }
        const auto n = static_cast<std::size_t>(length);
        float* bl = buf[0].data();
        float* br = buf[1].data();
        for (std::uint32_t i = 0; i < frames;) {
            const auto run = static_cast<std::uint32_t>(std::min<std::size_t>(frames - i, n - pos));
            for (std::uint32_t j = 0; j < run; ++j) {
                const float dl = bl[pos + j], dr = br[pos + j];
                bl[pos + j] = l[i + j];
                br[pos + j] = r[i + j];
                out(i + j, dl, dr);
            }
            i += run;
            pos = pos + run == n ? 0 : pos + run;
        }
    }
    // In place on `frames` samples of L/R.
    void process(float* l, float* r, std::uint32_t frames) SUPPLE_RT {
        stream(l, r, frames, [l, r](std::uint32_t i, float dl, float dr) SUPPLE_RT {
            l[i] = dl;
            r[i] = dr;
        });
    }
};

// A fixed-length delay for one channel (an auxiliary channel, ADR-0020).
struct MonoDelay {
    std::vector<float> buf;
    std::size_t pos = 0;
    std::int64_t length = 0;
    void init(std::int64_t n) {
        length = n;
        zeroed(buf, static_cast<std::size_t>(std::max<std::int64_t>(n, 1)));
        pos = 0;
    }
    void clear() SUPPLE_RT {
        std::fill(buf.begin(), buf.end(), 0.0f);
        pos = 0;
    }
    void takeFrom(const MonoDelay& o) SUPPLE_RT {
        takeWaiting(buf, length, o.buf, o.length, o.pos);
    }
    void process(float* x, std::uint32_t frames) SUPPLE_RT {
        if (length == 0) return;
        const auto n = static_cast<std::size_t>(length);
        for (std::uint32_t i = 0; i < frames; ++i) {
            const float d = buf[pos];
            buf[pos] = x[i];
            x[i] = d;
            pos = pos + 1 == n ? 0 : pos + 1;
        }
    }
};

// A compensation delay of held control values (ADR-0096): the modulation
// edge's, in doubles so a value arrives as the rack computed it.
struct ModDelay {
    std::vector<double> buf;
    std::size_t pos = 0;
    std::int64_t length = 0;
    double last = 0;  // that it let out
    void init(std::int64_t n) {
        length = n;
        buf.assign(static_cast<std::size_t>(std::max<std::int64_t>(n, 1)), 0.0);
        pos = 0;
    }
    void clear() SUPPLE_RT {
        std::fill(buf.begin(), buf.end(), 0.0);
        pos = 0;
        last = 0;
    }
    // What waits in `from` goes on waiting here, for the same frames of the song, which what it is
    // for now plays `later` frames later. A value stands until the next one that there is.
    void takeFrom(const ModDelay& from, std::int64_t later) SUPPLE_RT {
        last = from.last;
        pos = 0;
        double value = last;
        for (std::int64_t i = 0; i < length; ++i) {
            const std::int64_t at = i - later;
            if (at >= 0 && at < from.length)
                value = from.buf[(from.pos + static_cast<std::size_t>(at)) %
                                 static_cast<std::size_t>(from.length)];
            buf[static_cast<std::size_t>(i)] = value;
        }
    }
    // `out[i]` is `in[i]` from `length` frames earlier.
    void process(const double* in, double* out, std::uint32_t frames) SUPPLE_RT {
        if (length == 0) {
            std::copy_n(in, frames, out);
            if (frames > 0) last = in[frames - 1];
            return;
        }
        const auto n = static_cast<std::size_t>(length);
        for (std::uint32_t i = 0; i < frames; ++i) {
            const double d = last = buf[pos];
            buf[pos] = in[i];
            out[i] = d;
            pos = pos + 1 == n ? 0 : pos + 1;
        }
    }
};

struct Stereo {
    std::vector<float> l, r;
    void init(std::size_t n) {
        zeroed(l, n);
        zeroed(r, n);
    }
    void clear(std::uint32_t n) SUPPLE_RT {
        std::fill_n(l.begin(), n, 0.0f);
        std::fill_n(r.begin(), n, 0.0f);
    }
    void copyFrom(const Stereo& o, std::uint32_t n) SUPPLE_RT {
        std::copy_n(o.l.begin(), n, l.begin());
        std::copy_n(o.r.begin(), n, r.begin());
    }
};

// The channels a chain of plug-ins runs on, in place: its pair, and those beside it, which only
// pins reach (ADR-0020).
struct ChainAudio {
    Stereo& pair;
    std::span<std::vector<float>> more = {};
    int channels() const SUPPLE_RT { return 2 + static_cast<int>(more.size()); }
    float* channel(int c) const SUPPLE_RT {
        return c == 0   ? pair.l.data()
               : c == 1 ? pair.r.data()
                        : more[static_cast<std::size_t>(c - 2)].data();
    }
    void clear(std::uint32_t n) const SUPPLE_RT {
        pair.clear(n);
        for (auto& x : more) std::fill_n(x.begin(), n, 0.0f);
    }
    // Without its first `skipped` frames: the `n` behind them come to its start.
    void skip(std::uint32_t skipped, std::uint32_t n) const SUPPLE_RT {
        for (int c = 0; skipped > 0 && c < channels(); ++c)
            std::copy(channel(c) + skipped, channel(c) + skipped + n, channel(c));
    }
};

}  // namespace supple::engine::detail

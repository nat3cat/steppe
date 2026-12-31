// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Implicit console stages. All state is owned by the source strip's executor.
#pragma once
#include <algorithm>
#include <cmath>
#include <type_traits>
#include "playback/level_mark.h"
#include "playback/pan.h"
#include "supple/console/console9.h"
#include "supple/console/everyconsole.h"
#include "supple/model/objects.h"

namespace supple::engine::detail {
// Gain and native pan ramps match the library's advance-before-sample rule.
// Evaluating controls separately lets mute ramp even under continuous automation.
struct ControlRamp {
    double value = 0, target = 0, step = 0;
    std::uint32_t left = 0;
    void set(double v, std::uint32_t n) SUPPLE_RT {
        if (v == target && (n || !left)) return;
        target = v;
        left = n;
        if (n)
            step = (v - value) / n;
        else
            value = v;
    }
    double next() SUPPLE_RT {
        if (left && --left)
            value += step;
        else if (!left)
            value = target;
        return value;
    }
};
// The fader, the pan matrix's four coefficients (ADR-0019) and the mute gate.
struct FaderControl {
    ControlRamp gain, gate;
    ControlRamp pan[4];  // ll, rl, lr, rr
    bool valid = false;
    // Automation is followed to the sample, but where the song jumped while this is heard, or where
    // someone set what it follows, it is caught up with: how many frames are left for that.
    std::uint32_t catchUp = 0;
    std::uint64_t mark = 0;  // LevelMark, of the last block
    void follow(const LevelMark& now, std::uint32_t frames) SUPPLE_RT {
        if (now.value() != mark) catchUp = frames;
        mark = now.value();
    }
    void set(double g, const PanMatrix& m, bool muted, bool automated,
             std::uint32_t frames) SUPPLE_RT {
        const double c[4] = {m.ll, m.rl, m.lr, m.rr};
        if (!valid) {
            gain.value = gain.target = g;
            for (int i = 0; i < 4; ++i) pan[i].value = pan[i].target = c[i];
            gate.value = gate.target = muted ? 0 : 1;
            catchUp = 0;
            valid = true;
        }
        const std::uint32_t way = automated ? catchUp : frames;
        catchUp = automated ? catchUp - std::min(catchUp, 1u) : 0;
        gain.set(g, way);
        for (int i = 0; i < 4; ++i) pan[i].set(c[i], way);
        gate.set(muted ? 0 : 1, frames);
    }
    struct Level {
        double gain, gate;
        PanMatrix pan;
    };
    Level next() SUPPLE_RT {
        const double g = gate.next();
        return {gain.next() * g, g, {pan[0].next(), pan[1].next(), pan[2].next(), pan[3].next()}};
    }
    // Controls are constant between callbacks unless an envelope or modulation
    // drives them. A static edit can still be ramping towards its new target.
    void run(std::uint32_t n, bool varying, auto update, auto render) SUPPLE_RT {
        if (!n) return;
        if (!varying) {
            update(0);
            if (!(gain.left || gate.left || pan[0].left || pan[1].left || pan[2].left ||
                  pan[3].left)) {
                render(0, n, next());
                return;
            }
        }
        for (std::uint32_t i = 0; i < n; ++i) {
            if (varying) update(i);
            render(i, i + 1, next());
        }
    }
    void reset() SUPPLE_RT { *this = {}; }
};
// A stereo sample through a pan matrix.
inline void applyPan(const PanMatrix& m, float l, float r, double& ol, double& or_) SUPPLE_RT {
    const double a = std::isfinite(l) ? double(l) : 0, b = std::isfinite(r) ? double(r) : 0;
    ol = m.ll * a + m.rl * b;
    or_ = m.lr * a + m.rr * b;
}
// The strip's polarity and mono switches (docs/specs/session-model.md). A
// switch ramps over the smoothing time like mute (polarity through silence),
// so it never clicks.
struct UtilityControl {
    ControlRamp polarity, mono;
    bool valid = false;
    void set(bool invert, bool sum, std::uint32_t frames) SUPPLE_RT {
        if (!valid) {
            polarity.value = polarity.target = invert ? -1 : 1;
            mono.value = mono.target = sum ? 1 : 0;
            valid = true;
        }
        polarity.set(invert ? -1 : 1, frames);
        mono.set(sum ? 1 : 0, frames);
    }
    bool transparent() const SUPPLE_RT {
        return !polarity.left && !mono.left && polarity.value == 1 && mono.value == 0;
    }
    void process(float* l, float* r, std::uint32_t n) SUPPLE_RT {
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto g = static_cast<float>(polarity.next());
            const auto m = static_cast<float>(mono.next());
            const float mid = .5f * (l[i] + r[i]);
            l[i] = (l[i] + (mid - l[i]) * m) * g;
            r[i] = (r[i] + (mid - r[i]) * m) * g;
        }
    }
    void reset() SUPPLE_RT { *this = {}; }
};

// A console stage: the encode at the end of a strip or send, or the decode at a
// buss's or master's input, running one of the eight project algorithms at Unity
// staging. None and Console9 are console9.h's stages (None is the linear one);
// the rest are everyconsole.h's. Every choice is a plain value: no allocation.
template <bool Encode>
struct ConsoleStage {
    using Algorithm = model::ConsoleAlgorithm;
    // One algorithm's state. Both kinds of stage are kept so a switch is a
    // value copy; only the one the algorithm names runs.
    struct Slot {
        std::conditional_t<Encode, console9::Channel, console9::Buss> console9;
        std::conditional_t<Encode, everyconsole::Encode, everyconsole::Decode> every;
        Algorithm algorithm = Algorithm::Console9;

        static bool native(Algorithm a) SUPPLE_RT {
            return a == Algorithm::None || a == Algorithm::Console9;
        }
        static everyconsole::Algorithm everyOf(Algorithm a) SUPPLE_RT {
            switch (a) {
                case Algorithm::SinAsin:
                    return everyconsole::Algorithm::SinAsin;
                case Algorithm::Console6:
                    return everyconsole::Algorithm::Console6;
                case Algorithm::Console7:
                    return everyconsole::Algorithm::Console7;
                case Algorithm::BShifty:
                    return everyconsole::Algorithm::BShifty;
                case Algorithm::ConsoleZero:
                    return everyconsole::Algorithm::ConsoleZero;
                default:
                    return everyconsole::Algorithm::Original;
            }
        }
        void stage() SUPPLE_RT {
            console9.setStaging(console::Staging::Unity);
            every.setStaging(console::Staging::Unity);
        }
        void reset(console::Seeds s) SUPPLE_RT {
            console9.reset(s);
            every.reset(s);
        }
        // Switch to `a` at the next sample. The dither streams continue: an
        // everyconsole stage hands its stream words to Console 9. Console 9 does
        // not expose its own, so a stage leaving it continues the everyconsole
        // stream it last ran (its seeds if none).
        void select(Algorithm a, double gain) SUPPLE_RT {
            if (native(a)) {
                if (!native(algorithm)) {
                    console9.reset(every.streams());
                    console9.set(gain);
                }
                console9.setLinear(a == Algorithm::None);
            } else {
                every.setAlgorithm(everyOf(a));
            }
            algorithm = a;
        }
        void sample(float l, float r, float& ol, float& or_, double gain, bool changed) SUPPLE_RT {
            if (native(algorithm)) {
                const float* in[] = {&l, &r};
                float* out[] = {&ol, &or_};
                if (changed) console9.set(gain);
                console9.process(in, out, 1);
            } else {
                every.sample(l, r, ol, or_, gain);
            }
        }
    };
    Slot current, previous;
    console::Seeds seeds;
    Algorithm algorithm = Algorithm::Console9;
    std::uint32_t left = 0, span = 1;
    double lastGain = 1, fadeFrom = 0;
    // Unity staging: the strip pans before the encode.
    void init(console::Seeds s, Algorithm a) {
        seeds = s;
        algorithm = a;
        current.stage();
        previous.stage();
        current.console9.set(1);
        current.reset(s);
        current.algorithm = a;
        current.select(a, 1);
    }
    void reset() SUPPLE_RT {
        left = 0;
        current.reset(seeds);
        previous.reset(seeds);
    }
    // Continue `old` (the stage this one replaces in a rebuilt plan). A new
    // algorithm crossfades from the old one over `frames`; switching back to
    // the one a fade is leaving reverses that fade from the mix heard.
    void carry(const ConsoleStage& old, std::uint32_t frames) SUPPLE_RT {
        current = old.current;
        lastGain = old.lastGain;
        if (algorithm != old.algorithm) {
            previous = old.current;
            fadeFrom = 0;
            if (old.left && algorithm == old.previous.algorithm) {
                current = old.previous;
                fadeFrom = (1 - old.fadeFrom) * old.left / old.span;
            }
            left = span = frames;
        } else {
            previous = old.previous;
            left = old.left;
            span = old.span;
            fadeFrom = old.fadeFrom;
        }
        current.select(algorithm, lastGain);
    }
    void sample(float l, float r, float& ol, float& or_, double gain = 1) SUPPLE_RT {
        // Sample-accurate controls, including the pre-encode mute ramp.
        const bool changed = gain != lastGain;
        current.sample(l, r, ol, or_, gain, changed);
        if (left) {
            float pl, pr;
            previous.sample(l, r, pl, pr, gain, changed);
            const float t = static_cast<float>(fadeFrom + (1 - fadeFrom) * (span - --left) / span);
            ol = pl + (ol - pl) * t;
            or_ = pr + (or_ - pr) * t;
        }
        lastGain = gain;
    }
    // A constant-gain span can go through either kind in one call. During
    // an algorithm crossfade the two stages still advance sample by sample.
    void process(float* l, float* r, std::uint32_t n, double gain = 1) SUPPLE_RT {
        if (left || n <= 1) {
            for (std::uint32_t i = 0; i < n; ++i) sample(l[i], r[i], l[i], r[i], gain);
            return;
        }
        const float* in[] = {l, r};
        float* out[] = {l, r};
        if (Slot::native(current.algorithm)) {
            if (lastGain != gain) current.console9.set(gain);
            current.console9.process(in, out, n);
        } else {
            current.every.process(in, out, n, gain);
        }
        lastGain = gain;
    }
};
using ConsoleEncode = ConsoleStage<true>;
using ConsoleDecode = ConsoleStage<false>;
}  // namespace supple::engine::detail

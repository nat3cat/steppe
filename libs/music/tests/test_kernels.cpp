// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The per-sample kernels in src/*.inc run in the score renderer and are
// written into every generated instrument. Pin the generated scripts, and
// check the one place where the two sides still compute differently.
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

using namespace supple;

namespace live {
using std::max;
#include "../src/envelope.inc"
}  // namespace live

namespace {
struct Rig {
    time::TimeMap tempo;  // 120 bpm, a beat is half a second
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    music::Program program(std::string_view source) const {
        return requireValue(music::compile(source, context));
    }
};
}  // namespace

TEST_CASE("music kernels: every generator 1 script keeps its exact bytes") {
    // Each voice reaches at least one shared kernel. The script name is a
    // digest of the whole generated script apart from its vendor ID, so any
    // change of spacing, naming or order in a kernel's text changes it.
    const struct {
        std::string_view voice, script;
    } cases[] = {
        {"saw(pitch*(1+.01*sine(5)))*adsr(.01,.1,.6,.3)", "music_cf00399a7098eacb28f35053c0ae04cf"},
        {"square(-pitch*(1+.3*sine(3)))*adsr(.02,.05,.5,0)",
         "music_ac551ec647f6c6c20ca21ee1ac57a0d7"},
        {"resonate(.3*sine(3*pitch),pitch,10,velocity)", "music_b6a303d820b1a5c2cde51a2fa3e5cb4b"},
        {"resonate(noise()*decay(.01),pitch*(1+.1*sine(3)),.2+.1*sine(2))",
         "music_7aa838eb71cc9d3cda78c0c8bb86fac0"},
        {"bandpass(saw(pitch),800+600*sine(2),4)*adsr(.01,.2,.4,.2)",
         "music_02cc5a8b2420ab7b45cf95fcb3be7cee"},
        {"lowpass(saw(pitch),2000*drift(3)+2500,.7+.3*sine(1))",
         "music_718a9688c6505c59302571858314632d"},
        {"highpass(saw(pitch),300+5000*drift(8)^2,2)", "music_5d9bdc9afaf8f6603e80f1a95ace614e"},
        {"lowpass(noise(),1000+500*drift(2))", "music_08473684e42bbeb57594f40411c12c1b"},
        {"highpass(saw(pitch),300+100*sine(7))", "music_4cfd71f9fe70dfb50bff8dd5b6353242"},
        {"stereo(lowpass(saw(pitch),800),highpass(square(pitch),900,.3))*adsr(.05,.1,.7,.5)",
         "music_29d9fb1718409691614e80a63790008c"},
    };
    const Rig r;
    for (const auto& c : cases) {
        CAPTURE(c.voice);
        const auto program =
            r.program("local v=instrument('A'," + std::string(c.voice) + ")\nplay(v,0,57,1)");
        const auto made = requireValue(music::instrument(program, "A"));
        CHECK(made.generator == 1);
        CHECK(made.script == c.script);
    }
}

TEST_CASE("music kernels: the score's ADSR is the live envelope, its release within rounding") {
    // Before the release the renderer calls the live function itself. It
    // ramps the release in frames from the known release frame; the live
    // script ramps in seconds since the release.
    const struct {
        double a, d, s, r;
    } shapes[] = {{.01, .03, .6, .2}, {.1, .1, .75, .2}, {0, 0, 1, .05}, {.02, .05, .5, 0}};
    for (double rate : {44100., 48000., 96000.}) {
        Rig r;
        r.context.sampleRate = rate;
        for (const auto& e : shapes) {
            CAPTURE(rate);
            CAPTURE(e.a);
            const auto num = [](double x) { return std::to_string(x); };
            // The key lifts after .06 s, a whole number of frames at each rate
            // and inside a processing block.
            const auto program = r.program("emit(adsr(" + num(e.a) + "," + num(e.d) + "," +
                                           num(e.s) + "," + num(e.r) + "),0,.12,1)");
            const auto audio = requireValue(music::render(program));
            const auto& x = audio.channels[0];
            const double gate = .06;
            const auto lifted = static_cast<std::size_t>(std::lround(gate * rate));
            // Leave out the renderer's own 2 ms end taper.
            const auto until = std::min(
                x.size(), static_cast<std::size_t>(std::lround((gate + e.r) * rate - .003 * rate)));
            double furthest = 0;
            for (std::size_t f = 0; f < until; ++f) {
                const double t = static_cast<double>(f) / rate;
                if (f < lifted) {
                    REQUIRE(x[f] == static_cast<float>(live::envelope(t, -1, e.a, e.d, e.s, e.r)));
                    continue;
                }
                const double heard =
                    live::envelope(t, static_cast<double>(lifted) / rate, e.a, e.d, e.s, e.r);
                furthest = std::max(furthest, std::abs(static_cast<double>(x[f]) - heard));
            }
            CHECK(furthest < 1e-7);
        }
    }
}

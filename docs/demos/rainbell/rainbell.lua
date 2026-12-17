-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Rainbell • a small bell that rain plays.
-- One playable voice built around a component, then an 18-beat phrase
-- (written for 92 bpm, 4/4).
--
-- The bell is a tuned resonator written in C++ below. A drop of filtered
-- noise sets it ringing. The harder the drop, the more energy the bell
-- holds and the higher it sounds; as it rings out the pitch settles into
-- tune. Nothing draws that glide: it comes from the bell's own energy, so
-- a soft touch stays almost still and a hard one sinks audibly.

-- Two coupled pairs of state rotate like a pendulum. Each step turns the
-- pair by the pitch's angle and shrinks it by the ring time, so the
-- resonator cannot grow on its own whatever the pitch does. The upper
-- mode sits a little above a tenth (2.76x), dies three times faster and
-- fades away before it would reach Nyquist on the top keys.
local plate = component [[
struct Rainbell : Processor {
    double u = 0;  // fundamental, two rotating halves
    double v = 0;
    double p = 0;  // upper mode
    double q = 0;
    double process(double drop, double hz, double ring, double bend) {
        const double nyq = 0.45 * rate;
        // Stored energy lifts the pitch: half of `bend` at amplitude 0.45.
        const double e = u * u + v * v + p * p + q * q;
        const double lift = 1 + clamp(bend, -0.1, 0.1) * e / (0.2 + e);
        const double f1 = clamp(hz * lift, 20, nyq);
        const double hi = 2.76 * f1;
        const double fade = clamp((nyq - hi) / (0.08 * rate), 0, 1);
        const double f2 = min(hi, nyq);
        // ring is seconds to fall 60 dB.
        const double t60 = clamp(ring, 0.02, 30);
        const double r1 = exp(-6.907755 / (t60 * rate));
        const double r2 = exp(-6.907755 / (0.3 * t60 * rate));
        const double w1 = 6.283185307179586 * f1 / rate;
        const double w2 = 6.283185307179586 * f2 / rate;
        const double c1 = r1 * cos(w1);
        const double s1 = r1 * sin(w1);
        const double c2 = r2 * cos(w2);
        const double s2 = r2 * sin(w2);
        const double nu = c1 * u - s1 * v + drop;
        v = s1 * u + c1 * v;
        u = nu;
        const double np = c2 * p - s2 * q + 0.7 * fade * drop;
        q = s2 * p + c2 * q;
        p = np;
        return tanh(u + 0.5 * fade * p);
    }
};
]]

local ring   = knob("Ring",   2.2,  0.2,  8)    -- seconds to fall 60 dB at A4
local bend   = knob("Bend",   0.025, -0.03, 0.08) -- pitch lift per stored energy
local rain   = knob("Rain",   0,    0,    1)    -- patter that keeps a held key singing
local bright = knob("Bright", 0.5,  0,    1)    -- how sharp the drop is

-- Keep the keyboard even: low bells ring longer, the top ones shorter,
-- within 0.3x and 1.6x of Ring.
local ratio = pitch / 440
local keyRing = ring * min(1.6, max(0.3, ratio ^ -0.35))

-- The drop: a 2.5 ms splash of noise, brighter with touch, without the
-- rumble below the note. Velocity^1.5 gives about 21 dB from .2 to 1.
local cut = min(16000, pitch * (3 + 12 * bright * velocity))
local splash = highpass(lowpass(noise(), cut), pitch * 0.5) * decay(0.0025)
local drop = splash * velocity ^ 1.5 * 0.17

-- Rain: sparse patter while the key is down, from a second noise source
-- gated by the positive peaks of a slow random drift.
local patter = rain * 0.03 * highpass(noise(), pitch) * max(0, drift(18)) ^ 3

local bell = instrument("Rainbell",
    plate(drop + patter, pitch, keyRing, bend) * adsr(0.001, 0, 1, 1.5),
    {gain = 0.3, voices = 12, dynamics = "articulation",
     words = {
         plink   = {Ring = -1.4, Bend = 0.04, Bright = 0.3},  -- a short bright drop that sinks
         toll    = {Ring = 3, Bend = 0.03},                   -- long, slow settling
         glass   = {Bend = -0.04, Bright = 0.4},              -- rises into tune
         drizzle = {Rain = 0.7},                              -- rain keeps it ringing
     }})

-- @example
-- D lydian. Drops at the window, a tune, a low toll, and the rain again.
local function drop_at(at, key, dur, touch, word, pan)
    play(bell, at, key, dur, {gain = 0.26, velocity = touch, word = word, pan = pan})
end

-- Bar 1: the first drops, then the tune over a quiet low D.
drop_at(0.00, "A5",  0.5,  0.28, "plink",  0.45)
drop_at(0.50, "E6",  0.5,  0.22, "plink", -0.35)
drop_at(1.25, "A5",  0.5,  0.34, "plink",  0.30)
drop_at(2.00, "D3",  3.5,  0.55, "toll",  -0.10)
drop_at(2.00, "D5",  2.0,  0.62, nil,      0.00)
drop_at(3.00, "F#5", 1.0,  0.50, nil,      0.10)

-- Bar 2: the tune steps down; one stray drop.
drop_at(4.00, "E5",  1.5,  0.58, "glass", -0.05)
drop_at(5.50, "A4",  0.5,  0.40, nil,      0.15)
drop_at(6.00, "B4",  1.0,  0.52, nil,     -0.10)
drop_at(6.75, "E6",  0.25, 0.20, "plink",  0.50)
drop_at(7.00, "C#5", 1.0,  0.50, nil,      0.05)

-- Bar 3: a hard low toll. Listen to it sink into tune under the B.
drop_at(8.00, "G2",  4.0,  0.90, "toll",  -0.15)
drop_at(8.00, "B5",  1.5,  0.75, nil,      0.10)
drop_at(9.50, "G#5", 0.5,  0.50, "glass",  0.20)
drop_at(10.0, "A5",  2.0,  0.60, "drizzle", 0.00)
drop_at(10.5, "F#6", 0.25, 0.18, "plink",  0.55)
drop_at(11.25, "E6", 0.25, 0.20, "plink", -0.50)

-- Bar 4: home, held in the rain; the last drops reach the top keys.
drop_at(12.0, "D3",  3.0,  0.50, "toll",  -0.10)
drop_at(12.0, "F#5", 1.0,  0.45, nil,      0.10)
drop_at(13.0, "E5",  0.5,  0.40, nil,     -0.05)
drop_at(13.5, "D5",  2.5,  0.55, "drizzle", 0.00)
drop_at(14.5, "A6",  0.2,  0.15, "plink",  0.60)
drop_at(15.0, "E7",  0.2,  0.12, "plink", -0.60)

echo(seconds(0.75), 0.25, 0.12)
room(2.4, 0.22)
master(0.85)

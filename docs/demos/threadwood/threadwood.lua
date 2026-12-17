-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Threadwood • a plucked string with three open strings ringing beside it.
-- One playable voice built around a waveguide component, then a 32-beat
-- duet for that one voice (written for 72 bpm, 4/4, D major).
--
-- The string is a delay line one period long, closed through a gentle
-- loss filter: a pluck of filtered noise goes round and round, losing a
-- little top and a little level each trip. Beside it, three open strings
-- tuned to D2, A2 and D3 are fed from the bridge. They answer only the
-- notes that share their harmonics, so a D or an A leaves a faint halo
-- after it and a C# or a G does not.

-- How the delay calls behave: delay(in, seconds, maxSeconds[, feedback])
-- reads `seconds` back BEFORE it pushes, interpolating linearly, and never
-- reads less than one sample. With a feedback amount it pushes
-- in + feedback * (what it just read), so the call is a whole comb.
local strand = component [[
struct Threadwood : Processor {
    double s = 0;  // the sample that entered the string on the last step
    double h = 0;  // the previous sample read off the string (loss filter)
    double b = 0;  // the open strings, warmed by a one-pole low-pass
    double process(double pluck, double hz, double ring, double halo) {
        // Musical range A1..C7 (55..2100 Hz); never above a fifth of the rate.
        const double f = clamp(hz, 55, min(2100, 0.2 * rate));
        const double period = rate / f;
        // Pluck a seventh of the way along: this notches the 7th harmonic.
        const double e = pluck - 0.92 * delay(pluck, 0.142857 / f, 0.004);
        // ring: seconds to fall 60 dB. Short rings are also darker (muted).
        const double t60 = clamp(ring, 0.05, 20);
        const double loss = clamp((0.5 - 0.035 * t60) * 300 / (150 + f), 0.04, 0.5);
        const double g = exp(-6.907755 / (t60 * f));
        // One loop = 1 sample held in s + the read + `loss` samples of the
        // filter, so the read is period - 1 - loss: the loop is in tune.
        const double d = delay(s, (period - 1 - loss) / rate, 0.019);
        // Two-tap loss filter: gain 1 at DC, never above 1, times g < 1.
        const double y = g * ((1 - loss) * d + loss * h);
        h = d;
        s = y + e;
        // Open strings D2, A2, D3: combs with their own feedback (each falls
        // 60 dB in about 2.5 s). The drive is small; a comb's peak gain is
        // 1 / (1 - feedback), at most 56 here.
        const double drive = 0.03 * clamp(halo, 0, 1) * y;
        const double open = delay(drive, 0.013621, 0.014, 0.965)
            + delay(drive, 0.0090909, 0.0095, 0.975)
            + delay(drive, 0.0068105, 0.007, 0.982);
        b += (1 - exp(-15079.64 / rate)) * (open - b);
        return tanh(0.9 * y + b);
    }
};
]]

local ring = knob("Ring", 3.5, 0.3, 12)  -- seconds to fall 60 dB around A3
local halo = knob("Halo", 0.6, 0, 1)     -- how much the open strings answer
local tone = knob("Tone", 0.5, 0, 1)     -- how bright the pluck is

-- Even out the keyboard: low strings ring a little longer, high ones a
-- little shorter (0.5x..1.5x of Ring), and low plucks get more push.
local keyRing = ring * min(1.5, max(0.5, (pitch / 220) ^ -0.25))
local level = min(2.5, max(0.5, (440 / pitch) ^ 0.5))

-- The pluck: 1.5 ms of noise, opened by Tone and touch. Velocity^1.3 gives
-- about 18 dB between a touch of 0.2 and 1.
local cut = min(14000, 400 + pitch * (2 + 10 * tone * velocity))
local pluck = lowpass(noise(), cut) * decay(0.0015) * (0.9 * level) * velocity ^ 1.3

local threadwood = instrument("Threadwood",
    strand(pluck, pitch, keyRing, halo) * adsr(0.002, 0, 1, 0.35),
    {gain = 0.3, voices = 12, dynamics = "articulation",
     words = {
         muted = {Ring = -3, Tone = -0.3},   -- palm on the string: short and dark
         bloom = {Ring = 3, Halo = 0.4},     -- let it ring; the open strings swell
         glint = {Tone = 0.45},              -- nail near the bridge: bright
         thumb = {Tone = -0.35},             -- flesh of the thumb: round and soft
     }})

-- @example
-- A duet for one instrument. Bars 1-4: the high voice sings, the low
-- voice answers. Bars 5-8: the low voice takes the tune and the high
-- voice comments, first muted, then in thirds over the cadence.
-- Harmony: D | Bm | G | A | D/F# | G | Em A | D.

-- Each entry: beat, key, beats, touch, word.
local high = {
    -- bar 1
    {0.0, "A4", 1.5, 0.62}, {1.5, "F#4", 0.5, 0.45}, {2.0, "A4", 1.0, 0.55},
    {3.0, "D5", 1.0, 0.70, "glint"},
    -- bar 2
    {4.0, "C#5", 1.5, 0.66}, {5.5, "B4", 0.5, 0.48}, {6.0, "F#4", 2.0, 0.55},
    -- bar 3
    {8.0, "G4", 1.0, 0.52}, {9.0, "B4", 1.0, 0.58}, {10.0, "D5", 1.5, 0.68},
    {11.5, "E5", 0.5, 0.56},
    -- bar 4
    {12.0, "C#5", 2.0, 0.72}, {14.0, "A4", 2.0, 0.50, "bloom"},
    -- bar 5: muted comments over the low tune
    {16.5, "A5", 0.5, 0.42, "glint"}, {17.0, "F#5", 0.5, 0.38, "muted"},
    {17.5, "E5", 0.5, 0.36, "muted"}, {18.0, "D5", 1.0, 0.40, "muted"},
    -- bar 6
    {20.0, "B4", 1.0, 0.45}, {21.0, "D5", 1.0, 0.50}, {22.0, "G5", 1.5, 0.60},
    {23.5, "F#5", 0.5, 0.48},
    -- bar 7: a counterline over the low voice
    {24.0, "G5", 1.5, 0.62}, {25.5, "F#5", 0.5, 0.50}, {26.0, "E5", 1.0, 0.56},
    {27.0, "G5", 1.0, 0.58},
    -- bar 8
    {28.0, "F#5", 4.0, 0.60, "bloom"},
}

local low = {
    -- bar 1
    {0.0, "D3", 1.5, 0.60, "bloom"}, {1.5, "A3", 0.5, 0.40, "thumb"},
    {2.0, "D4", 2.0, 0.50, "thumb"},
    -- bar 2
    {4.0, "B2", 1.5, 0.58}, {5.5, "F#3", 0.5, 0.40, "thumb"},
    {6.0, "D4", 1.0, 0.52}, {7.0, "C#4", 1.0, 0.48},
    -- bar 3
    {8.0, "G2", 1.5, 0.60}, {9.5, "D3", 0.5, 0.42, "thumb"},
    {10.0, "B3", 2.0, 0.50},
    -- bar 4
    {12.0, "A2", 1.0, 0.62, "bloom"}, {13.0, "E3", 1.0, 0.46}, {14.0, "G3", 1.0, 0.50},
    {15.0, "C#4", 1.0, 0.56},
    -- bar 5: the tune moves down here
    {16.0, "F#3", 1.5, 0.66}, {17.5, "A3", 0.5, 0.52}, {18.0, "D4", 1.0, 0.64},
    {19.0, "E4", 1.0, 0.60},
    -- bar 6
    {20.0, "D4", 1.5, 0.66}, {21.5, "B3", 0.5, 0.50}, {22.0, "G3", 2.0, 0.58},
    -- bar 7
    {24.0, "E3", 1.0, 0.60}, {25.0, "G3", 1.0, 0.54}, {26.0, "A3", 1.0, 0.62},
    {27.0, "C#4", 1.0, 0.64},
    -- bar 8: home, with the lowest open string under it
    {28.0, "D2", 4.0, 0.58, "bloom"}, {28.5, "A3", 3.5, 0.40, "thumb"},
    {29.0, "D4", 3.0, 0.48, "bloom"},
}

-- The two voices sit either side of the middle.
local function part(notes, pan)
    for _, n in ipairs(notes) do
        play(threadwood, n[1], n[2], n[3],
            {gain = 0.4, velocity = n[4], word = n[5], pan = pan})
    end
end
part(high, 0.3)
part(low, -0.3)

room(2.2, 0.18)
master(0.9)

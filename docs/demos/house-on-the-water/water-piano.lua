-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Water Piano • felt hammers and strings made of water.
-- A single playable voice, then a 16 second study for it (32 beats at 120 bpm).

local hammer  = knob("Hammer",  0.50, 0.0, 1.0)  -- waterlogged felt .. hard, bright
local splash  = knob("Splash",  0.50, 0.0, 1.0)  -- how much the surface breaks
local ripple  = knob("Ripple",  0.50, 0.0, 1.0)  -- how far the string bends and laps
local current = knob("Current", 1.10, 0.2, 5.0)  -- waves per second once it settles
local ring    = knob("Ring",    1.00, 0.3, 2.5)  -- time for the water to go still

local low = (pitch / 261.63) ^ -0.5              -- 1 at middle C; bass strings are long and loose
local soft = (1.4 - velocity) * (1.05 - hammer)  -- how much felt is in the blow

-- Surface. Waves start quick at the strike and slow as they spread. Filtered
-- noise makes every strike find the water in a slightly different state.
local drift = lowpass(noise(), 1.6)
local settle = decay(0.3)
local motion = ripple * (sine(current + 4 * settle) + 45 * drift)
local f = pitch * (1 + 0.005 * motion)

-- A water string keeps moving, so the place where we hear it slides along it.
-- Partial k is heard as sin(k * place): the fundamental stays put while the
-- upper partials pass through moving nodes. sin(k * place) comes from the
-- previous two, and loss^(k-1) from nesting, so each partial costs 7 nodes.
local COUNT = 7
local place = 0.50 + 0.32 * motion
local turn = cos(place)
turn = turn + turn                               -- one node fewer than 2 * cos
local s, at = { sin(place) }, { f }
local gap = 1.003 * f                            -- a slightly stretched series
for k = 2, COUNT do
    s[k] = (k == 2) and turn * s[1] or turn * s[k - 1] - s[k - 2]
    at[k] = at[k - 1] + gap
end

-- Softer keys and time both take energy from the upper partials first.
local loss = exp(-(soft + 0.28 * t / ring) / low)
-- Wound bass strings still have partials above the seventh. One moving band.
local strings = 4 * bandpass(saw(f), f * (9 + 5 * motion), 0.8)
for k = COUNT, 2, -1 do strings = loss * (strings + s[k] * sine(at[k])) end
strings = strings + s[1] * (sine(f) + 0.5 * sine(1.0016 * f))

local still = decay(2.9 * ring * low)            -- prompt sound, then aftersound
local body = strings * (still + still * still * still) * attack(0.004 * soft * low)

-- Contact: wood and felt, then the slap of the surface.
local grit, tap = noise(), decay(0.02)
local knock = 1.6 * bandpass(grit, 170, 1.6) * tap
local slap  = bandpass(grit, 3600 * velocity, 0.8) * tap

-- The hole the hammer leaves closes with a rising bubble, and one late drip.
-- Bubbles have further to rise from the long strings, so theirs come later.
local bubble = 760 / low
local plip = sine(bubble * (1 + attack(0.05))) * decay(0.035)
local late = max(0, 50 * t - 8 * low)
local drip = sine(bubble * (1.7 + 0.22 * late)) * late * exp(-late)
local gurgle = bandpass(grit, bubble * (1.5 + 35 * lowpass(noise(), 8)), 16) * settle
local water = splash * (slap + plip + 3 * gurgle + drip)

local piano = instrument("Water Piano",
    (0.3 * body + knock + water) * velocity ^ 1.3 * adsr(0, 0, 1, 0.3))

-- @example
-- Felt pulse near 63 bpm, pushed and held by hand. Seconds in, beats out.
local RATE = bpm() / 60
local function key(at, name, hold, vel)
    local k = midi(name)
    -- Pedal the bass to the next harmony. High strings go still sooner anyway.
    hold = hold * (k < 62 and 0.9 or 0.64)
    local start = at + rand(0, 0.012)
    play(piano, start * RATE, k, hold * RATE, 0.50,
         (k - 64) / 64, vel)
end
local function roll(at, names, hold, vel, gap)
    for i, n in ipairs(names) do
        key(at + (i - 1) * gap, n, hold - (i - 1) * gap, vel * (1 - 0.05 * (i % 2)))
    end
end

-- One low string, alone.
key(0.00, "A1", 4.5, 0.82)

-- The treble key gets four touches, a strike and a reflection.
key(2.10, "E6", 0.9, 0.20)
key(2.62, "E6", 0.9, 0.24)
key(3.12, "E6", 0.9, 0.20)
key(3.60, "E6", 0.9, 0.30)
key(4.10, "E6", 2.0, 1.00)
key(4.78, "E6", 1.2, 0.22)

-- The strike lets the harmony in.
roll(4.10, { "F#2", "C#3", "A3", "E4" }, 2.6, 0.55, 0.055)
key(5.20, "C#6", 1.5, 0.58)
key(5.62, "B5",  1.2, 0.46)
key(6.05, "G#5", 1.6, 0.62)

roll(6.75, { "D2", "A2", "F#3", "C#4" }, 2.7, 0.58, 0.065)
key(7.10, "A5",  1.4, 0.70)
key(7.62, "E5",  1.5, 0.48)
key(7.88, "F#5", 1.4, 0.42)
key(8.14, "C#5", 1.3, 0.38)
key(8.40, "G#4", 1.2, 0.34)

-- Lowest water, highest wave.
key(9.30, "B1", 3.0, 0.90)
roll(9.36, { "F#2", "D3", "A3", "C#4" }, 2.8, 0.62, 0.05)
for i, n in ipairs({ "F#4", "A4", "C#5", "D5", "F#5", "A5", "C#6" }) do
    key(9.62 + 0.125 * i + 0.004 * i * i, n, 1.6, 0.36 + 0.07 * i)
end
key(10.90, "F#6", 1.8, 0.95)
key(11.42, "E6",  1.3, 0.55)
key(11.95, "C#6", 1.3, 0.42)

-- Home, with the repeated key far away.
roll(12.70, { "A1", "E2", "B2", "G#3", "C#4" }, 3.1, 0.46, 0.085)
key(13.35, "B4", 2.4, 0.50)
key(14.00, "E6", 1.2, 0.26)
key(14.58, "E6", 1.3, 0.18)
key(15.24, "A6", 0.7, 0.14)

room(2.6, 0.20)
master(0.70)

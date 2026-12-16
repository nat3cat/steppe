-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local softness = knob("Slow", .63, 0, 1)
local space = knob("Room", .43, 0, 1)
local bow = knob("Drift", .72, 0, 1)
local f = pitch/hz("D4")
local length = .056+.037*softness
local phase = travel(f/length)
local function window(s)
    local u = wrap(phase+s)
    local path = .001+.028*(1+bow*drift(2))
    local env = .5-.5*cos(u*6.283185)
    return sample(length*u+path)*env
end
local cheers = window(0)+window(.5)
local spot = 3200+2110*sine(.38)+540*drift(4)
local noise = highpass(cheers+.76*bandpass(cheers, spot, 1.4), 1190, .61)
local air = attack(.017+space*.71)*noise*(1+.3*drift(4))
local fan = instrument("Flutter", 2*air*adsr(.018, .37, .93, .19), {gain = .95, voices = 6})

-- Leave more level on the keyboard than in the ensemble.
master(.5)

-- @example
-- Start in bar 12. Run two copies of a handful of sound past one
-- another, slowing down to let air through between the fingers.
local function fill(start, duration, volume)
    for i, key in ipairs({53, 57, 61, 64}) do
        play(fan, start+.21*i, key, duration-.21*i, {gain = volume, pan = i%2==0 and -.84 or .84})
    end
end
fill(2, 3.7, .21)
fill(22, 3.7, .135)

for i, key in ipairs({49, 50, 56, 58}) do
    play(fan, 45+i*.81, key, 5.4, {gain = .21, pan = i%2==0 and -.76 or .79})
end
for i, key in ipairs({56, 58, 63, 64, 68}) do
    play(fan, 58+i*.68, key, 5.9-i*.68, {gain = .28, pan = i%2==0 and -.82 or .79})
end
fill(82, 3.25, .186)
fill(102, 4.25, .19)
room(2.5, .38)

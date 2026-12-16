-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Gannet • blow down the piano's high E
-- Catch a little of the hammer in the first breath. The tongue
-- starts flat, then the pitch bends to meet the finger.
local function gannet(start, throat)
    local rate = pitch / 1319.35
    local point = travel(rate * (1 - .00145/.027 * decay(.027)))
    local tremble = .0001 * attack(.34) * sine(4.3)
    local vowel = sample(start + point + tremble)
    local mouth = highpass(highpass(vowel, pitch * .58, 1), pitch * .75, 1.4)
    local tube = bandpass(mouth, pitch, 2.5) + throat * bandpass(mouth, pitch * 2.02, 3)
    return tanh(tube * 3.6) * attack(.010) * adsr(.005, .15, .74, .125)
end

-- @example
local solo = control("Reed", .71, 0, 2.5)
local start = knob("Attack", 4.15, 4.117, 4.28)
local throat = knob("Open", .6, 0, 1)
local voice = instrument("Gannet", gannet(start, throat))

local function sing(beat, key, length, touch, side)
    play(voice, beat, key, length, {gain = solo * touch, pan = side or .1, send = .68})
end

-- The quiet answer, just to the left
sing(5.82, 56, 1.12, .104, -.49)
sing(11.61, 64, .23, .13, -.48)
sing(12.0, 62, .34, .12, -.53)
sing(14, 56, 1.22, .12, -.52)
sing(17.55, 64, .14, .12, -.4)
sing(19.48, 69, .36, .135, -.23)
sing(20.02, 73, .91, .146, -.3)
sing(22.1, 69, .71, .14, -.46)
sing(23.3, 66, .29, .13, -.44)
sing(23.8, 64, .24, .14, -.4)
sing(24.21, 61, 1.21, .142, -.34)
sing(26.14, 62, .73, .132, -.41)
sing(27.39, 66, .52, .13, -.5)
sing(28.16, 64, .36, .125, -.4)
sing(28.61, 59, .35, .12, -.4)
sing(30.12, 57, 1, .138, -.49)
sing(31.73, 68, .24, .136, -.52)
sing(32.15, 64, 1.6, .14, -.32)

-- The pickup and the first statement
sing(1.24, 64, .34, .22)
sing(1.72, 66, .14, .23)
sing(2.04, 69, .94, .38)
sing(3.2, 73, .56, .34)
sing(3.91, 71, .22, .28)
sing(4.27, 69, .70, .32)
sing(5.23, 64, .44, .26)
sing(5.82, 63, 1.65, .35, -.09)
sing(7.83, 61, .27, .3)
sing(8.27, 59, .86, .31)
sing(9.77, 61, .21, .27)
sing(10.03, 64, .82, .36)
sing(11.2, 69, .29, .32)
sing(11.58, 68, .29, .35)
sing(11.96, 66, .53, .3)
sing(12.60, 64, .96, .325)
sing(13.8, 61, 1.32, .28)
sing(15.27, 59, .34, .2)
sing(15.83, 57, 1.72, .26)

-- The bird jumps up an octave. Let the drums fall away.
sing(18.51, 76, .75, .26, .41)
sing(19.42, 78, .38, .245, .35)
sing(19.93, 81, 1.18, .25, .27)
sing(21.76, 73, .14, .28)
sing(22.03, 76, 1.02, .36)
sing(23.2, 73, .36, .34)
sing(23.68, 71, .25, .3)
sing(24.15, 69, .94, .34)
sing(25.38, 64, .55, .3)
sing(26, 66, .94, .31)
sing(27.23, 69, .61, .365)
sing(28.15, 68, .35, .3)
sing(28.58, 64, .5, .34)
sing(29.44, 61, .22, .32)
sing(30.04, 62, 1.05, .33)
sing(31.42, 59, .25, .21)
sing(32.02, 57, 2.34, .24)

echo(seconds(.735), .23, .154)
room(2.63, .32)
master(1.16)

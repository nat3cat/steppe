-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Porcelain • a study of a cup. Eight beats at 69 bpm.
-- A fingernail strikes it, a wet finger goes round the rim, then it is put down.
-- The partner measures the pitch of this deliberately sharp cup.

-- Give the lowest modes two close frequencies to suggest the weight of a handle.
local function body(stiff)
    local sum = 0
    for _, m in ipairs({ {1, 1, .95}, {1.0045, .55, .8}, {2.36, .42, .42}, {2.372, .25, .4},
                         {4.21, .22, .2}, {6.55, .12, .1}, {9.3, .06, .05} }) do
        sum = sum + m[2] * sine(pitch * m[1]) * decay(m[3] * stiff)
    end
    return sum * .42
end

-- @example
local CUP = 75.37  -- D#5 and 37 cents
local nail = bandpass(noise(), 5200, 1.2) * decay(.004)
local struck = instrument("Struck", (body(1) + .7 * nail) * attack(.0006) * adsr(0, 0, 1, .05))

-- Let the pressure rise and fall with each turn of the finger.
local turn = sine(1.15)
local press = .72 + .2 * turn + 1.6 * lowpass(noise(), 7)
local slip = pitch * (1 + .0011 * sine(1.15) + .02 * lowpass(noise(), 3))
local tone = sine(slip) + .30 * sine(2 * slip) * press + .16 * sine(3 * slip) * press * press
           + .055 * sine(4 * slip) * press
local skin = bandpass(noise(), pitch * 2.1, 3) * .16 + highpass(noise(), 5200) * .02
local rubbed = instrument("Rubbed", (tone * press + skin) * adsr(.9, .1, 1, .5))

local saucer = instrument("Saucer", (body(.16) + .9 * bandpass(noise(), 2900, 2) * decay(.009))
                                    * attack(.0005) * adsr(0, 0, 1, .03))

play(struck, beat_at(.03), CUP, beat_at(1.75), .55, 0)
play(rubbed, beat_at(1.95), CUP, beat_at(3.55), .34, 0)
play(saucer, beat_at(6.25), CUP + .4, beat_at(.3), .5, 0)
play(saucer, beat_at(6.52), CUP - .3, beat_at(.3), .3, 0)

-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Porcelain • felt on three strings. Only the piano part comes in here.
local function felt(hardness)
    local long = (pitch / 261.63) ^ -.55
    local age = t / long
    local dull = 1.48 + .00039 * pitch - hardness - .9 * velocity
    -- Each partial is quieter and shorter than the one below by the same factor,
    -- so nesting the sum gets six envelopes for the price of two.
    local loss = exp(-.78 * dull - .29 * age)
    local sum = 0
    for k = 7, 2, -1 do
        sum = loss * (sum + .62 * k ^ -.55 * sine((k * (1 + .00028 * k * k)) * pitch))
    end
    -- The board under the strings moves too. Every key knocks in the same place.
    local hit = noise()
    local felt = lowpass(hit, 840 + 2500 * velocity) * decay(.013) * (1 + velocity)
    local board = lowpass(hit, 180, 4) + lowpass(hit, 430, 2) * .5
    local touch = attack(.002) * adsr(0, 0, 1, .17)
    local upper = (sum * exp(-.82 * age) + felt + 2.6 * board * decay(.055)) * touch
    local ground = (.62 * exp(-2 * age) + .5 * exp(-.42 * age)) * touch
    return stereo(sine(.99925 * pitch) * ground + upper,
                  sine(1.0011 * pitch) * ground + upper)
end

-- @example
local piano = instrument("Felt", felt(knob("Hardness", .45, 0, .85)))

-- A string dies by itself, high ones first, however long the pedal stays down.
-- A pedal that never lifts would also overrun the render budget, so every string
-- then dies a little sooner until the whole performance fits.
local notes, patience = part(), 1
assert(#notes > 0, "Choose Hands as the MIDI part")
local function life(n)
    return math.max(n.duration, math.min(n.ring, patience * math.min(6, 7 * 2 ^ ((52 - n.key) / 24))))
end
repeat
    local total = 0
    for _, n in ipairs(notes) do total = total + life(n) end
    if total > 123 then patience = patience * .95 end
until total <= 123 or patience < .1
for _, n in ipairs(notes) do
    local touch = n.velocity / 127
    play(piano, n, { duration = math.min(life(n), beats - n.beat), gain = .36 * touch ^ .82, pan = (n.key - 66) / 60 })
end
room(2.1, .16)

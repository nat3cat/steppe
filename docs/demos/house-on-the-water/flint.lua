-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Flint • four sounds on white keys, C2 to F2
-- Hear a kick drum in the curve that speeds up the low A.
-- The brush moves its reading head by a few thousandths of a second.
local function flint()
    local start = by_key({C2=0, D2=2.078, E2=9.29, F2=4.084})
    local speed = by_key({C2=.92, D2=4.6, E2=1.35, F2=2.6})
    local bend = by_key({C2=.043}, 0)
    local body = sample(start + t * speed + bend * attack(.012))
    local low = by_key({C2=34, D2=5300, E2=230, F2=1900})
    local high = by_key({C2=230, D2=12400, E2=1700, F2=6800})
    local ring = by_key({C2=.096, D2=.024, E2=.035, F2=.028})
    local trim = by_key({C2=2.8, D2=5, E2=4.4, F2=1.4})
    local brush = sample(.07 + t * 2.3 + .0047 * drift(13000))
    local hairs = highpass(brush, 2900 + velocity * 4200)
    local dust = hairs * by_key({C2=.23, D2=3.3, E2=.11, F2=2.1})
    local hit = tanh(lowpass(highpass(body, low), high) * trim + dust)
    local gate = oneshot(by_key({C2=.22, D2=.065, E2=.089, F2=.14}))
    return pan(hit * decay(ring) * gate, by_key({C2=0, D2=.56, E2=-.3, F2=.05}))
end

-- @example
local clock = control("Clock", 1, 0, 2.5)
local kit = instrument("Flint", flint())

local function tap(at, key, gain)
    play(kit, at, key, .04, {
        gain = gain * clock, velocity = rand(.45, 1),
        send = key == 36 and .03 or .49
    })
end

-- Keep the backbeat behind the rest of the band.
local function sway(beat, step)
    local late = (step % 2) * 34 + rand(-6, 6)
    return beat_at(seconds(beat + step / 4) + late * .001)
end

for i = 1, 7 do
    local b = 2 + (i - 1) * 4
    if i ~= 5 then
        for j = 0, 7 do
            tap(sway(b, j * 2), 38, j % 2 == 1 and rand(.17, .26) or rand(.063, .115))
            if j % 2 == 1 and j ~= 5 and i % 2 == 0 then
                tap(sway(b, j * 2 + 1), 38, .072)
            end
        end
        tap(b, 36, .49)
        tap(sway(b, 3), 40, .29)
        tap(sway(b, 4) + .012, 41, .275)
        if i % 2 == 0 then tap(sway(b, 6), 36, .29) end
        tap(sway(b, 7), 40, .13)
        tap(sway(b, 10), 36, .47)
        tap(sway(b, 12), 41, .245)
        tap(sway(b, 15), 40, .12)
        if i == 3 or i == 6 then tap(sway(b, 9), 41, .108) end
        if i == 4 or i == 7 then
            tap(sway(b, 13), 41, .135)
            tap(sway(b, 14), 40, .31)
        end
    end
end

echo(seconds(.735), .23, .154)
room(2.63, .32)
master(1.16)

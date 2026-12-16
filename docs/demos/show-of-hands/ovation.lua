-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The first hand starts the note. The second and third take turns singing it.
local crack = knob("Crack", .53, 0, 1)
local palm = knob("Palm", .45, 0, 1)
local rise = knob("Rise", .012, .001, .42)
local dip = knob("Scoop", .92, 0, 4)
local vib = .185*sine(5.4 + .6*drift(1.3))*attack(.33) + .073*drift(5)
local f = pitch * 2^((vib+1.4*decay(.007)-dip*decay(.031))/12)
local wind = 1+.15*drift(6) +.067*sine(4.4)

-- Each reading lasts just under eight milliseconds. Favor the fifth harmonic.
local function imprint(at)
    local h = cycle(at, 1/127, 34)
    for i, pair in ipairs(h) do
        local scale = .34+.76*math.exp(-.5*((i-5)/1.7)^2)
        pair[1], pair[2] = scale*pair[1], scale*pair[2]
    end
    return harmonics(f, h)
end

local A = imprint(.0004)
local B = imprint(.00825)
local C = imprint(.0218)
local tone = .5+.5*sine(.79+.2*drift(2)) + .09*drift(3)
local face = palm*.65 + .35*tone
local body = B*face+C*(1-face)
local shift = (1-attack(.049))*(.45+.55*crack)
local voice = (A*shift+body*(1-shift))*6.4
local hollow = lowpass(voice, 1.42*pitch + 1100 + 6800*decay(.06)+1180*face, .78)
local bite = 2*A*attack(.0013)*(.3+velocity)*crack*decay(.025)

local horn = instrument("Ovation", 2*(hollow*wind*attack(rise)+bite)*adsr(.0007, .21, .68, .28), {
    gain = .89, voices = 8,
    words = {call = {Crack = .34, Palm = .52, Scoop = 1.33},
             slip = {Rise = .024, Crack = -.47, Palm = -.41},
             mark = {Scoop = -.73, Crack = .47, Palm = -.28, Rise = -.01},
             away = {Rise = .121, Palm = -.4, Crack = -.53}}
})

-- Leave more level on the keyboard than in the ensemble.
master(.5)

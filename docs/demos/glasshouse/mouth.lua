-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The Glasshouse lead, voiced for hands.
local scoop = knob("Scoop", -1, -6, 6)
-- At 0 all four vowels speak. Turn up to bring them toward the same "oo".
local start = knob("Vowel", 0, 0, 3)
local word = knob("Word", .5, .025, 2.5)
local breath = knob("Breath", .09, 0, .3)
local size = knob("Size", 1, .7, 1.5)

local bend = scoop*decay(.046)+.15*sin(t*34)*min(t*4,1)-.14*decay(1/45)
local f = pitch*2^(bend/12)
local x = start + velocity*(.5-.5*cos(math.pi*min(1,travel(1/word))))
local function vowel(o,a,e,u)
    return (o + (a-o)*x + (e-2*a+o)*max(0,x-1)
        + (u-2*e+a)*max(0,x-2) + (o-2*u+e)*max(0,x-3)) / size
end
local function band(c,width)
    return (f/max(f,c))^.74*formant(f,c,width)
end
local y = .42*sine(f) + band(vowel(450,730,360,560),220)
        + .57*band(vowel(950,1300,2110,1530),240)
        + .29*band(vowel(2550,2640,2950,2450),310)
local air = highpass(lowpass(noise(),5200),1050) * (breath+.38*decay(1/35))
local env = attack(.019)*adsr(0,0,1,.09)*(1+.07*sin(33*t))
local mouth = instrument("Mouth", (y+air)*env, {gain=.14, dynamics="both"})

-- @example
-- Four bars in 4/4, quarter = 125. Use length 16 and seed 2709.
local hook = {
    {{0,73,.68,-2},{.79,76,.34,0},{1.52,78,1.14,-2},{3.27,73,.4,0}},
    {{.03,71,.42,2},{.78,68,.96,0},{2.53,64,.36,0},{3,68,.63,-1}},
    {{0,69,1.35,-1},{1.8,66,.43,0},{2.54,64,.34,2},{3.28,61,.58,0}},
    {{.49,64,.32,0},{.8,66,1.85,-2}}
}
for m,bar in ipairs(hook) do
    for i,hit in ipairs(bar) do
        local o,k,d,lean = hit[1],hit[2],hit[3],hit[4]
        local at = (m-1)*4+o
        play(mouth,at,k,d,{
            gain=.115*rand(.81,1.03),
            turn={Scoop=lean+1, Vowel=(m+i-2)%4, Word=seconds(d,at)-.5}
        })
    end
end
echo(seconds(.75),.4,.29)
room(2.55,.29)

-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A tine bends under a hard blow. The two pickups disagree by five cents.
local tone = knob("Tone", .64, .05, 1.5)
local length = knob("Ring", 1/1.23, .18, 2)
local hammer = knob("Hammer", .24, 0, .6)
local phase = tau*travel(pitch)
local wire = sin(phase+(.31+tone*velocity)*sine(pitch*1.001)*decay(1/3))
local pickups = wire+.32*sine(pitch*.997)+.13*sine(pitch*4.008)*decay(1/6)
local wood = hammer*lowpass(noise(),3200,.707)*decay(1/95)
local struck = (pickups*exp(-travel(1/length))+wood)*attack(.0018)*adsr(0,0,1,.66)^3.35
local tines = instrument("Tines",struck,{gain=.09, voices=24, dynamics="both"})

-- @example
for bar=first,first+count-1 do
    local at = 4*(bar-first)
    local _,notes = harmony(bar,at)
    local sparse = bar<4 or (bar>=28 and bar<36) or bar>=56
    local hits = sparse and {{0,2.8,1}} or {{0,1.06,.94},{1.79,.34,.59},{2.53,1.15,.76}}
    if bar%4==3 and bar<56 then hits={{0,1.6,.9},{2.29,.48,.72},{3.26,.42,.55}} end
    if bar==59 then hits={{0,5,1}} end
    for _,h in ipairs(hits) do
        for i,n in ipairs(notes) do
            local shift = (i-1)*rand(.009,.028)
            local touch = math.min(1,h[3]*rand(.73,1.03))
            play(tines,at+h[1]+shift,n,h[2],{gain=.053*touch,velocity=touch,pan=(i-3)*.22})
        end
    end
end
echo(seconds(.75),.16,.14)
room(3.2,.245)

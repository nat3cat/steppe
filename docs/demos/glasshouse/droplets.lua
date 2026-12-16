-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A mallet catches three inharmonic rims.
local glaze = knob("Glaze", .6, 0, 1.5)
local ring = knob("Ring", 1/3.8, .07, .85)
local glass = sin(tau*travel(pitch)+glaze*sine(pitch*3.003)*decay(.04))
    +.39*sine(pitch*2.72)*decay(.125)+.19*sine(pitch*4.13)*decay(.0625)
local tap = lowpass(noise(),3200,.707)*.24*decay(1/95)
local drop = instrument("Droplet",(glass*exp(-travel(1/ring))+tap)*attack(.0018)*adsr(0,0,1,.52)^2.7,
                        {gain=.16, voices=8})

-- @example
local figures = {
    {{0,3},{.76,4},{1.5,5},{2.77,2},{3.52,3}},
    {{.53,4},{1.28,3},{2.04,1},{3.28,2}}
}
for bar=first,first+count-1 do
    local at = (bar-first)*4
    local _,notes = harmony(bar,at)
    for i,hit in ipairs(figures[bar%2+1]) do
        if bar~=59 or i<=3 then
            local note = notes[(hit[2]-1)%#notes+1]+12
            local touch = (bar>=48 and bar<56 and .53 or .86)*rand(.62,1)
            play(drop,at+hit[1],note,.65,{gain=.098*touch,pan=rand(-.72,.72)})
        end
    end
end
echo(seconds(.75),.39,.29)
room(3.3,.48)

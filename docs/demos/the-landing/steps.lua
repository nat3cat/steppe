-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A heel on stone. A ring taps the banister in groups of three, three, two.
local height=knob("Height",.42,0,1)
local grit=knob("Sole",.57,0,1)
local steel=knob("Rail",.41,0,1)
local wire=resonate(0,pitch,.54,steel)+resonate(0,pitch*2.719,.19,.74*steel)
    +resonate(0,pitch*4.16,.24,.61*steel)
local scuff=highpass(noise(),1530)*decay(.027)*grit
local foot=sine((76+89*height)*(1+2.35*decay(.011)))*decay(.052)
local toe=bandpass(noise(),951,.87)*decay(.013)
local tread=instrument("Treads",(.37*wire+scuff+.95*foot+.94*toe)*attack(.0006)*oneshot(.38),
    {gain=.28,voices=9})
-- @example
local f=math.floor(control("Flight",3,1,4)+.5)
local strength=({.42,.76,1,.54})[f]
local cells={{0,1,0},{.501,.27,1},{.742,.35,1},{1.512,.65,0},{2.018,.45,1},
    {2.515,.38,1},{2.73,.58,1},{3.055,.65,0},{3.555,.39,1}}
local rail={{76,78,83,81},{78,81,85,83},{85,83,81,78},{76,73,71,78}}
for b=0,2 do
    for i,cell in ipairs(cells) do
        local at=b*4+cell[1]
        local far=cell[3]==1
        local body=(f-1)*12+at
        if (not far or body>6) and body<44 and (f~=1 or i%2==1) then
            local v=cell[2]*strength
            local k=rail[f][(b+i)%4+1]
            local delay=far and rand(-.024,.023) or rand(0,.025)
            play(tread,at+delay,k,.3,{gain=v*.14,pan=far and .52 or -.27,velocity=v,
                turn={Height=far and .45 or -.27,Rail=far and .35 or -.38,
                      Sole=far and .31 or -.26}})
        end
    end
end
room(1.41,.18)

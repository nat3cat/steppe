-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A wood block, three hands and the loose wire underneath.
local skin = sine(pitch*(182+46.24*decay(1/68))/hz("D2"))*.19*decay(1/24)
local grit = knob("Hands", .45, 0, .7)
local function hand(lag,rate)
    local air = highpass(lowpass(noise(),10500,.707),960,.707)
    local age = max(0,t-lag)
    return air*min(1,age*9000)*exp(-rate*age)
end
local slap = skin+grit*(hand(0,97)+hand(.008,97)+hand(.021,20))
local gate = attack(.0004)*oneshot(.39)
local clap = instrument("Three hands",slap*gate,{gain=.7})
local wood = knob("Wood", 491, 200, 1100)
local f = pitch*wood/hz("E2")
local tick = .134*(sine(f)+.64*sine(f*3.075)+.55*noise())*decay(1/48)
local rim = instrument("Rim",tick*attack(.0004)*oneshot(.19),{gain=.85})

-- @example
local function hit(bar,step,kind,v,p)
    local sound = kind=="c" and clap or rim
    play(sound,4*bar+step,kind=="c" and "D2" or "E2",.18,{gain=v,pan=p or 0})
end
for bar=4,55 do
    if bar<28 or bar>=36 then
        local stop = (bar==11 or bar==27 or bar==39 or bar==55) and 2.49 or 4
        local half = (bar>=20 and bar<24) or (bar>=36 and bar<40)
        for _,step in ipairs(half and {2.02} or {1.026,3.032}) do
            if step<stop then
                hit(bar,step,"c",.97)
                hit(bar,step-.017,"r",.52,-.25)
            end
        end
        for _,step in ipairs({.296,1.545,2.81,3.79}) do
            if step<stop and rand()<.46 then hit(bar,step,"r",rand(.18,.53),rand(-.6,.6)) end
        end
        if bar%4==3 then
            for j=0,5 do
                hit(bar,stop-.756+.125*j,(j==0 or j==4) and "c" or "r",.16+j*.08,.45-j*.17)
            end
        end
    end
end
room(2.8,.13)

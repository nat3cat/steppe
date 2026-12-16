-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A sine with a little fifth harmonic. A drop of grit on the first cycle.
local drive = knob("Drive",1.3,.6,3)
local slide = knob("Slide",0,-12,12)
local f = pitch*2^((slide*decay(1/23)+1.3*decay(1/110))/12)
local body = sine(f)+.33*sine(2*f)+(.14+.34*decay(.125))*sine(3*f)+.09*sine(5*f)
local sub = instrument("Underfoot",tanh(body*drive)*attack(.006)*adsr(0,0,1,.13)^3.7,
                       {gain=.265, voices=4})

-- @example
local figures = {
    {{0,1.18,0},{1.53,.41,12},{2.29,.87,0},{3.51,.36,7}},
    {{0,.66,0},{.8,1.29,0},{2.77,.41,7},{3.32,.44,0}}
}
for bar=first,first+count-1 do
    local at = 4*(bar-first)
    local root = harmony(bar,at)
    if (bar>=28 and bar<36) or bar==59 then
        play(sub,at,root,3.3,.265)
    elseif bar>=4 and bar<56 then
        local stop = (bar==11 or bar==27 or bar==39 or bar==55) and 2.49 or 4
        for _,step in ipairs(figures[bar%2+1]) do
            local pos,d,interval = step[1],step[2],step[3]
            if pos<stop then
                local glide = pos>3 and bar>=40 and {Slide=-5} or nil
                play(sub,at+pos,root+interval,math.min(d,stop-pos),{gain=.265,turn=glide})
            end
        end
    end
end

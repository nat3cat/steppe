-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Two bows share a desk. The players come in from either side of the pitch.
local width = knob("Tuning",.003,0,.01)
local shake = knob("Vibrato",.003,0,.012)
local swell = knob("Bow",1.848,.2,4)
local warmth = knob("Warmth",1.26,.75,2.5)
local function player(side)
    local vibrato = sin((32.5+4.5*drift(0))*t+6.5+.5*drift(0))
    local f = pitch*(1+side*width+shake*vibrato+.0015*sin(6*t))
    local phase = tau*travel(f)
    local bow = sin(phase+side)
    for n=2,9 do bow = bow + sin(n*phase+side)/n^warmth end
    return bow
end
local y = (player(-1)+player(1))*(.6+.4*sin(pi*min(travel(1/swell),1)))
local pair = instrument("Two bows",y*attack(.29)*adsr(0,0,1,.95)^3.5,
                        {gain=.048, voices=12})

-- @example
local chair = {-.64,.5,-.32,.72}
for bar=first,first+count-1 do
    local at = 4*(bar-first)
    local _,notes = harmony(bar,at)
    local v = bar>=28 and bar<36 and 1.18 or .77
    for i=1,4 do
        local start = at+(i-1)*.042
        play(pair,start,notes[i]+(i>2 and 12 or 0),3.85,
            {gain=.016*v,pan=chair[i],turn={Bow=seconds(3.85,start)-1.848}})
    end
end
room(3.3,.48)

-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The back of the hand comes back late, a little less often in the verse.
local open = knob("Open", 1/69, .005, .14)
local edge = knob("Edge", 6200, 2400, 12000)
local sand = highpass(lowpass(noise(),15500,.707),edge,.707)
local shaker = instrument("Sand",sand*decay(open)*attack(.0004)*oneshot(.38),{gain=.19})

-- @example
local lift = control("Late",.045,-.02,.09)
local accents = {.32,.28,.74,.37}
for bar=4,55 do
    if bar<28 or bar>=36 then
        local stop = (bar==11 or bar==27 or bar==39 or bar==55) and 2.49 or 4
        for i=0,15 do
            local step = i*.25+(i%2)*lift+rand(-.01,.01)
            if step<stop and (i%2==0 or rand()<(bar>=40 and .74 or .38)) then
                local loose = bar%2==1 and (i==6 or i==14)
                local v = accents[i%4+1]*rand(.68,1.2)
                play(shaker,4*bar+step,42,.08,
                    {gain=.194*v,pan=rand(-.58,.58),turn=loose and {Open=1/16-1/69} or nil})
            end
        end
    end
end

-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A pane first carries individual drops, then a rush of spray.
local swell = knob("Crest",1.44,.2,2.8)
local rush = highpass(lowpass(noise(),8100,.707),1500,.707)
local edge = exp(-3.5*max(swell-t,0)-2.9*max(t-swell,0))
local wave = instrument("Spray",rush*edge*attack(.02)*oneshot(3.6),{gain=.14})
local life = knob("Drop",.004,.002,.01)
local speck = instrument("Rain",lowpass(noise(),4500,.707)*decay(life)*oneshot(.045),{gain=.09})

-- @example
for _,bar in ipairs({4,12,20,28,36,40,48,56}) do
    for _,side in ipairs({-.85,.85}) do
        local at = 4*bar-3
        play(wave,at,60,.5,{gain=.116,pan=side,turn={Crest=seconds(3,at)-1.44}})
    end
end
local density = control("Drops",610,10,1024)
for j=1,density do
    play(speck,rand(0,240),60,.04,
        {gain=rand(.01,.097),pan=rand(-1,1),turn={Drop=1/rand(130,410)-.004}})
end

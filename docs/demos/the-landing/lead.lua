-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A tongue behind a double reed. Close the word and you can hear the pipe.
local open = knob("Open", .57, 0, 1)
local lean = knob("Lean", -.8, -6, 6)
local air = knob("Air", .105, 0, .5)
local trem = knob("Flutter", .16, 0, .6)
local depth = knob("Depth", 1, .65, 1.5)
local swing = sine(5.43+.25*drift(1.8)) * attack(.31)
local bend = lean*decay(.058) + trem*swing + .052*drift(5.1)
local f = pitch * 2^(bend / 12)
local aperture = open*(.18+.82*attack(.087))*(.73+.27*velocity)
local a = (319+416*aperture) / depth
local b = (1425 - 498*aperture + 139*attack(.22)) / depth
local c = (2570+570*aperture) / depth
local hum = .48*sine(f) + formant(f,max(a,f),222)
  + .26*formant(f,b,228) + .098*formant(f,c,368)
local breath = (bandpass(noise(),c,.78)+.3*bandpass(noise(),1320,1.3))
    *air*(.68+2.65*decay(.039))
local gate = adsr(.025,.14,.81,.09)
local throat = instrument("Bellows",(hum+breath)*(1+.095*swing+.041*drift(12))*gate,
    {gain=.112,voices=10,dynamics="both"})

-- @example
local flight = control("Flight",3,1,4)
local late = control("Late",0,0,.4)
local hold = control("Stay",0,-.48,.55)
local step = control("Step",0,-7,7)
-- Beat, MIDI key, length in beats, pressure, opening and approach in semitones.
local songs = {
  {{.29,59,.32,.58,.21,-1.7},{.74,66,.82,.91,.64,-3.1},{1.75,64,.31,.73,.85,.3},
   {2.15,61,.5,.61,.35,1.44},{2.91,59,.86,.66,.31,1.2},{4.02,64,1.21,.84,.78,-2.25}},
  {{.05,61,.34,.58,.24,-.64},{.53,66,.28,.71,.68,-2.4},{.94,69,.82,.97,.85,-1.6},
   {1.97,68,.5,.83,.83,.59},{2.86,64,.25,.6,.27,1.28},{3.26,66,.41,.77,.69,-.74},
   {4.18,71,1.58,.92,.55,-1.65}},
  {{.12,59,.24,.67,.2,-1.65},{.55,66,.38,.8,.62,-2.77},{1.03,73,.94,.93,.94,-2.84},
   {2.06,71,.3,.75,.63,1.05},{2.53,69,.53,.76,.62,1.43},{3.33,64,.33,.68,.48,2.2},
   {4.02,66,1.32,.91,.72,-1.2}},
  {{.01,66,.32,.69,.59,-2.2},{.52,64,.61,.84,.76,.81},{1.27,61,.31,.65,.57,.7},
   {1.69,59,.82,.73,.24,.48},{3.5,57,.25,.59,.23,1.2},{4.05,59,1.62,.73,.34,-.72}}
}
local tune = songs[math.floor(flight+.5)]
for i, n in ipairs(tune) do
    local beat, key, duration, touch, vowel, scoop = n[1], n[2], n[3], n[4], n[5], n[6]
    if i == #tune then
        key = key + step
        duration = duration + hold
    end
    play(throat, beat+late, key, duration, {
        gain=.176*touch, velocity=touch, turn={Open=vowel-.57, Lean=scoop+.8}
    })
end
room(1.6,.109)

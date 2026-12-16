-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- His breath lasts longer than hers.
local f=math.floor(control("Flight",3,1,4)+.5)
local soften=knob("Soft pedal",.47,0,1)
local wobble=knob("Tremor",.18,.01,.4)
local a=5.12+.34*drift(1.5)
local shape=pitch*2^((wobble*attack(.52)*sine(a)-.43*decay(.15)+.04*drift(5))/12)
local pipe= .83*sine(shape) + .36*sine(3*shape)*attack(.32) + .16*sine(2*shape)
            +.071*sine(5*shape) +.035*sine(9*shape)
local lip=bandpass(noise(),5*shape,1)*.124
local swell= .87+.052*sine(a)+.063*drift(.92)
local reed=instrument("Held breath",lowpass(pipe+lip,770+2300*(1-soften))*swell*
    adsr(.092,.22,.71,.26),{gain=.131,voices=6})

-- @example
if f==2 then
    play(reed,enter+.14,h-5,.37,{gain=.084,pan=.27})
    play(reed,enter+.57,h-10,.26,{gain=.09,pan=-.21})
end
play(reed,enter+.89,h-12,2.15,{gain=.105,pan=-.21})
play(reed,enter+1.63,h-(f==1 and 9 or 5),1.39,{gain=.096,pan=.33})
play(reed,enter+3.1,h-12,.44,{gain=.109,pan=-.13})
-- If she held the last vowel, breathe out a little sooner.
local function finish(at, key, span, gain, pan)
    play(reed,enter+at,key,math.min(span, beats-enter-at-.01),{gain=gain,pan=pan})
end
if f==3 then
    play(reed,enter+3.56,h-9,.25,{gain=.107,pan=.18})
    play(reed,enter+3.84,h-7,.21,{gain=.084,pan=-.2})
    finish(4.13,h-5,.65,.118,.21)
elseif f<3 then
    play(reed,enter+3.71,h-14,.51,{gain=.114,pan=.14})
    finish(4.27,h-17,.55,.085,-.06)
else
    finish(4.46,h,.68,.043,.14)
    play(reed,enter+3.79,h-14,.79,{gain=.097,pan=-.23})
    finish(3.88,h-7,1,.058,.32)
end
room(1.87,.29)

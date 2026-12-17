-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A hammered chord becomes a little wind band. Play it with
-- polyphonic aftertouch or draw pressure under a piano-roll note.
local touch = min(1, knob("Weight", 0, 0, 1) + pressure)
local throat = knob("Height", .52, 0, 1)
local knuckle = knob("Knuckle", .72, 0, 1)

-- The finger, the breath that follows it and the impulse between.
local u = lowpass(touch, 9)
local v = lowpass(u, 6)
local shape = v*v
local edge = max(0, u-v)
local hit = edge*edge
local r = 5.18 + .26*drift(2.6)
local f = pitch * 2^((.13*(v-.5) + shape*.13*sine(r) + .036*drift(6) + .33*decay(.025))/12)
local rest = .047*sine(f) + .027*sine(f*2.571)*decay(.6) + velocity*.68*sine(f)*decay(.9)

local warmth = .24 + throat*.34 + .35*v
local mouth = formant(f, 260+520*warmth, 152) + .32*formant(f, 1340-350*warmth, 248)
local dry = .36*sine(f) + min(1,f/290)*mouth

-- A quick push on the left makes a knock. Lean hard for a whistle.
local scale = by_key({D3=1, A3=.9, D4=.28, E4=.24, F4=.2, A4=.1, C5=.08}, .27)
local wood = knuckle*scale*hit * (4.2*sine(.5*f) + 2.2*sine(f*3.56) + 1.4*sine(f*7.31))
local air = bandpass(noise(),2350,.75) * (.32*edge + .06*shape + .25*decay(.106))
local bright = max(0,v-.895) * (2.3*sine(5*f) + 1.1*sine(7*f))
local band = (rest + air + wood + bright + (shape*.86+v*.29)*dry) * adsr(.007,.27,.91,.37)
local stage = by_key({D3=-.29, A3=.32, D4=-.3, E4=.27, F4=-.15, A4=.105, C5=-.016}, 0)
instrument("Hush", stereo(band*(1-stage), band*(1+stage)), {voices=10, gain=.16, dynamics="both"})

-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- A draught through the windows. The volume lane opens with the singer's breath.
local spread = knob("Glass", .003, 0, .021)
local warmth = knob("Light", 1.5, .5, 7)
local grain = highpass(noise(), 1140) * .014
local root = pitch * stereo(1-spread*4/3, 1+spread) * (1+.003*drift(1.5))
local body = lowpass(saw(root) + .34*triangle(root*1.501), pitch*(warmth+.33*sine(.672)))
local draft = (.55*sine(root)+body+grain) * adsr(.75,.33,.82,.78)
local glass = instrument("Windows", draft, {gain=.16, voices=12})

-- @example
local flight = math.floor(control("Flight",3,1,4)+.5)
local windows = {{40,54,59,61}, {35,54,57,64}, {35,50,57,61}, {35,54,61,66}}
for i, k in ipairs(windows[flight]) do
    play(glass, .09*i, k, 10.35-i*.08, .116-.015*i, (i%2-.5)*.83)
end
room(2.6,.33)

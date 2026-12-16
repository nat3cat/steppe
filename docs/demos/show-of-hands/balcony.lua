-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Give the left and right balconies one slightly different tuning each.
local brass = knob("Breathe", .32, 0, 1)
local bow = knob("Swell", .29, .006, 1.4)
local size = knob("Width", .65, 0, 1)
local ring = cycle(.0217, 1/128, 30)
local grain = cycle(.0085, 1/210, 24)
local f = pitch*(1+.003*drift(3.1)+.0051*sine(4.2)*attack(.65)-.06*decay(.059))
local heat = 1+.0039*size
local l = harmonics(f*heat, ring)
local r = harmonics(f/heat, ring)
local middle = harmonics(f, grain)
local valve = brass*velocity*(1+.35*sine(.42)+.11*drift(3))
local bell = stereo(l+.63*middle, r+.63*middle)
local wall = lowpass(bell, pitch*2.72+350+5100*valve, .91)
local vault = instrument("Balcony", wall*attack(bow)*adsr(.001, .91, .77, .86)*2.18, {gain = .94, voices = 12,
    words = {rise = {Swell = .39, Breathe = .16}, distant = {Breathe = -.27, Width = .33}, shout = {Breathe = .58, Swell = -.27}}})

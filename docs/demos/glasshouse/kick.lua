-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The descending pitch supplies the beater and the low thump.
local weight = knob("Weight", 48, 34, 74)
local knock = knob("Knock", .24, 0, .4)
local tail = knob("Tail", .1, .05, .25)
local f = (weight + 91*decay(1/35) + 226*decay(1/205))*pitch/hz("C2")
local skin = .48*tanh(1.7*sine(f))*decay(tail)
local heel = instrument("Heel", (skin+knock*noise()*decay(1/340))*attack(.0004)*oneshot(.62),
                        {gain=.8, voices=4})
-- @example
play(heel, part(), {gain=1})

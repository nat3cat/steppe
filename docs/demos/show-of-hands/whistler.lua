-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Close the hands. At first you hear the entire clap.
-- After the first breath only a few harmonics fit through the gap.
local air = knob("Air", .54, 0, 1)
local flare = knob("Jump", 1, -10, 16)
local mouth = knob("Mouth", .51, 0, 1)
local finger = knob("Shake", .43, 0, 1)
local tremble = sine(5.6 + .55*drift(2))*attack(.16)
local f = pitch*2^((.073*drift(3)+.41*finger*tremble-flare*decay(.048)-.087*decay(.27))/12)
local breath = harmonics(f, cycle(.0013, 1/181, 6))
local whistle = harmonics(f, cycle(.0073, 1/166, 8))
local note = 3*(breath*mouth+whistle*(1-mouth))
local ring = lowpass(note, 1.24*pitch+1100, .68)
local clap = sample(t)
local chamber = bandpass(clap, f*2, .82)*exp(-t*13)
local sound = ring*(1+.09*tremble+.06*drift(6))*attack(.017+.22*air*air)
local bird = instrument("Whistler", 2*(sound+air*(clap+1.1*chamber))*adsr(.0004, .28, .65, .21), {
    gain = .89, voices = 5,
    words = {clap = {Air = .46, Shake = -.35}, slide = {Air = -.41, Jump = 7, Mouth = .37},
        fall = {Air = -.31, Jump = -4, Mouth = -.38}, pipe = {Air = -.47, Shake = .2}}})

-- Leave more level on the keyboard than in the ensemble.
master(.5)

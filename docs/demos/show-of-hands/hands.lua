-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Start with the three hands from Glasshouse. Put a coin in the last palm.
local skin = sine(pitch*(182+46.24*decay(1/68))/hz("D2"))*.19*decay(1/24)
local grit = knob("Hands", .45, 0, .7)
local function hand(lag, rate)
    local air = highpass(lowpass(noise(), 10500, .707), 960, .707)
    local age = max(0, t-lag)
    return air*min(1, age*9000)*exp(-rate*age)
end
local slap = skin+grit*(hand(0, 97)+hand(.008, 97)+hand(.021, 20))
local coin = control("Coin", 0, 0, 1)
local function partial(hz, fade, gain)
    return sine(hz)*decay(fade)*gain
end
local silver = partial(156, .048, .145) + partial(448, .043, .126)
    + partial(1073, .134, .106)+partial(1821, .065, .078)
    + partial(2255, .11, .053)+partial(5871, .029, .092)
local gate = attack(.0004)*oneshot(.39)
local clap = instrument("Three hands", ((1-.815*coin)*slap+.72*coin*silver)*gate, {gain = .7})

-- @example
play(clap, 0, "D2", .5)

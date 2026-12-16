-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Jetty • a close-miked bass from the piano's lowest note
local function buoy()
    local bass = sample(.018 + travel(pitch / 55.06))
    return lowpass(bass, 180 + velocity * 300, .65) * adsr(.003, .22, .74, .054)
end

-- @example
local weight = control("Buoy", 1.14, 0, 2.5)
local line = instrument("Jetty", buoy())
local function root(beat, key, duration, touch)
    play(line, beat, key, duration, {gain = weight * touch, velocity = touch, send = .06})
end

root(2, 38, 1.84, .72)
root(4.52, 45, .53, .52)
root(5.38, 50, .28, .35)
root(6, 37, 1.6, .72)
root(8.2, 44, .28, .41)
root(8.52, 49, .7, .47)
root(10, 35, 1.19, .73)
root(11.57, 42, .21, .38)
root(12.52, 40, 1.09, .61)
root(14, 33, 1.55, .74)
root(15.76, 40, .34, .42)
root(16.52, 44, .65, .5)
root(18.05, 38, 1.9, .66)
root(22, 30, 1.54, .86)
root(23.57, 42, .32, .51)
root(24.53, 33, .65, .58)
root(26, 35, 1.5, .7)
root(28, 40, 1.68, .65)
root(30, 38, 1.77, .53)
root(32, 33, 2.535, .64)

echo(seconds(.735), .23, .154)
room(2.63, .32)
master(1.16)

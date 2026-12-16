-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Gull • listen to the treble splashes coming backwards
local function reverse(endPoint)
    local read = endPoint + offset - travel(pitch / 440)
    local shell = stereo(sample(read, 1), sample(read, 2))
    return highpass(shell, 275, .68) * attack(.31) * adsr(.43, .18, .8, .195)
end

-- @example
local air = control("Air", 1, 0, 2.5)
local place = knob("Read from", 4.76, .5, 8)
local tear = instrument("Gull", reverse(place))

local function gull(beat, duration, at, side, level, key)
    play(tear, beat, key, duration, {
        gain = air * level, offset = at - 4.76, pan = side
    })
end

-- The first sound of the piece anticipates the reed.
gull(.001, 1.75, 4.76, -.58, .61, 62)
gull(8.83, .92, 11.25, .49, .43, 57)
gull(16.4, 1.5, 4.92, .74, .49, 57)
gull(19.20, 2.65, 7.82, -.35, .51, 57)
gull(28.2, 1.60, 12.14, .2, .49, 57)
gull(30.25, 3.45, 5.68, -.6, .29, 57)

echo(seconds(.735), .23, .154)
room(2.63, .32)
master(1.16)

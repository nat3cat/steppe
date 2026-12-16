-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Drop the pitch of the first impact, fast at first and then easing off.
local floor = knob("Floor", .86, 0, 1)
local strike = knob("Strike", .38, 0, 1)
local f = pitch*(1+2.4*decay(.012)+.42*decay(.065))
local skin = harmonics(f, cycle(.0004, 1/184, 12))
local head = lowpass(7.6*skin, 178+13600*decay(.009)*strike, .71)
local shoe = tanh(head*1.45)*attack(.0009)*exp(-t*(14-floor*7.8))
local foot = instrument("Sole", shoe*oneshot(.7), {gain = .59})

-- @example
for i, n in ipairs({8.01, 9.04, 10.01, 10.84, 11.51, 12.55, 13.03, 14.01, 15, 16.5, 17.54, 18}) do
    play(foot, n, 27, .5, {gain = math.min(.24, i*.025)})
end

-- The heel goes one way and the clap goes the other.
local head = {
    {0, .78, 2.55, 3, 4.52}, {0, 1.04, 2.53, 3.81}, {0, .81, 2.52, 4.5}, {0, .7, 1.52, 2.57, 3, 4.77},
    {0, .78, 2.53, 4.05, 4.49}, {0, 1.29, 2.53, 3, 4.78}, {0, .81, 2.52, 4.5}, {0, .53, 1.06, 2.57, 3.01, 3.56}
}
local song = {
    {0, 1.52, 2.55, 3, 4.05}, {0, 1.52, 3, 4.55}, {0, .78, 2.54, 3.27}, {0, 2.53, 3, 3.76, 4.55},
    {0, 1.52, 2.55, 3, 4.05}, {0, 1.52, 3, 3.78, 4.55}, {0, .78, 2.54, 3, 4.55}, {0, 1.04, 2, 2.53, 3, 3.53}
}
local last = {
    {0, 1, 2, 3.54}, {0, 1, 2.02, 3.55, 4.6}, {0, 1, 2, 3.58}, {0, 1.55, 2, 3.5, 4.51},
    song[5], song[6], song[7], {0, 1.54, 3, 3.53, 4.03, 4.53}, {0, 2}
}
local function dance(first, section)
    for j, pattern in ipairs(section) do
        for i, t in ipairs(pattern) do
            local strength = i==1 and .99 or t%1>.55 and .61 or .81
            play(foot, bar(first+j-1)+t, "G1", .58, {gain = .24, velocity = strength})
        end
    end
end
dance(5, head)
dance(13, song)
dance(25, last)
room(1.25, .052)

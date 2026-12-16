-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Undertow • bowed chords out of one low A
-- The windows overlap by half. A new window can start anywhere
-- along the string, as long as its first vibration matches the last.
local function stringSection(period, frequency)
    local speed = pitch / frequency
    local inside = sample(offset + travel(speed))
    local window = sin(pi * t / period)^2
    return lowpass(inside, 1400 + pitch * .7, .8) * window * oneshot(period)
end

-- @example
local tide = control("Tide", 1.03, 0, 2.5)
local period = .124
local frequency = 55.06         -- Water Piano's A1, measured with partials
local bow = instrument("Undertow", stringSection(period, frequency))

local function bows(start, duration, notes, level, swell)
    local gap = period / 2
    local span = seconds(duration, start)
    local count = span / gap

    for j, note in ipairs(notes) do
        local seat = (j - 1) / math.max(1, #notes - 1) * 1.24 - .62
        local entrance = start + rand(.01, .09)
        local phase = rand()
        local tuned = note + rand(-.05, .05)
        for i = 0, math.floor(count) - 1 do
            local u = i / count
            local key = tuned + math.sin(u * 8 + j) * .055
            local center = (.20 + math.sin(u * pi) * .65 + u * .25) * 55
            local cycles = math.floor(center + math.sin(u * 5 + j) * 3)
            local read = (cycles + phase % 1) / frequency
            local rise = 1 - math.exp(-u * swell)
            local fall = math.min(1, (1 - u) * (start >= 32 and 1.85 or 5))
            local position = beat_at(seconds(entrance) + i * gap)
            play(bow, position, key, .01, {
                gain = tide * level * rise * fall, offset = read,
                pan = seat + .15 * math.sin(u * 4 + j), send = .62
            })
            phase = phase + gap * hz(key)
        end
    end
end

-- The swell into the high phrase takes a whole bar.
bows(.01, 2.25, {52, 57, 64}, .19, 8)
bows(2, 4.22, {54, 61, 64, 69}, .26, 25)
bows(6, 4.1, {52, 59, 63, 68}, .245, 20)
bows(10, 3.97, {50, 57, 61, 66}, .28, 12)
bows(14, 4, {49, 56, 59, 64}, .27, 12)
bows(18, 4.16, {54, 61, 64, 69, 73}, .31, 4)
bows(22, 4, {52, 56, 61, 69}, .3, 16)
bows(26, 2.1, {50, 57, 61, 66}, .245, 18)
bows(28, 1.7, {50, 56, 59, 66}, .29, 18)
bows(30, 2.28, {50, 53, 57, 62}, .22, 12)
bows(32, 3.6, {49, 56, 59, 64}, .305, 6)

echo(seconds(.735), .23, .154)
room(2.63, .32)
master(1.16)

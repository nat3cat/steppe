-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Spread the original clap across the room. D3 plays at the recorded speed.
local size = knob("Size", 1, .5, 1.5)
local cloth = knob("Cloth", .23, 0, 1)
local at = t*size*pitch/hz("D3")
local close = lowpass(sample(at), 15040-13600*cloth, .78)
local hand = instrument("Gallery", 2*close*adsr(.0003, .1, .8, .022), {gain = .91})

-- Leave more level on the keyboard than in the ensemble.
master(.5)

-- @example
local function clap(time, k, strength, p)
    play(hand, time, k, .97, {gain = strength, pan = p})
end
clap(.23, 50, 1.05, -.12)
clap(1.49, 47, .68, -.56)
clap(1.561, 53, .34, -.47)
clap(2.986, 51, .61, .61)
clap(3.13, 56, .23, .47)
clap(4.07, 48, .51, .31)
clap(4.139, 43, .62, -.65)
for i, t in ipairs({5.032, 6.5, 8, 9, 10, 11.5, 13, 14, 15, 16.5}) do
    local side = i%2==0 and 1 or -1
    local hit = i%4==1 and .93 or .68
    clap(t, rand(46, 49), hit, side*.41)
    clap(t+rand(.028, .069), rand(51, 55), .47*hit, -side*.69)
end
for i, t in ipairs({17.04, 17.5, 17.76, 18}) do
    clap(t, 45+i*1.5, .38+.17*i, rand(-.34, .34))
end

-- Now clap with the band. The last time around it takes four bars
-- for the people at the back to get the accents right again.
local function dance(first, last)
    for b = first, last do
        local row = {1.5, 3, 4}
        if b==12 or b==20 then row = {.012, 1.05, 3.52}
        elseif b>=25 and b<=28 then row = {1, 2, 3.5}
        elseif b==32 then row = {0, 1.5, 3}
        elseif b==33 then row = {0, 1.5, 2} end
        for i, k in ipairs(row) do
            local hit = i==1 and (b<13 and .64 or .58) or i==2 and .095 or .52
            local at = bar(b)+k+.017
            clap(at+rand(-.007, .019), 46, hit, .21)
            clap(at+rand(.025, .059), 54, hit*.71, -.73)
            if i~=2 then
                play(hand, at-.014, 40, .38, {gain = hit*.91, pan = .09, turn = {Cloth = .19}})
            end
        end
    end
end
dance(5, 20)
-- Someone starts up even before the band has finished.
for i, t in ipairs({.5, 1.49, 2.54, 4.11, 5.04, 6.11, 7.58, 9.04, 10.04, 11.07, 12.52, 14.05, 15.02, 16.05, 17.56, 18}) do
    local n = i<8 and i+1 or i<15 and 15-i or 1
    for j = 1, n do
        local key = rand(39, 60)
        local vol = j==1 and .39 or .56/math.sqrt(n)
        play(hand, bar(21)+t+rand(-.057, .14), key, .65, {gain = vol, pan = rand(-.87, .87), turn = {Cloth = .33}})
    end
end
dance(25, 33)

-- Forty-four pairs of hands, then one late clap.
for i = 1, 44 do
    local at = bar(33)+rand(.08, 2.03)
    play(hand, at, rand(39, 56), .69, {gain = rand(.11, .37), pan = rand(-.94, .94), turn = {Cloth = .17}})
end
play(hand, bar(34)-.02, 50, .84, {gain = .97, pan = -.47})
room(2.48, .336)

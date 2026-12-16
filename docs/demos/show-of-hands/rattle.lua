-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The high frequencies of the third clap give the shaker its sand.
local bite = knob("Bite", .67, 0, 1)
local wear = knob("Burr", .27, 0, 1)
local point = highpass(sample(.021+t*pitch/hz("D3")), 2810+3100*bite, .69)
local jingle = instrument("Rattle", 2*point*adsr(.002, .01, .36, .033)*exp(-t*wear*18)*1.74, {gain = .84})

-- Leave more level on the keyboard than in the ensemble.
master(.5)

-- @example
for i = 1, 18 do
    local n = 10+.375*i+.045*(i%2)
    play(jingle, n, rand(46, 53), .13, {gain = rand(.096, .31), pan = math.cos(i)*.47})
end
for i = 0, 7 do
    play(jingle, 17+i*.125, 47+i, .085, {gain = .11+.051*i, pan = i*.2-.77})
end

local function rattle(b)
    for i = 0, 19 do
        local regular = i%2==0
        local ghost = not regular and rand()<.42
        local back = i==5 or i==11 or i==18 or i==15
        if (b==12 or b==20) and i>14 then break end
        if regular or ghost or back then
            local at = bar(b)+i*.25+(regular and .026 or .075)+rand(-.016, .016)
            local velocity = back and .88 or ghost and .33 or (i%4==0 and .47 or .67)
            play(jingle, at, rand(41, 48), back and .33 or .09,
                 {velocity = velocity, gain = .52, pan = ghost and -.68 or .59, turn = {Bite = rand(-.21, .24)}})
        end
    end
end
for b = 5, 20 do rattle(b) end
for b = 25, 32 do rattle(b) end
room(2, .17)

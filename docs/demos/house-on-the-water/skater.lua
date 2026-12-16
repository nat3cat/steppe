-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio


-- The Skater · bow the first two seconds of Water Piano.
-- Hold B3 and turn Stroke through zero. The bow can change direction
-- while the string keeps ringing on the same note.
local speed = knob("Stroke", .24, -.75, .75)
local lean  = knob("Lean", .08, 0, .55)
local bite  = knob("Bite", .48, 0, 1)
local rise  = knob("Rise", .14, .008, 1.1)
local glide = knob("Glide", 0, -7, 7)
local bank  = knob("Bank", 0, -1, 1)

-- The hand travels between .23 and 1.79 s on the original A.
-- The finger sets the pitch. A slide settles into a little vibrato.
local hand = tau * travel(speed * (1 + .18*sine(.71 + .04*sine(.43))))
local centre = .23 + .78*(1 - cos(hand))
local wobble = lean * attack(.19) * sine(5.13 + .42*sine(1.13))
local slide = (glide - bite*.18) * decay(.074)
local f = pitch * 2^((slide + wobble)/12)

-- Match the vibrations already under the hand. Subtracting centre*root
-- lets the point of contact move without pulling the string out of tune.
-- Each read travels through sixteen vibrations of the recorded A.
-- When one jumps back, its weight is zero and the other carries the note.
local root = 55.06
local phase = (travel(f) - centre*root) / 16
local function read(at)
    local p = wrap(at)
    local x = centre + (p - .5)*16/root
    return sample(x) * sin(pi*p)^2
end
local bow = read(phase) + read(phase + .5)

-- A heavier hand brings out the grain in the upper harmonics.
local force = (.5 + .5*velocity) * bite
local rub = 1 + .13*sin(hand + .6) + .09*sine(1.63 + .44*sine(.97))
local body = lowpass(bow, .87*pitch + 350 + 4600*force^2*rub, .85)
local grain = bandpass(bow, min(pitch*5.3, 6000), 1.6)
local scrape = .14*sine(33 + 14*sine(8.5)) + .21*sine(17 + .24*speed)
local sound = tanh((body + (1.24 + scrape)*grain*force) * (1.39 + force*rub) * rub)
local swell = 1 - exp(-travel(1/rise))
local string = sound * swell * adsr(.002, .25, .95, .43)
local place = bank + .33*sin(hand*.5) + .14*sine(.56)
local skater = instrument("Skater", pan(string, place), {
    gain=.51, voices=10, words={
        shine={Rise=-.12, Bite=.23, Stroke=.47, Lean=-.08},
        frost={Lean=-.06, Bite=-.26, Rise=.16},
        push={Bite=.26, Lean=.06, Rise=-.10, Stroke=.19},
        hang={Stroke=-.21, Lean=.04, Rise=-.065},
        fall={Glide=2, Rise=-.083, Lean=.075},
        climb={Glide=-2, Rise=-.12, Bite=.12},
        plain={}
    }
})

-- @example
-- She follows the piano for eight bars, then keeps going alone.
local tune = phrase([[
 1: r:e mp A2:h.(frost) r:e
 2: E3:q.(hang) r:q B3:q(push) A3:e(fall)
 3: mf C#4:h.(hang) r:q
 4: B3:q E4:e A4:q.(climb) G#4:q
 5: F#4:q E4:e C#4:q(push) D4:q.(climb)
 6: mf B3:q.(push) F#4:h(hang) E4:e
 7: C#4:q.(plain) B3:e E3:h(frost)
 8: mp r:e B3:h.(hang) r:e
 9: mf C#4:e(push) E4:q.(climb) C#4:q(fall) B3:e(push) A3:e(push)
10: E3:h(fall) r:e A2:q(hang) E3:e(push)
11: mp B3:w(plain)
12: r:q mp A3:h.(fall)
]])
play(skater, tune, {gain=.51, turn={Bank=-.23}})

-- The high E of the piano comes back on the other bank.
-- Use a lighter touch so these notes carry the same tone in the roll.
local bells = phrase([[
 9: r:h p E5:e(shine) r:q.
10: r:e p C#5:q.(frost) r:e B4:e(shine) r:q
11: pp E4:h(frost) F#4:q.(climb) B4:e(shine)
12: p r:e E5:h.(hang) r:e
]])
for _, n in ipairs(bells) do
    n.velocity = math.floor(.61*n.velocity)
end
play(skater, bells, {gain=.51, turn={Bank=.45}})

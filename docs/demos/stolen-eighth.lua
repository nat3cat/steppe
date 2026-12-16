-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio


-- THE STOLEN EIGHTH   7/8, quarter = 126, 56 beats.
-- Ferry is huge and slow of wit. Magpie keeps taking his last eighth note.
local bite = knob("Ferry growl", .5, 0, 1)
local nerve = knob("Magpie nerve", .6, 0, 1)

local f = pitch * (1 - .05 * decay(.035))
local reed = tanh(2 * saw(f) * (1 + bite * sine(27)))
local jaw = adsr(.03, .16, .55, .1)
local ferry = instrument("Ferry", jaw * (.6 * lowpass(reed, 300)
    + 2 * bandpass(reed, 260 + 600 * jaw, 4) + 3 * bandpass(reed, 1250, 6)))

local w = pitch * (1 + nerve * velocity * .5 * decay(.016)
    + .009 * sine(6) * (1 - decay(.4)))
local magpie = instrument("Magpie", adsr(.012, .08, .7, .12)
    * (sine(w) + .5 * velocity * sine(2 * w) + .25 * velocity * sine(3 * w)
    + .6 * bandpass(noise(), w, 12)))

-- @example
-- Edit this tune. The last eighth of bars 2-7 is always stolen.
local tune = phrase([[
1: f  D2:q A2:q D3:e E3:e F3:e
2: f  D2:q A2:q D3:e E3:e F3:e
3: f  F2:q C3:q F3:e G3:e A3:e
4: ff C2:q G2:q E3:e F3:e G3:e
5: f  A2:e' E2:e' A2:e' B2:s C3:s C3:e D3:e E3:e
6: ff Bb1:h Bb2:e C3:e D3:e
7: p  A1:e' r:e E2:e' r:e A2:e' B2:e' C#3:e
8: p  r:h A1:q.
12:   r:h+e mf D3:q
13: mf D2:q F2:q C3:q A2:e~
14: A2:e Bb2:q A2:q D3:q
15: f D2:q A2:q D3:e E3:e F#3:e~
16: F#3:q. D2:q r:*
]])

local hoard = {}
for _, n in ipairs(tune) do
    if n.bar >= 2 and n.bar <= 7 and n.beat == bar(n.bar + 1) - .5 then
        play(magpie, n, {transpose=24, gain=.2, pan=.45})
        hoard[#hoard + 1] = n
        -- Magpie gloats by whistling through everything taken so far.
        play(magpie, hoard, {at=n.beat + 1, step=.25, duration=.2,
                             transpose=24, gain=.16, pan=.6, velocity=.5})
    else
        play(ferry, n, {gain=.3, pan=-.3})
    end
end

-- The six stolen notes, laid side by side, are a song with one note missing.
for _, start in ipairs({bar(9), bar(11), bar(13)}) do
    play(magpie, hoard, {at=start, step=1, duration=.95,
                         transpose=24, gain=.4, pan=.3, velocity=.35})
end
play(magpie, phrase("1: r:h+q mf F#5:e~ | F#5:h. r:*", 15), {gain=.2, pan=.2})
room(1.4, .16)
master(1.5)

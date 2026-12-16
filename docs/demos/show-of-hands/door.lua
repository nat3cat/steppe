-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Dig into the first impact and leave it vibrating like a thick string.
local heel = knob("Heel", .65, 0, 1)
local nail = knob("Nail", .5, 0, 1)
local damp = knob("Felt", .25, 0, 1)
local f = pitch*(1+.87*decay(.006)+.031*decay(.038)-.004*attack(.1))
local skin = harmonics(f, cycle(.0004, 1/184, 18))
local thumb = harmonics(f*2.002, cycle(.0218, 1/156, 18))
local tip = (.27+.73*nail)*attack(.0008)*decay(.095)
local pluck = 3.8*skin*heel+2*thumb*tip
local door = lowpass(tanh(pluck*2.19), pitch*2.65+86 + 2300*tip, .79)
local bass = instrument("Door", door*adsr(.001, .25, .43, .096)*(1-.8*damp*attack(.087)), {
    gain = .61, voices = 6, words = {up = {Nail = .5, Felt = .1}, down = {Heel = .3, Nail = -.37}, dead = {Felt = .75, Nail = -.26}}
})

-- @example
-- The low hand learns to pluck.
local line = phrase([[
 3: D2:q(down) r:e F2:e(dead) r:e A1:e D2:e(up) r:e G2:e(dead) F2:e
 4: E2:q(down) E3:e(dead) r:e A1:q A2:e(up) r:q.

 5: f D2:e(down) r:s D3:s(dead) r:q. A1:e(up) D2:e(down) F2:e r:e C3:e(dead)
 6: G1:q(down) D2:e(dead) r:q G2:e(up) B1:q D2:e F2:e(dead)
 7: Bb1:e(down) r:s Bb2:s(dead) r:e F2:e A2:e Bb2:e(up) r:q F2:q
 8: E2:e(down) r:s E3:s(dead) r:e A1:q(down) E2:e(up) Bb1:e A1:e r:q
 9: D2:e(down) r:s A2:s(dead) r:e D3:e C3:e D2:e(up) r:q A1:q
10: B1:q(down) r:e G2:e(dead) r:e D2:e(up) G2:e r:e F2:q
11: Bb1:q(down) r:e Bb2:e(dead) F2:e A2:e Eb2:e(up) r:e Bb1:e Eb2:e
12: A1:e(down) E2:e A2:e(up) r:q F2:e E2:e Eb2:e r:q

13: f Bb1:q(down) F2:e Bb2:e(up) r:e F2:e D2:e F2:q A1:e
14: C2:q(down) G2:e C3:e(up) r:e G2:e A1:q E2:e C#2:e
15: D2:e(down) r:s A2:s(dead) r:e D3:e C3:e D2:e(up) r:q A1:q
16: F1:q(down) C2:e F2:e(up) Eb2:q C2:e(up) r:e F1:q
17: G1:q(down) D2:e G2:e(up) r:e D2:e Bb1:e C2:q F2:e
18: E2:q(down) B1:e E2:e(up) r:e A1:e(up) Bb1:q E2:e C#2:e
19: D2:e(down) r:s D3:s(dead) r:q. A1:e(up) D2:e(down) F2:e r:e C3:e(dead)
20: D2:q(down) D3:e(up) r:e Eb2:e D2:e C#2:e(up) A1:e r:q

23: C2:q.(down) r:e C3:e(dead) r:e Bb1:q G1:e A1:e(dead)
24: A1:q(down) E2:e(up) A1:e A2:q(down) A1:e r:q.

25: f D2:q(down) A1:e(up) D3:e D2:q.(down) A2:e C3:q
26: G1:q(down) D2:e G2:e B1:q.(down) D2:e F2:q
27: Bb1:q(down) F2:e(up) Bb2:e F2:e Bb1:q A2:e F2:q
28: E2:q(down) E3:e(dead) E2:e A1:e Bb1:q A1:e E2:e A1:e
29: Bb1:q(down) F2:e Bb2:e(up) r:e F2:e D2:e F2:q A1:e
30: C2:q(down) G2:e C3:e(up) r:e G2:e A1:q E2:e C#2:e
31: D2:e(down) r:s A2:s(dead) r:e D3:e C3:e D2:e(up) r:q A1:q
32: E2:q(down) r:e A1:q(down) A2:e A1:e Bb1:e A1:e C#2:e
33: D2:q.(down) r:e D3:e(up) r:*
]])
for _, n in ipairs(line) do
    local b = n.beat_in_bar
    n.beat = n.beat+((b%1==.5 or b%1==.75) and .036 or .008)
    n.duration = n.duration*(n.word=="dead" and .46 or n.word=="down" and 1.03 or .72)
    play(bass, n, {gain = .443})
end
room(.67, .036)

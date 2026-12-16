-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local fold = phrase([[
1: [A3 C4 F4]:q.(rise) [F3 Bb3 D4]:q.(shout) [D3 F3 A3]:q(distant) r:q
2: [G3 C4 E4]:q.(rise) [E3 G3 C4]:q.(shout) [C#3 E3 A3]:q(distant) r:q
3: [F3 A3 C4 E4]:h.+q(rise) r:q
4: r:q. [C3 F3 A3]:e(shout) r:e [Eb3 F3 A3]:q r:e [F3 A3 C4]:e(shout) r:e
5: [Bb3 D4 F4]:q.(rise) [G3 Bb3 D4]:q.(shout) [D3 F3 A3]:q(distant) r:q
6: [G3 Bb3 D4]:q.(rise) [F3 Bb3 D4]:q.(shout) [G3 A3 C#4]:q(distant) r:q
7: [F3 A3 C4 E4]:h.+q(rise) r:q
8: [D3 F3 A3]:q.(distant) r:e [G3 Bb3 Eb4]:e(shout) [F3 A3 D4]:e(shout) [E3 G3 C#4]:e(shout) [E3 G3 A3]:e(shout) r:q
]])
for _, n in ipairs(fold) do
    n.beat = n.beat+rand(.009, .054)
    n.duration = n.duration*(n.word=="shout" and .46 or .95)
    play(vault, n, {gain = n.word=="shout" and .317 or .37, pan = .37})
end
room(2.7, .39)

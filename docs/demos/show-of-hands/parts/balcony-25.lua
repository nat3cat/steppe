-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local fold = phrase([[
1: r:q [F3 A3 E4]:e(shout) r:e [F3 A3 E4]:q.(distant) [D3 F3 A3]:q.(rise)
2: r:q [G3 B3 D4]:e(shout) r:e [F3 A3 D4]:q.(distant) [F3 B3 D4]:q.(rise)
3: r:q [F3 A3 D4]:e(shout) r:e [D3 F3 A3]:q.(distant) [F3 A3 C4]:q.(rise)
4: [G3 C#4 E4]:q. [A3 C#4 F4]:q [G3 C#4 E4]:q(shout) r:q.
5: [A3 C4 F4]:q.(rise) [F3 Bb3 D4]:q.(shout) [D3 F3 A3]:q(distant) r:q
6: [G3 C4 E4]:q.(rise) [E3 G3 C4]:q.(shout) [C#3 E3 A3]:q(distant) r:q
7: [F3 A3 C4 E4]:h.+q(rise) r:q
8: [G3 Bb3 C#4]:q(shout) r:e [G3 Bb3 C#4]:q(shout) [A3 C#4 E4]:q.(rise) r:q
9: [D3 F#3 A3 E4]:q. r:e [F#3 A3 D4]:e(shout) r:*
]])
for _, n in ipairs(fold) do
    n.beat = n.beat+rand(.009, .054)
    n.duration = n.duration*(n.word=="shout" and .46 or .95)
    play(vault, n, {gain = n.word=="shout" and .317 or .37, pan = .37})
end
room(2.7, .39)

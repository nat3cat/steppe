-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local fold = phrase([[
 1: r:q. [F3 A3 E4]:e(shout) r:q [F3 A3 E4]:q.(distant) r:e
 2: r:e [F3 B3 D4]:h(distant) r:e [F3 A3 C4 E4]:e(shout) r:e [F3 A3 D4]:e(shout) r:e
 3: [D3 F3 A3]:h.+q(rise) r:q
 4: [G3 C#4 E4]:q. [A3 C#4 F4]:q r:e [G3 C#4 E4]:q(shout) r:q
 5: r:q. [F3 A3 E4]:e(shout) r:q [D3 F3 A3]:q.(distant) r:e
 6: [F3 A3 D4]:h.(rise) [E3 A3 C4]:e(shout) r:e [F3 A3 B3]:e(shout) r:e
 7: [D3 F3 A3]:h.(distant) [G3 Bb3 Db4]:h
 8: [G3 Bb3 D4]:e(shout) r:q. r:e [G3 Bb3 C#4]:q.(shout) r:q
]])
for _, n in ipairs(fold) do
    n.beat = n.beat+rand(.009, .054)
    n.duration = n.duration*(n.word=="shout" and .46 or .95)
    play(vault, n, {gain = n.word=="shout" and .317 or .37, pan = .37})
end
room(2.7, .39)

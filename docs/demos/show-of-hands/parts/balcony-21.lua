-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local fold = phrase([[
1: r:e [Eb2 Bb2 G3 D4 A4]:h.+q(rise) r:e
2: [D2 F3 Bb3 A4]:h.+q.(distant) r:e
3: [C2 G2 E3 Bb3 D4]:h.+q(rise) r:q
4: [A1 E2 G3 C#4 F4]:h.(rise) [G3 C#4 E4]:e(shout) r:q.
]])
for i, n in ipairs(fold) do
    n.beat = n.beat+.017+rand(0, .195)
    n.duration = n.duration*.96
    play(vault, n, {gain = .38, pan = .69*math.sin(i*3.371)})
end
room(3.5, .52)

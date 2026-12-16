-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local tune = phrase([[
1: r:h f D6:e(fall) A5:e F5:q D5:e(pipe) F5:e
2: B5:q.(slide) A5:q(pipe) G5:e F5:q(fall) D5:e G5:e(pipe)
3: r:h Bb5:e(slide) F5:e D5:q A5:q(fall)
4: E5:q.(pipe) D5:q(pipe) C#5:e D5:e E5:e G5:e A5:e
5: F5:q.(slide) D5:q.(fall) Bb4:q(pipe) C5:q
6: E5:q.(slide) C5:q.(fall) A4:q(pipe) C#5:q(pipe)
7: D5:q(pipe) A4:e(fall) A4:e C5:e E5:e F5:e(pipe) G5:e A5:q(slide)
8: E6:q(slide) r:e C#6:q(fall) D6:e(pipe) C#6:e Bb5:e A5:e G5:e
9: F#5:q.(slide) r:e D5:e(pipe) r:*
]])
for _, n in ipairs(tune) do
    local b = n.beat_in_bar
    n.duration = n.duration*(n.duration>=1 and 1.01 or .87)
    n.beat = n.beat+(b%1==.5 and .049 or .015)
    play(bird, n, {gain = n.key>=82 and .405 or .56, pan = .38})
end
echo(.328, .19, .16)
room(2.8, .39)

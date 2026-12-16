-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Stay behind when the feet stop.
local tune = phrase([[
 1: f F5:q.(slide) D5:q.(fall) Bb4:q(pipe) C5:q
 2: E5:q.(slide) C5:q.(fall) A4:q(pipe) C#5:q(pipe)
 3: D5:q(pipe) A4:e(fall) A4:e C5:e E5:e F5:e(pipe) G5:e A5:q(slide)
 4: C6:q.(slide) A5:q(fall) G5:e F5:q Eb5:e(pipe) D5:e(pipe)
 5: Bb5:q.(slide) G5:q.(fall) D5:q(pipe) C5:q
 6: F5:q.(slide) E5:e(pipe) D5:q C#5:e(pipe) D5:e E5:q
 7: F5:q(pipe) A4:e(fall) A4:e C5:e E5:e F5:e(pipe) G5:e A5:q(slide)
 8: A5:q.(pipe) r:e Eb6:e(fall) D6:e C#6:e A5:e r:q

 9: r:h. A4:q(clap) G4:q(pipe)
10: F4:q.(fall) D4:h.(pipe) r:e
11: r:e E4:e(slide) G4:e(pipe) Bb4:q(pipe) D5:q(slide) C5:q.(pipe)
12: C#5:q.(fall) r:q E5:e(clap) r:q E5:e(pipe) F5:s(fall) E5:s(pipe)
]])
for i, n in ipairs(tune) do
    if n.bar>8 then
        n.beat = n.beat+.05*math.sin(i*4.4)+.056
        play(bird, n, {gain = .63, pan = .54*math.cos(i*.42)})
    else
        n.duration = n.duration*(n.duration>=1 and 1.01 or .87)
        n.beat = n.beat+(n.beat_in_bar%1==.5 and .049 or .015)
        play(bird, n, {gain = n.key>=82 and .424 or .61, pan = .25})
    end
end
echo(.328, .34, .22)
room(3, .415)

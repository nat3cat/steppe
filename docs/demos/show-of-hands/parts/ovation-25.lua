-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local tune = phrase([[
1: r:e f A4:q(mark) D5:q.(call) C#5:s(slip) D5:s F5:q(call) E5:e
2: D5:q(slip) r:e mp B4:q.(away) f A4:q G4:e D4:e
3: r:e F4:q(mark) Bb4:q.(call) A4:s(slip) Bb4:s D5:q(call) C5:e
4: B4:q.(slip) Bb4:e A4:e G4:q E4:e D4:e C#4:e
5: F4:q.(call) D4:q.(slip) Bb3:e(mark) A3:e(mark) C4:q(call)
6: E4:q.(call) C4:q.(slip) A3:e(mark) G3:e(mark) C#4:q(call)
7: D4:q A4:e(call) A4:e C5:e E5:e F5:e(call) G5:e A5:q(call)
8: A5:q(call) r:e A4:q(mark) D5:s(call) E5:s F5:e G5:e A5:e A4:e(mark)
9: [D4 F#4 A4 B4]:q.(call) r:e [A3 D4 F#4]:e(mark) r:*
]])
for _, n in ipairs(tune) do
    local b = n.beat_in_bar
    n.beat = n.beat+(b==1.5 and .04 or b%1==.5 and .039 or .019)+rand(-.014, .015)
    n.duration = n.duration*(n.duration<.4 and 1.11 or b==1.5 and .9 or .77)
    if n.word=="mark" then n.duration = math.min(.45, n.duration) end
    local last = n.bar==9
    play(horn, n, {gain = last and .31 or .495, pan = -.29})
    if n.word=="call" and not last then
        play(horn, n.beat+.043, n.key-12, n.duration*.79,
             {gain = .24, velocity = .62, pan = .57, word = "slip"})
    end
end
echo(.309, .19, .139)
room(2.46, .22)

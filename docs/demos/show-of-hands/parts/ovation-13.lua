-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

local tune = phrase([[
1: f D4:h.(call) r:e A4:e(mark) C5:e(mark) D5:e(mark)
2: G4:h.(slip) E4:q(mark) G4:e(call) r:e
3: F4:h.(away) D5:q(call) C5:q(mark)
4: Bb4:q(mark) A4:e(call) F4:q(slip) C4:e Eb4:q(mark) F4:q(call)
5: G4:h.(call) r:e D4:e(mark) F4:e(mark) G4:e(mark)
6: Bb4:h.(slip) G4:e(mark) F4:e(mark) E4:e(call) r:e
7: A4:h.(away) F5:q(call) E5:q(mark)
8: D5:q.(call) r:e [G4 Bb4]:e(mark) [F4 A4]:e(mark) [E4 G4]:e(mark) [C#4 E4]:e(mark) r:q
]])
for _, n in ipairs(tune) do
    local b = n.beat_in_bar
    n.duration = n.duration*(n.word=="mark" and .45 or .98)
    n.beat = n.beat+(b%1==.5 and .02 or 0)
    play(horn, n, {gain = .418, pan = -.36})
    if b==0 then
        play(horn, n.beat+.048, n.key-12, n.duration*.956, {gain = .226, pan = -.53, word = "away"})
    end
end
echo(.214, .14, .135)
room(2.7, .28)

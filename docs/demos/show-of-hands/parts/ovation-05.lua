-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The first eight bars of the tune. Try a different word on the A.
local tune = phrase([[
 1: r:e f A4:q(mark) D5:q.(call) C#5:s(slip) D5:s F5:q(call) E5:e
 2: D5:q(slip) r:e mf B4:q.(away) A4:q G4:e D4:e
 3: r:e f F4:q(mark) Bb4:q.(call) A4:s(slip) Bb4:s D5:q(call) C5:e
 4: B4:q.(slip) Bb4:e A4:e G4:q E4:e D4:e C#4:e
 5: r:e f A4:q(mark) D5:q.(call) C#5:s(slip) D5:s A5:q(call) G5:e
 6: F5:q.(slip) E5:e D5:q(mark) B4:q r:q
 7: r:e F4:q(mark) Bb4:e(call) r:e D5:q(mark) Eb5:e(slip) D5:e C5:e
 8: A4:e(mark) Bb4:e(slip) A4:e(mark) r:q C#5:e(call) E5:e(call) G5:e(call) r:q
]])

-- Place the clipped notes and the lower player by their written beats.
-- This way you can try any other word without losing an octave or
-- changing how long a note lasts. The same hook comes round three times.
local short = {.5, 10.5, 20.5, 27, 30.5, 32.5, 35, 36}
local doubled = {1.5, 3.5, 11.5, 13.5, 15, 21.5, 23.5, 25, 31.5, 37.5, 38, 38.5}
local function on(list, at)
    for _, beat in ipairs(list) do
        if beat == at then return true end
    end
    return false
end

for _, n in ipairs(tune) do
    local written = n.beat
    local b = n.beat_in_bar
    n.beat = n.beat+(b==1.5 and .044 or b%1==.5 and .039 or .01)+rand(-.015, .015)
    n.duration = n.duration*(n.duration<.4 and 1.13 or b==1.5 and .98 or .78)
    if on(short, written) then n.duration = .46 end
    play(horn, n, {gain = .48, pan = -.18})
    if on(doubled, written) then
        play(horn, n.beat+.039, n.key-12, n.duration*.86,
             {gain = .245, velocity = .58, pan = .37, word = "slip"})
    end
end
echo(.331, .23, .16)
room(3.05, .25)

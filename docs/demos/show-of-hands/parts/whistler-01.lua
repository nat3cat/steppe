-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Wait for the first replies from across the theatre.
local invitation = phrase([[
 2: r:q. D5:h.(clap) E5:e(pipe)
 3: F5:h(slide) E5:e(fall) D5:q.(pipe) r:q
 4: r:q D5:e(clap) E5:q(pipe) C#5:q(fall) Bb4:s(pipe) A4:s(pipe) r:q

 9: r:h. A5:e(pipe) r:e F5:s(fall) E5:s D5:e
10: r:q. B5:q(slide) A5:e(pipe) G5:e E5:e D5:q(fall)
11: r:h. Bb5:q(slide) A5:e G5:e
12: A5:q.(pipe) r:q A5:q(fall) r:q.
]])
for _, n in ipairs(invitation) do
    local far = n.bar>4
    n.duration = n.duration*.9
    n.beat = n.beat+(far and .046 or 0)
    play(bird, n, {gain = far and .37 or .706, pan = far and .51 or .33})
end
echo(.326, .29, .231)
room(3, .435)

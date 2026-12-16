-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Where did the singer take a breath? Listen in 10 ms steps.
local hop = .01
local levels, peak = {}, 0
for i = 1, math.ceil(input_seconds / hop) do
    levels[i] = level((i-1)*hop, hop)
    peak = math.max(peak, levels[i])
end

-- Wait for five quiet steps between syllables. Measure pitch near the
-- middle of each one, clear of the slide up and the breath at the end.
local words = {}
local start, last
for i, v in ipairs(levels) do
    if v > peak * .136 then
        start = start or (i-1)*hop
        last = i*hop
    elseif last and i*hop > last + .042 then
        local len = last - start
        if len > .08 then
            local mid = start + len*.55
            local window = math.min(.2, len*.7)
            local p = pitches(mid-window*.5, window, 3)
            if p[1] then
                words[#words+1] = {
                    at=start, dur=len, stop=last, key=p[1].key,
                    pitch=p[1].midi, level=level(start, len)
                }
            end
        end
        start, last = nil, nil
    end
end
assert(#words >= 1, "Give this player a song with room for an answer")

local endword = words[#words]
local h = endword.key
local left = beat_at(endword.stop)
local enter = left + .24
report("Last", h, left, enter)
report("Words", words)

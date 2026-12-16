-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Where did the singer take a breath? Listen in 10 ms steps.
local hop = .01
local levels, peak, quiet = {}, 0, 1
for i = 1, math.ceil(input_seconds / hop) do
    local v = level((i-1)*hop, hop)
    levels[i] = v
    peak, quiet = math.max(peak, v), math.min(quiet, v)
end

-- The singer is alone. A ringing upper harmonic can be louder than
-- the note itself. Take the lowest strong candidate clear of the scoop.
-- On a long, joined line, sing back the ending.
local function hear(start, len)
    local mid = start + len - math.min(.45*len,.31)
    local window = math.min(.2, len*.7)
    local p = pitches(mid-window*.5, window, 3)
    local low = p[1]
    for _, tone in ipairs(p) do
        if tone.strength > .35 and tone.midi < low.midi then low = tone end
    end
    if not low or len < .54 then return low end

    -- Centre a wide vibrato by hearing the neighbours too.
    local sum, count = low.midi, 1
    for i = -2, 2 do
        if i ~= 0 then
            for _, tone in ipairs(pitches(mid + .05*i - .055, .11, 6)) do
                if math.abs(tone.midi-low.midi) < 1.9 then
                    sum, count = sum+tone.midi, count+1
                    break
                end
            end
        end
    end
    return {key=math.floor(sum/count+.5), midi=sum/count}
end

-- Give a quiet ending a chance. Count the cut at the end as a breath.
local gate = math.min(peak*.2, math.max(peak*.075, quiet*1.6))
local words = {}
local start, last
for i = 1, #levels+4 do
    if (levels[i] or 0) > gate then
        start = start or (i-1)*hop
        last = math.min(i*hop, input_seconds)
    elseif last and i*hop > last + .035 then
        local len = last - start
        local note = len > .08 and hear(start, len)
        if note then
            words[#words+1] = {
                at=start, dur=len, stop=last, key=note.key,
                pitch=note.midi, level=level(start, len)
            }
        end
        start, last = nil, nil
    end
end
assert(#words >= 1, "Give this player a solo phrase with a clear last note")

local endword = words[#words]
local h = endword.key
local left = beat_at(endword.stop)
local enter = left + .24
assert(enter + 4.88 <= beats, "Let the singer finish by beat 6.88 to leave time for the reply")
report("Last", h, left, enter)
report("Words", words)

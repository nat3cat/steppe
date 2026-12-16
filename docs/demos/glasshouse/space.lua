-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The mix makes room for the player's foot. Depth is the dip at the hit in dB.
-- Leave the last few milliseconds of the previous recovery for the new attack.
local depth = control("Depth", 6.1, 0, 24)
local recovery = control("Recovery", .1, .04, .3)
local steps = part()
local function point(at, amount)
    curve(at, math.max(target_min, base(at)-amount))
end
local last = -1
if steps[1].beat>0 then point(0,0) last=0 end
for i,hit in ipairs(steps) do
    local at = hit.beat
    local after = steps[i+1] and steps[i+1].beat or beats+.01
    if at>last and after>at then
        local lead = math.max(0,at-.009)
        if lead>last and lead<at then point(lead,0) end
        point(at,depth)
        last = at
        -- Draw the same release in seconds at any tempo.
        for _,x in ipairs({.07,.26,.68,1.5,3.7}) do
            local pos = beat_at(x*recovery,at)
            if pos>=after-.009 or pos>=beats then break end
            local fall = x==3.7 and 0 or math.log(1-.89*math.exp(-x))/math.log(.11)
            point(pos,depth*fall)
            last = pos
        end
    end
end
if last<beats then point(beats,0) end

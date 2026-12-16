-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The left hand takes the bass. The right hand has a favourite shape for
-- each chord. After a chord edit it reaches for the nearest notes that fit.
local function harmony(bar, at)
    local shapes = {
        D={26,54,57,61,64,69}, c={37,52,56,59,64,68}, b={35,50,54,57,61,64},
        f={30,52,57,61,68}, A={33,52,56,59,61,64}, E={28,50,56,59,64,66},
        g={32,50,54,59,62}, X={37,53,56,59,62,68}, G={31,54,57,59,62,66}, B={35,51,57,61,66}
    }
    local shape = shapes[chart[bar+1]]
    local chord = chord_at(at)
    local function nearest(want, bass, floor)
        if not chord then return want end
        local best
        for i,n in ipairs(chord) do
            if not bass or i==1 then
                local p = want + (n-want+6)%12-6
                while p<=floor do p = p+12 end
                if not best or math.abs(p-want)<math.abs(best-want) then best=p end
            end
        end
        return best
    end
    local hand = {}
    for j=2,#shape do hand[j-1] = nearest(shape[j],false,hand[j-2] or 0) end
    return nearest(shape[1],true,0),hand
end

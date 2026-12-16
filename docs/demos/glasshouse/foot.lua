-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Glasshouse • the heel. The drum and both volume curves read this one part.
local steps = {
    {0,1.79,2.51}, {0,.78,2.29,3.54}, {0,1.52,2.78}, {0,.79,2.53,3.29}
}
local pull = control("Pull", 0, -.09, .09)
for bar=4,55 do
    if bar<28 or bar>=36 then
        local stop = (bar==11 or bar==27 or bar==39 or bar==55) and 2.49 or 4
        for _,step in ipairs(steps[1+bar%4]) do
            if step<stop and (bar<36 or bar>=40 or step==0) then
                local down = step==0
                note(4*bar+step+(down and 0 or pull),36,.25,down and 127 or 107,10)
            end
        end
    end
end

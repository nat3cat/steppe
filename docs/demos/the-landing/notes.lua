-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Let the last vowel choose the root. The pickup on B stays put.
local flight = math.floor(control("Flight",3,1,4)+.5)
local root = h - 24
if root > 46 then root = root - 12 end

-- The bass joins the singer a little earlier on each flight.
if flight == 2 then
    note(1.57,35,.32,68)
    note(2.36,42,.48,56)
    note(3.32,40,1.5,72)
elseif flight == 3 then
    note(.03,35,.47,89)
    note(1.54,42,.8,61)
    note(3.08,38,.21,68)
    note(3.56,40,.73,80)
elseif flight == 4 then
    note(0,40,1.89,78)
end

note(enter+.02,  root, .51,98)
note(enter+.785, root + (flight==3 and 7 or -5), .74,73)
note(enter+1.8,  root, .31,84)
note(enter+2.56, root+7, .22,55)
local hold = flight==4 and 2.53 or 1.28
note(enter+2.89, root, math.min(hold, beats-enter-2.9),96)
if flight < 4 then note(11.32,35,.39,58) end

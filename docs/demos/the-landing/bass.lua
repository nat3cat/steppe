-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- An upright with a thumb sliding down its neck.
local wood = knob("Wood",.63,0,1)
local palm = knob("Palm",.74,.23,2)
local fall= .92*velocity*decay(.026) - .17*attack(.16) + .04*drift(6)
local f=pitch*2^(fall/12)
local pluck=sine(f)+(.37+.22*velocity)*sine(2.004*f)*decay(.32)
    + wood*(.42*sine(3.005*f)+.23*sine(4.013*f))*decay(.14)
local hit=bandpass(noise(),880,.63)*decay(.018) + .31*sine(196)*decay(.035)
local bass=instrument("Stair runner",(pluck+.87*wood*hit)*attack(.002)*exp(-travel(1/palm))*
    adsr(.002,0,1,.117),{gain=.299,dynamics="both",voices=5})
-- @example
play(bass,0,42,.92)

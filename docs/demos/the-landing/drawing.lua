-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Open the windows as the singer lets go, then close them for the next flight.
local spread = control("Rise",16,0,27)
curve(0,           -spread)
curve(left,        -spread)
curve(enter+.39,   -2.15)
curve(enter+1.93,   0)
curve(enter+3.37,  -5.5)
curve(beats,       -spread)

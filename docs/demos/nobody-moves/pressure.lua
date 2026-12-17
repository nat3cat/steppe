-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Press the seven keys together. Keep them down.
local d, a, D, E, F, A, C = 50, 57, 62, 64, 65, 69, 72
for _, n in ipairs({d, a, D, E, F, A, C}) do note(0, n, 116, 83) end

-- A single breath. Its highest point can come early or late.
local points = 0
local finish = {}
local function arc(n, start, width, force, peak)
    assert(not finish[n] or finish[n] <= start+.0001,
           "two pressures cross on " .. n .. " at " .. start)
    finish[n] = start+width
    local steps = math.max(9, math.floor(13*width))
    for i = 0, steps do
        local x = i/steps
        local up = x < peak and x/peak or (1-x)/(1-peak)
        local amount = math.sin(.5*math.pi*up)
        midi_control({kind = "poly", beat = start+x*width, number = n,
                      value = math.floor(127*force*amount+.5)})
        points = points+1
    end
end

-- 1. Far bank
arc(D, 2.23, 2.08, .68, .47)
arc(E, 3.61, 1.1, .78, .45)
arc(F, 4.16, 2.88, .91, .30)
arc(A, 6.10, 1.51, .87, .39)
arc(F, 7.35, .98, .90, .3)
arc(E, 7.85, 3.35, .82, .21)
arc(d, 9.07, 4.34, .61, .49)
arc(A, 11.27, 1.04, .83, .34)
arc(C, 11.86, 3.34, .93, .33)
arc(A, 14.11, 1.17, .91, .36)
arc(F, 14.94, 1.15, .82, .31)
arc(D, 15.44, 4.38, .94, .19)
arc(a, 16.22, 4.17, .68, .52)
arc(E, 19.03, .77, .91, .45)
arc(F, 19.66, .78, .91, .44)
arc(E, 20.29, 1.94, .88, .25)
arc(D, 21.81, 4.93, .92, .28)
arc(d, 22.42, 5.16, .72, .45)
arc(A, 23.69, 4.02, .63, .54)
arc(C, 24.38, 3.56, .47, .68)

-- 2. A small motor under the floor. In seven.
local function tap(n, t, p)
    arc(n, t, .44, p, .22)
end
for k = 0, 3 do
    local t = 28+k*7
    local lean = ({.66, .77, .92, 1})[k+1]
    local up = ({D, F, A, C})[k+1]
    for j, n in ipairs({d, a, d, a, d, d, a}) do
        local when = ({0, .52, 1.49, 2.02, 2.96, 3.55, 4.53})[j]
        tap(n, t+when, lean*({1, .8, .77, .94, .85, .67, .97})[j])
    end
    arc(up, t+.73, 1.4, lean, .56)
    tap(up, t+2.37, lean*.78)
    arc(k < 2 and E or F, t+3.14, 1.48, lean, .22)
    arc(k == 3 and E or up, t+4.6, 2.16, lean, .19)
    tap(a, t+5.38, lean*.7)
    tap(d, t+5.99, lean*.93)
    tap(a, t+6.48, lean*.71)
end

-- 3. Lift
arc(d, 56, 5.4, .94, .46)
arc(a, 56.18, 3.9, .78, .26)
arc(D, 56.21, 4.4, .94, .37)
arc(A, 56.86, 2.74, .96, .5)
arc(C, 57.27, 4.74, .97, .61)
arc(A, 59.85, 2.54, .83, .58)
arc(E, 60.63, 3.4, .83, .59)
arc(a, 61.4, 3.76, .83, .4)
arc(F, 62.18, 2.63, .9, .38)
arc(D, 63.29, 1.25, .81, .24)
arc(E, 64.37, 3.2, .91, .38)
arc(d, 65.23, 2.06, .85, .24)
arc(C, 65.82, 1.56, .92, .5)
arc(F, 66.66, .87, .84, .5)
arc(A, 67, 2.09, .89, .66)
arc(D, 67.51, 2.77, .88, .54)
arc(d, 68.45, 2.22, 1, .26)
arc(F, 68.54, 2.22, .71, .5)
arc(C, 69.11, 1.84, .91, .38)
for i, n in ipairs({C, A, F, E, D, a, d}) do
    local t = 71+(i-1)*.393
    tap(n, t, .88)
    arc(n, t+1.13, 2.52, .88, .33)
    arc(n, t+4, 4.16, .97, .79)
end

-- 4. Turn the first line over
arc(C, 84.23, 2.08, .84, .47)
arc(A, 85.61, 1.10, .84, .45)
arc(F, 86.16, 2.88, .94, .30)
arc(E, 88.10, 1.51, .95, .39)
arc(F, 89.35, .98, .9, .3)
arc(D, 89.85, 3.35, .94, .21)
arc(a, 91.07, 4.34, .68, .49)
arc(D, 93.27, 1.04, .83, .34)
arc(E, 93.86, 3.34, .95, .33)
arc(F, 96.11, 1.17, .91, .36)
arc(A, 96.94, 1.15, .82, .31)
arc(C, 97.44, 4.38, .82, .19)
arc(d, 98.22, 5.17, .72, .52)
arc(F, 101.03, .77, .91, .45)
arc(E, 101.66, .78, .91, .44)
arc(F, 102.29, 1.94, .88, .25)
arc(D, 103.81, 5.93, .78, .28)
arc(a, 104.42, 5.16, .76, .45)
arc(d, 105.69, 6.02, .69, .54)
arc(A, 106.38, 5.06, .53, .68)
arc(E, 109.52, 3.7, .69, .36)
arc(D, 111.47, 3.93, .52, .65)
report("Points", points)

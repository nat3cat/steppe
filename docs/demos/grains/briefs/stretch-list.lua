-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio
-- Brief: freeze.lua built the earlier way, as a list of every output frame
-- handed to buffer.istft at the end. Same values as freeze.lua (before its
-- normalize); about three times the peak memory.
local x = buffer.input(0, 0, 4)
local size, hop = 2048, 512
local F = buffer.stft(x, size, hop)
local mags, steps = {}, {}
for j = 1, #F do mags[j] = F[j]:abs() end
for j = 1, #F - 1 do steps[j] = F[j + 1]:angle() - F[j]:angle() end
local frames = math.floor(20 * x:rate() / hop)
local knots = buffer.array({0, 0.1, 0.25, 0.55, 0.7, 1})
local places = buffer.array({0, 0.5, 0.6, 0.6, 0.7, 0.95})
local phase = F[1]:angle()
local list = {}
for k = 1, frames do
    local p = 1 + buffer.interp((k - 1) / (frames - 1), knots, places) * (#F - 2)
    local j = math.floor(p)
    local f = p - j
    list[k] = buffer.polar(mags[j] * (1 - f) + mags[j + 1] * f, phase)
    phase = phase + steps[j]
end
local y = buffer.istft(list, hop)
report("stretch", y:info())
emit(y:play(t), 0, beat_at(y:seconds()), 1)

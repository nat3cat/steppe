-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio
-- Brief: the grain cloud with b:read and a list mix (every grain alive at once).
-- 46.1 M units, 80.8 MiB peak. With N = 3600 over 48 s it passes 128 MiB.
-- Shared grain schedule: deterministic so NumPy can replay it exactly.
local x = buffer.input(0)
local sr = x:rate()
local N, glen = 900, math.floor(0.09 * sr)
local n_out = math.floor(12 * sr)
local semis = {0, 7, 12, -12, 19}
local function frac(v) return v % 1 end
local function grain(i)
    local c = (0.1 + 0.8 * i / N) * #x + (frac(i * 0.6180339887498949) - 0.5) * 0.25 * sr
    local at = math.floor(i * (n_out - glen) / N + (frac(i * 0.7548776662466927) - 0.5) * 0.02 * sr)
    return math.floor(c), 2 ^ (semis[i % 5 + 1] / 12), math.max(0, at),
        0.12 + 0.08 * frac(i * 0.5698402909980532)
end
local win = buffer.hann(glen)
local j = buffer.time(glen / sr)
local places = {}
for i = 0, N - 1 do
    local s, r, at, g = grain(i)
    places[#places + 1] = {x:read(j * r + s / sr) * win, at, g}
end
local cloud = buffer.mix(n_out, places)
report("cloud", cloud:info())
emit(cloud:play(t), 0, beat_at(cloud:seconds()), 1)

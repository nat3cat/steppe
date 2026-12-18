-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio
-- Pollen over a voice: 900 pitched grains drift through a recording in
-- twelve seconds, spread across the stereo field.
--
-- Bind a recording as the score's input (Material). Every grain is read
-- with x:read at a fractional speed and overlap-added by a streamed
-- buffer.mix, so only one grain is alive at a time. The schedule uses no
-- random numbers: reference.py replays it in NumPy.
local x = buffer.input(0)
local sr = x:rate()
local N, glen = 900, math.floor(0.09 * sr)       -- grains, frames per grain
local n_out = math.floor(12 * sr)
local semis = {0, 7, 12, -12, 19}                -- a chord of read speeds
local times = buffer.time(glen / sr, sr)         -- 0 .. 90 ms of read time
local window = buffer.hann(glen):with_rate(sr)

local function frac(v) return v % 1 end
-- Grain i (0-based): where it reads, how fast, where it lands, how loud.
local function grain(i)
    local from = (0.1 + 0.8 * i / N) * #x + (frac(i * 0.6180339887498949) - 0.5) * 0.25 * sr
    local at = math.floor(i * (n_out - glen) / N + (frac(i * 0.7548776662466927) - 0.5) * 0.02 * sr)
    return math.floor(from), 2 ^ (semis[i % 5 + 1] / 12), math.max(0, at),
        0.12 + 0.08 * frac(i * 0.5698402909980532), frac(i * 0.4142135623730951)
end

-- One side of the cloud: each grain at its constant-power pan gain.
local function side(gain_of)
    return buffer.mix(n_out, N, function(k)
        local from, ratio, at, gain, pan = grain(k - 1)
        return x:read(times * ratio + from / sr) * window, at, gain * gain_of(pan)
    end)
end
local left = side(function(pan) return math.cos(pan * pi / 2) end)
local right = side(function(pan) return math.sin(pan * pi / 2) end)

report("Pollen", {grains = N, seconds = left:seconds(), left = left:info(), right = right:info()})
emit(stereo(left:play(t), right:play(t)), 0, beat_at(left:seconds()), 1)

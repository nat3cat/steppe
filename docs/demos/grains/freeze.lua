-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio
-- Held breath: a recording read through its spectrum along a curve. It
-- plays at its own pace, slows to a standstill, holds one moment as a
-- drone, then drifts on at a fraction of the speed.
--
-- Bind a recording as the score's input (Material); the first four
-- seconds are used. A phase vocoder: magnitudes are interpolated between
-- analysis frames, phases advance by each frame's own step. buffer.istft
-- asks for each output frame when it needs it, so no list of frames is
-- kept. reference.py replays it in NumPy.
local x = buffer.input(0, 0, 4)
local size, hop = 2048, 512
local F = buffer.stft(x, size, hop)
local mags, steps = {}, {}
for j = 1, #F do mags[j] = F[j]:abs() end
for j = 1, #F - 1 do steps[j] = F[j + 1]:angle() - F[j]:angle() end

local frames = math.floor(20 * x:rate() / hop)    -- twenty seconds out
-- Where the read head is (0 = start, 1 = end) at each point of the output:
-- its own speed for two seconds, a slow stop, a held moment, a drift on.
local knots = buffer.array({0, 0.1, 0.25, 0.55, 0.7, 1})
local places = buffer.array({0, 0.5, 0.6, 0.6, 0.7, 0.95})
local phase = F[1]:angle()
local y = buffer.istft(frames, hop, function(k)
    local p = 1 + buffer.interp((k - 1) / (frames - 1), knots, places) * (#F - 2)
    local j = math.floor(p)
    local f = p - j
    local frame = buffer.polar(mags[j] * (1 - f) + mags[j + 1] * f, phase)
    phase = phase + steps[j]
    return frame
end)

report("Held breath", {frames = frames, stretch = y:info()})
emit(y:normalize(0.8):play(t), 0, beat_at(y:seconds()), 1)

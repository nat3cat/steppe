-- The answer plays between the triplets. Strong strokes leave a low octave.
-- Read Light at each strike, then mirror it across the stereo field.
local light = buffer.input(0)
local thread = sine(pitch + 1.3 * sine(4)) + .27 * sine(3.005 * pitch)
local ring = thread * decay(.19) * velocity
local low = sine(pitch) * adsr(.012, .3, .33, .16)
for _, n in ipairs(part()) do
    local frame = 1 + math.floor(seconds(n.beat) * sample_rate)
    local side = -light[frame]
    play(ring, n.beat + 1/6, n.key + 12, .72,
         {pan=side, gain=.21, velocity=n.velocity/127})
    if n.velocity > 105 then
        play(low, n.beat, n.key - 12, .9, {gain=.27})
    end
end
echo(seconds(.75), .32, .23)

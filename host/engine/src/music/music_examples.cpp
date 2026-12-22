// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The editor's starters are ordinary scores. A client can read and play
// exactly the examples a musician sees on opening the window.
#include "music/music_publish.h"

namespace supple::engine::music_code {
namespace {
struct Example {
    const char* name;
    const char* about;
    const char* source;
};

constexpr Example kGestures[] = {
    {"Breathe", "Lower the lane for a moment, then ease it back",
     R"lua(-- Hear the track duck and come back in time
local db = target_unit == "dB"
local depth = control("Depth", db and 6 or 30, 0,
                      db and 18 or 100)
local turn = control("Turn", 0.35, 0.1, 0.9)
local dip = beats * turn

curve(0, base(0), "slow")
curve(dip, math.max(target_min, base(dip) - depth),
      "bezier", 0.35)
curve(beats, base(beats)))lua"},
    {"Pendulum", "Swing to either side of the original curve",
     R"lua(local db = target_unit == "dB"
local reach = control("Reach", db and 4 or 65, 0,
                      db and 12 or 100)
local swings = math.floor(control("Swings", 2, 1, 8))
curve(0, base(0), "slow")
for i = 1, swings * 2 do
    local b = (i - 0.5) * beats / (swings * 2)
    local side = i % 2 == 1 and -1 or 1
    local v = base(b) + side * reach
    curve(b, math.max(target_min, math.min(target_max, v)), "slow")
end
curve(beats, base(beats)))lua"},
    {"Make room", "Give a recording space just before it gets loud",
     R"lua(-- Select a recording in Material. Listen ahead of each point.
assert(input_seconds > 0, "Choose a recording in Material")
local volume = target_unit == "dB"
local depth = control("Depth", volume and 4 or 30, 0,
                      volume and 18 or 100)
local ahead = control("Look ahead", 0.04, 0, 0.25)
local count = math.min(128, math.max(8, math.ceil(beats * 4)))
local last, dip = base(0), 0

curve(0, base(0), "slow")
for i = 1, count - 1 do
    local b = beats * i / count
    local rms = level(seconds(b) + ahead, 0.12)
    local db = 20 * math.log(math.max(0.00001, rms), 10)
    local amount = math.min(1, math.max(0, (db + 44) / 26))
    -- Move quickly out of the way and return more slowly.
    dip = math.max(amount, dip * 0.6)
    local v = math.max(target_min, base(b) - depth * dip)
    if math.abs(v - last) > 0.2 or i % 4 == 0 then
        curve(b, v, "slow")
        last = v
    end
end
curve(beats, base(beats)))lua"},
};

constexpr Example kExamples[] = {
    {"Rain glass", "A struck bell that bends into tune",
     R"lua(-- Two rims of a glass, just out of tune
local function rainGlass(ring, edge, fall)
    local f = pitch * (1 + fall * decay(0.035))
    local rim = sine(f) + 0.6 * sine(f * 1.005)
    local tap = sine(f * 2.76) + 0.4 * sine(f * 5.4)
    return (rim + edge * tap * decay(0.09))
        * attack(0.003) * decay(ring)
end

-- @example
local ring = knob("Ring", 0.38, 0.08, 1.2)
local edge = knob("Edge", 0.45, 0, 1)
local fall = knob("Drop", 0.03, 0, 0.2)
local glass = instrument("Rain glass", rainGlass(ring, edge, fall))

-- A little answer to the first three drops
local tones = { "D4", "A4", "E5", "F5", "A4", "C5" }
local steps = { 0, 2, 3, 6, 9, 10 }
for i, key in ipairs(tones) do
    local at = steps[i] * beats / 16
    play(glass, at, key, beats - at, 0.20, rand(-0.5, 0.5))
end

echo(seconds(0.75), 0.32, 0.23)
room(2.4, 0.22))lua"},
    {"Little round", "One bar of notation played by two hands",
     R"lua(-- A little round. Replace the numbered bar with one from the piano roll.
local function thumb(brass)
    local f = pitch * (1 + .013 * decay(.018))
    local tip = sine(3.01*f) + .5 * sine(5.87*f)
    local spring = sine(f) + .22 * sine(2*f + 1.8)
    return (spring + brass * velocity * tip * decay(.095))
        * adsr(.002, .18, .23, .24)
end

-- @example
local tin = knob("Brass", .64, 0, 1)
local after = control("Answer after", .88, .125, 1)
local keys = instrument("Thumb piano", thumb(tin))
local tune
if bar(2) >= 3 then
    tune = phrase([[
1: f A3:e. E4:s C5:e mf B4:e. G4:s p F#4:e r:*
]])
else
    tune = phrase("1: [A3 E4 G4]:x r:*")
end

-- Leave the last quarter of the item free for the answering player.
for _, n in ipairs(tune) do
    n.beat = n.beat * beats / 4
    n.duration = n.duration * .8 * beats / 4
end
play(keys, tune, {gain=.29, pan=-.32})
play(keys, tune, {at=after*beats/4, transpose=-12, gain=.19, pan=.32})
room(1.3, .2))lua"},
    {"Held question", "A MIDI phrase with a pedal lift that changes the answer",
     R"lua(-- Write the item. Choose Answer with music code on its item menu.
-- Turn Lift down to let the whistle in between the two phrases.
local lift = control("Lift", .54, .31, .72)
local touch = control("Touch", .85, .35, 1)

local function ask(start, length, keys)
    for i, key in ipairs(keys) do
        local weight = i == #keys and 104 or 90 - 6*i
        note((start + (i-1)*length)*beats, key, length*beats*.88,
             math.floor(weight*touch))
    end
end

ask(0, .08, {"D3", "A3", "E4", "B4"})
ask(.72, .075, {"E4", "A4", "F#4"})
pedal(0, lift*beats)
pedal(.73*beats, .25*beats, {depth=96})
cc("expression", {{0,64}, {.28*beats,103,"slow"},
                  {.70*beats,56}, {.91*beats,95,"lin"}}))lua"},
    {"After the pedal", "Play a MIDI part and answer in the gaps after pedal-up",
     R"lua(-- Choose a MIDI part. The echo waits for the player's foot to lift.
local function felt(hard)
    local f = pitch * (1 + .008 * decay(.018))
    local tip = hard * velocity * (sine(3.02*f) + .6*sine(5.09*f))
    return (sine(f) + .21*sine(2*f) + tip * decay(.09))
        * adsr(.003, .38, .16, .12)
end

local function whistle()
    local f = pitch * (1 - .026 * decay(.056))
    return (sine(f) + .22*sine(2*f + 1.2))
        * adsr(.022, .26, .38, .14)
end

-- @example
local near = instrument("Felt", felt(knob("Hardness", .53, 0, 1)))
local far = instrument("Whistle", whistle())
local volume = control("Player", .28, 0, .6)
local wait = control("Wait", .43, .125, 2)
local tune = part({
    {beat=0, key=50, duration=beats*.09, velocity=98},
    {beat=beats*.11, key=57, duration=beats*.1, velocity=70},
    {beat=beats*.24, key=64, duration=beats*.12, velocity=93},
    {beat=beats*.66, key=62, duration=beats*.1, velocity=72}
})

local free, first = 0, 1
for i, n in ipairs(tune) do
    if n.beat >= beats then break end
    local ring = math.min(n.ring or n.duration, beats - n.beat)
    play(near, n, {duration=ring, gain=volume, pan=-.25})
    free = math.max(free, n.beat + ring)

    -- In each gap give the last few notes back in reverse.
    local after = tune[i+1]
    local gap = math.min(beats, after and after.beat or beats) - free
    if gap >= wait then
        local count = math.min(3, i - first + 1)
        local step = math.min(.4, gap / (count+1))
        for j = 1, count do
            local key = tune[i-j+1].key
            if key <= 103 then key = key + 12 end
            play(far, free + j*step, key, step*.82,
                 {gain=.16/j^.4, pan=.32})
        end
        first = i + 1
    end
end
room(1.8, .2))lua"},
    {"Vowel choir", "Move two resonances through a held chord",
     R"lua(local open = knob("Vowel", 0.6, 0, 1)
local drift = knob("Drift", 0.004, 0, 0.02)
local breath = knob("Breath", 0.07, 0, 0.35)

local f = pitch * (1 + drift * sine(4.7))
local air = saw(f) + saw(f * 0.995) + breath * noise()
local mouth = bandpass(air, 360 + 420 * open, 5)
local throat = bandpass(air, 900 + 390 * open, 7)
local choir = instrument("Vowel choir",
    (mouth + 0.6 * throat + 0.22 * sine(f))
    * adsr(0.26, 0.35, 0.8, 0.6))

-- Pick up the chord under the start of this item
local notes = chord_at(0, 3) or chord("Am9", 3)
for i, key in ipairs(notes) do
    local at = (i - 1) * beats / 48
    play(choir, at, key, beats * 0.66, 0.19, rand(-0.6, 0.6))
end
room(3.6, 0.26))lua"},
    {"Pocket", "A swinging break with separate room sends",
     R"lua(local swing = control("Swing", 0.18, 0, 0.48)
local dust = knob("Dust", 0.025, 0.008, 0.09)

local drum = instrument("Felt drum",
    tanh(1.6 * sine(49 + 156 * decay(0.025)) * decay(0.12)))
local brush = instrument("Brush",
    highpass(noise(), 4600) * decay(dust))
local wood = instrument("Woodblock",
    sine(520 + 320 * decay(0.006)) * decay(0.048))

local step = beats / 16
for i = 0, 15 do
    local at = step * (i + (i % 2) * swing)
    local level = i % 4 == 0 and 0.19 or rand(0.055, 0.12)
    emit(brush, at, 0.5 * step, level, rand(-0.4, 0.4))
    if i == 0 or i == 7 or i == 10 then
        emit(drum, at, 2.8 * step, 0.49, 0, 1, 0)
    elseif i == 4 or i == 11 or i == 14 then
        emit(wood, at, step, 0.25, -0.2)
    end
end
room(0.7, 0.18))lua"},
    {"Turning tape", "Play a fragment of an audio item in two directions",
     R"lua(-- Choose Material to replace the test tone with a recording.
-- C4 reads the recording at its original speed.
local start = knob("Start", 0, 0, 1)
local back = knob("Reverse", 0.42, 0, 1)
local ring = knob("Ring", 0.2, 0.04, 0.8)
local rate = pitch / hz("C4")
local at = travel(rate)
local length = math.min(0.34, input_seconds)
local x = start * (input_seconds - length)
local voice
if input_frames > 0 then
    local _, peak = level(0, input_seconds)
    local f = sample(x + at)
    local r = sample(x + length - 1/input_rate - at)
    voice = (f + (r-f)*back) / math.max(0.12, peak)
else
    voice = sine(pitch) + 0.4*sine(pitch*2.01)*decay(0.09)
end
local tape = instrument("Turning tape",
    voice * attack(0.004) * decay(ring))

local keys = { 60, 67, 72, 63, 55, 60 }
local steps = { 0, 3, 4, 7, 10, 12 }
for i, key in ipairs(keys) do
    local beat = beats * steps[i] / 16
    play(tape, beat, key, math.min(1.6, beats-beat),
         0.27, rand(-0.5, 0.5))
end
room(2.3, 0.23))lua"},
    {"Follow the hits", "Play a bass part with the rhythm of a recording",
     R"lua(-- Choose Material for the drummer. Write to an instrument track.
local feel = control("Follow", 0.9, 0, 1)
local sensitivity = control("Sensitivity", 0.5, 0, 1)
local rhythm = {}
if input_frames > 0 then
    rhythm = hits(sensitivity, 0.07)
else
    for i, n in ipairs({0, 3.1, 6, 8.2, 10.1, 13.9}) do
        rhythm[i] = {beat=n*beats/16, strength=rand(0.35, 1)}
    end
end

local count = 0
for i, hit in ipairs(rhythm) do
    local grid = math.floor(hit.beat * 4 + 0.5) / 4
    local at = grid + feel * (hit.beat - grid)
    if beats - at > 0.01 then
        local keys = chord_at(at, 2) or chord("Dm9", 2)
        local key = hit.strength > 0.7 and keys[1]
                    or keys[1 + (i-1) % #keys]
        local vel = math.floor(36 + 84 * hit.strength)
        note(at, key, math.min(0.22, beats-at), vel)
        count = count + 1
    end
end
assert(count > 0, "No hits in range. Try more Sensitivity or a longer score."))lua"},
    {"Afterimage", "Make a keyboard voice from the overtones in a recording",
     R"lua(-- Choose Material, then move Listen across the recording.
-- Report shows the notes and overtones behind this sound.
local where = control("Listen", 0.15, 0, 1)
local ring = knob("Ring", 0.42, 0.08, 1.4)
local bloom = knob("Bloom", 0.55, 0, 1)
local tones, root = {}, 220
if input_frames > 0 then
    local at = where * math.max(0, input_seconds - 0.25)
    tones = partials(at, 0.25, 8)
    local notes = pitches(at)
    assert(#tones > 0, "A quiet spot. Move Listen to find a note.")
    root = (notes[1] or tones[1]).hz
    report("Possible notes", notes)
    report("Overtones", tones)
else
    for i, ratio in ipairs({1, 2.01, 3, 5.28, 6.02, 9.1}) do
        tones[i] = {hz=root*ratio, strength=1/i}
    end
    report("Demo partials", tones)
end

local voice, weight = 0, 0
for i, p in ipairs(tones) do
    local ratio = p.hz / root
    local bend = 1 + bloom * drift(1.2) * 0.005
    voice = voice + p.strength * sine(pitch*ratio*bend)
    weight = weight + p.strength
end
local air = instrument("Afterimage", voice / weight
    * attack(0.012) * decay(ring) * adsr(0,0,1,0.18))
local keys = chord_at(0, 3) or chord("Am9", 3)
for i, step in ipairs({1, 3, 5, 2, 4, 3}) do
    local at = (i-1) * beats / 7
    local key = keys[1 + (step-1) % #keys]
    play(air, at, key, beats/5, 0.34, rand(-0.6,0.6))
end
room(1.9, 0.26))lua"},
    {"Pocket kit", "Cut eight drum pads from the attacks of a recording",
     R"lua(-- A little drum machine, starting on C2. Choose Material to
-- replace the wooden blocks with attacks from a recording.
local function pocketKit(speed, spread)
    local sound, gate
    if input_frames > 0 then
        local found = hits(0.5, 0.08)
        local starts, lengths, trims = {}, {}, {}
        for i = 1, 8 do
            local key = 35 + i
            -- Spread the pads across the whole performance.
            local n = 1 + math.floor((i-1) * math.max(1, (#found-1)/7))
            local p = found[n]
            local at = p and p.seconds or (i-1) * input_seconds / 8
            local stop = p and found[n+1]
            local width = (stop and stop.seconds or input_seconds) - at
            local _, peak = level(at, 0.18)
            starts[key] = at
            lengths[key] = math.max(0.01, math.min(width, 0.24))
            trims[key] = 0.8 / math.max(peak, 0.1)
        end
        local x = travel(speed)
        local length = by_key(lengths)
        local edge = max(0, min(1, (length-x)*300))
        sound = sample(by_key(starts) + x) * by_key(trims) * edge
        gate = oneshot(length)
    else
        local f = by_key({C2=82,["C#2"]=230,D2=750,Eb2=165,
                          E2=415,F2=310,["F#2"]=494,G2=622})
        local block = sine(f*speed*(1+0.8*decay(0.009)))
        sound = block + noise()*decay(0.005)
        gate = oneshot(0.25)
    end
    local side = by_key({C2=0,["C#2"]=-0.2,D2=0.5,Eb2=0.2,
                         E2=-0.7,F2=-0.4,["F#2"]=0.4,G2=0.7})
    return pan(sound * gate * decay(0.07), side * spread)
end

-- @example
local tune = knob("Tune", 1, 0.5, 2)
local width = knob("Width", 0.75, 0, 1)
local kit = instrument("Pocket kit", pocketKit(tune, width))
for i, pad in ipairs({1,0,3,5, 2,0,3,0, 1,4,3,6, 2,0,8,7}) do
    if pad > 0 then
        local at = (i-1) * beats/16
        play(kit, at, 35+pad, beats/32, {gain=pad<3 and 0.48 or 0.3})
    end
end
room(0.62, 0.14))lua"},
    {"Pollen", "Scatter stereo grains along a path through a recording",
     R"lua(-- A cloud of grains. With Material, the cloud drifts through
-- a recording. Each grain gets a start time of its own.
local function pollen()
    local x = offset + travel(pitch/hz("C4"))
    local signal
    if input_frames > 0 then
        signal = stereo(sample(x, 1), sample(x, 2))
        local _, peak = level(0, input_seconds)
        signal = signal / math.max(peak, 0.08)
    else
        signal = sine(stereo(pitch, pitch*1.008))
            + 0.35 * sin(tau*3*(travel(pitch) + pitch*offset))
    end
    return signal * sin(pi*t/0.16)^2 * oneshot(0.16)
end

-- @example
local spread = control("Scatter", 0.05, 0, 0.25)
local count = math.floor(control("Density", 68, 12, 160))
local grain = instrument("Pollen", pollen())
local keys = {48, 55, 60, 62, 67, 72}
local size = input_frames > 0 and math.max(0, input_seconds-0.24) or 1
for i = 0, count-1 do
    local u = i/count
    local start = math.max(0, math.min(1, u + rand(-spread, spread)))
    local key = keys[1 + math.floor(rand(#keys))]
    play(grain, u*beats, key, math.min(0.04, beats/count),
        {offset=start*size, gain=0.118, pan=rand(-0.9,0.9)})
end
room(1.8, 0.22))lua"},
    {"Lintel", "Let a recording play strings tuned to the song's chords",
     R"lua(-- Open strings. Put a clap or drum loop in Material.
-- Turn Touch down to hear just the recording playing the chord.
local function wire()
    local ring = knob("Ring", 1.8, 0.08, 7)
    local touch = knob("Touch", 0.54, 0, 1)
    local air = knob("Air", 0.5, 0, 1)
    local x
    if input_frames > 0 then
        local rms, peak = level(0, input_seconds)
        -- A sung note can drive a string much harder than a clap.
        x = highpass(sample(offset + t), 85) * 96 / math.max(0.1, peak, 24*rms)
    else
        -- Give the empty instrument three diminishing taps.
        local taps = decay(0.012)
        for i, at in ipairs({0.31, 0.47}) do
            taps = taps + (0.95/i) * exp(-145*abs(t-at))
        end
        x = noise() * taps * 86 * math.sqrt(sample_rate/48000)
    end
    -- Short rings respond more strongly to a tap.
    x = x * air * (ring/1.8)^0.5
    local f = pitch * (1 + 0.009 * decay(0.07))
    local hit = velocity * touch
    local a = resonate(x, f, ring, hit)
    local b = resonate(x, f*2.003, ring*0.6, hit)
    local c = resonate(x, f*3.014, ring*0.3, hit)
    return tanh(a + 0.46*b + 0.24*c) * adsr(0.001, 0, 1, 0.34)
end

-- @example
local harp = instrument("Lintel", wire())
for section = 0, 1 do
    local start = section * beats/2
    local keys = chord_at(start, 3)
        or chord(section == 0 and "Dm9" or "Bbmaj9", 3)
    local count = math.min(6, #keys)
    for i = 1, count do
        local step = section == 0 and i or count + 1 - i
        local shift = (step-1) * math.min(0.065, beats/32)
        local at = start + shift
        play(harp, at, keys[i], beats/2 - shift, {
            gain=0.8/count, velocity=0.78, pan=(i-(count+1)/2)*0.26,
            offset=input_frames > 0 and seconds(at) or 0 })
    end
end
room(1.9, 0.19))lua"},
    {"Mouth", "Bend a vowel with touch and time",
     R"lua(-- A voice from Glasshouse. Tap for "oh", lean in and hold for "ah-ee".
-- Try E4 first. A softer key stops part-way through the vowel.
local function mouth()
    local word = knob("Word", 0.46, 0.06, 1.5)
    local dip = knob("Scoop", 1.8, -3, 6)
    local size = knob("Size", 1, 0.7, 1.55)
    local air = knob("Breath", 0.1, 0, 0.4)

    local bend = 0.15 * sin(34*t) * min(1, t*4) - dip*velocity*decay(0.046)
    local f = pitch * 2^(bend / 12)
    local x = velocity * (1 - cos(math.pi * min(1, travel(1/word))))
    local function move(o, a, e)
        return (o + (a-o)*min(1,x) + (e-a)*max(0,x-1)) / size
    end
    local function band(c, width)
        return (f/max(f,c))^0.74 * formant(f, c, width)
    end
    local y = 0.42*sine(f) + band(move(450,730,360),220)
        + 0.57*band(move(950,1300,2110),240)
        + 0.29*band(move(2550,2640,2950),310)
    local hiss = bandpass(noise(), 3100, 1) * (1 + 4*decay(0.028))
    return (y + hiss*air)*attack(0.019)*adsr(0,0,1,0.095)
end

-- @example
local singer = instrument("Mouth", mouth(), {gain=0.17, dynamics="both"})
for _, n in ipairs({
    {0, "C#5", 0.68, 0.86}, {0.79, "E5", 0.34, 0.61},
    {1.52, "F#5", 1.14, 1}, {3.27, "C#5", 0.4, 0.57}
}) do
    local beat, key, length, touch = n[1], n[2], n[3], n[4]
    play(singer, beat*beats/4, key, length*beats/4, {gain=0.17*touch, velocity=touch})
end
echo(seconds(0.75), 0.4, 0.29)
room(2.55, 0.29))lua"},
    {"Pane", "A glass learns four words. Try them on the same key.",
     R"lua(-- A glass learns four words. Try each on the same key.
local throat = knob("Throat", .04, 0, 1)
local vowel = knob("Vowel", .08, 0, 1)
local fog = knob("Fog", .016, 0, .5)
local f = pitch * 2^((-1.8*decay(.046) + .13*attack(.2)*sine(5.2))*throat/12)
local glass = sine(f)*decay(.73) + .41*sine(f*2.72)*decay(.092)
            + .17*sine(f*4.13)*decay(.042)
local sung = .35*sine(f) + formant(f, max(f, 405+316*vowel), 216)
           + .47*formant(f, 940+435*vowel, 240)
local air = bandpass(noise(), 1860, .8)*fog*(.4 + decay(.086))
local sound = glass*(1-throat) + sung*throat*min(1,pitch/256)*attack(.043) + air
local pane = instrument("Pane", sound*adsr(.003,.1,.74,.29), {
    gain=.21, words={
        ping={}, oh={Throat=.92}, ah={Throat=.92,Vowel=.83},
        frost={Throat=.43,Fog=.12}
    }
})
-- @example
local tune
if bar(2) >= 3 then
    tune = phrase("1: mf C#4:e(ping) G#4:e(oh) A4:q(ah) p [E4 B4]:q(frost) r:*")
else
    tune = phrase("1: C#4:x(ping) r:*")
end
for _, n in ipairs(tune) do
    n.beat = n.beat*beats/4
    n.duration = n.duration*beats/4
end
play(pane, tune, {gain=.26})
room(1.9,.27))lua"},
    {"Countersteps", "Editable MIDI in two registers", R"lua(-- The preview plays a reference voice.
-- Write to a track with an instrument to hear your own.
local reach = control("Reach", 3, 1, 7)
local touch = control("Touch", 92, 32, 115)
local steps = { 1, 2, 3, 5, 4, 2, 1, 3 }

for i, degree in ipairs(steps) do
    local at = (i - 1) * beats / 8
    local key = scale_at(at, 4) or scale("D4", "dorian")
    local high = (degree + math.floor(reach) - 1) % #key + 1
    local accent = i % 2 == 1 and 10 or -12
    note(at, key[high], beats / 10, math.floor(touch + accent))
    if i == 1 or i == 4 or i == 7 then
        note(at, key[degree] - 12, beats / 5, 88)
    end
end)lua"},
};
}  // namespace

void registerExamples(cmd::Registry& registry) {
    Command<NoArgs, json::Value> examples("music.examples", Kind::Query, cmd::Exposure::McpTool);
    examples.summary = "Read playable Music Code examples for Lua synthesis, MIDI and automation.";
    examples.mcpHint =
        "Try music.check, music.preview or music.write with the source. Use music.instrument to "
        "turn a compatible named voice into a playable instrument.";
    examples.description =
        "Run an example's source with music.check, music.preview or music.write. Each fits "
        "the default four quarter beats. The examples use beats to follow a different length. "
        "For gestures, give env and use music.automate to draw the result.";
    examples.tags = {"music", "code"};
    examples.examples = {{"Read the starters", j("{}"), json::Value("<any>"), "empty"}};
    examples.run = [](const NoArgs&, Context&) -> Result<json::Value> {
        auto list = [](const auto& scores) {
            auto out = json::Value::array();
            for (const auto& x : scores)
                out.push_back(json::Value::object(
                    {{"name", x.name}, {"about", x.about}, {"source", x.source}}));
            return out;
        };
        return json::Value::object({{"examples", list(kExamples)}, {"gestures", list(kGestures)}});
    };
    registry.add(std::move(examples));
}

}  // namespace supple::engine::music_code

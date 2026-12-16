-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- Porcelain • a partner made from the player's MIDI and a recording of one cup.
-- What the pedal keeps, it sings. What the pedal lets go, it taps back.
-- Nothing below knows which pedalling it will meet.

-- ---------------------------------------------------------------- learn the cup
local taps_level = control("Taps", .72, 0, 1.2)
local song_level = control("Rim", .9, 0, 1.2)
local strikes = hits(.5, .12)
assert(#strikes >= 2, "Choose the cup recording with its opening strike and final taps")
local first, last_tap = strikes[1].seconds, strikes[#strikes].seconds
local note_found = pitches(first + .06, .5, 1)[1]
assert(note_found, "Choose a cup with a pitched ring")
local cup, cup_key = note_found.hz, note_found.midi

-- The rubbed rim is the longest stretch that stays loud after the ring has died.
local loud = 0
for i = 12, math.floor(input_seconds / .1) - 2 do loud = math.max(loud, (level(i * .1, .1))) end
local rim_a, rim_b, run = 0, 0, nil
for i = 12, math.floor(input_seconds / .1) - 2 do
    if (level(i * .1, .1)) > loud * .45 then
        run = run or i * .1
        if i * .1 - run > rim_b - rim_a then rim_a, rim_b = run, i * .1 end
    else run = nil end
end

-- ---------------------------------------------------------------- three voices
assert(rim_b - rim_a > 1, "The finger needs a second or more on the rim")
local read = travel(pitch / cup)
local GRAIN = .84
local rim = instrument("Rim", lowpass(sample(rim_a + offset + read), pitch * (1.2 + 5 * velocity))
                              * sin(pi * t / GRAIN) ^ 2 * oneshot(GRAIN))
local nail = instrument("Nail", sample(first - .004 + read) * decay(.5) * adsr(0, 0, 1, .12))
local saucer = instrument("Saucer", sample(last_tap - .004 + t) * adsr(0, 0, 1, .05))

-- Let the cup's own modes swell instead of dying away. Each
-- sustained note it has learned draws the modes towards a true harmonic series.
local modes = partials(first + .05, .5, 6)
local throats = {}
local function throat(learned)
    local stage = math.floor(learned * 4 + .5)
    if not throats[stage] then
        local sum, tame = 0, 1 - stage / 4
        for _, m in ipairs(modes) do
            local r = m.hz / cup
            if r > .9 and r < 10 then
                local whole = math.floor(r + .5)
                local open = attack(.12 + .22 * whole)
                sum = sum + sine(pitch * (whole + (r - whole) * tame)) * m.strength ^ .7 / whole ^ .5 * open
            end
        end
        throats[stage] = instrument("Throat " .. stage, sum * (1 + .12 * sine(4.6) * attack(1.2))
                                                        * adsr(.35, .1, .9, .8))
    end
    return throats[stage]
end

-- The same modes, struck and left alone, for the last word.
local function bell(learned)
    local sum = 0
    for _, m in ipairs(modes) do
        local r = m.hz / cup
        if r > .9 and r < 10 then
            local whole = math.floor(r + .5)
            sum = sum + sine(pitch * (r + (whole - r) * learned)) * m.strength * decay(1.45 / whole ^ .8)
        end
    end
    return instrument("Last word", sum * attack(.0015) * adsr(0, 0, 1, .4))
end

-- ---------------------------------------------------------------- listen
local notes = part()
assert(#notes > 0, "Choose the piano performance as the MIDI part")
-- A string dies by itself, high ones first, however long the pedal stays down.
for _, n in ipairs(notes) do
    n.ring = math.max(n.duration, math.min(n.ring, 6, 7 * 2 ^ ((52 - n.key) / 24)))
end
local function finger(n) return n.beat + n.duration end
local function damper(n) return n.beat + n.ring end
local function seat(key) while key < 57 do key = key + 12 end while key > 86 do key = key - 12 end return key end

-- A phrase ends when every finger has been off the keys for a while.
local phrases = {}
for _, n in ipairs(notes) do
    local p = phrases[#phrases]
    if not p or n.beat - p.off > .9 then
        p = { off = 0, rung = 0, tune = {}, all = {}, force = 0 }
        phrases[#phrases + 1] = p
    end
    n.phrase = #phrases
    p.all[#p.all + 1] = n
    p.off, p.rung = math.max(p.off, finger(n)), math.max(p.rung, damper(n))
    -- A rolled chord is one event and its highest key is the tune.
    local top = p.tune[#p.tune]
    if top and n.beat - top.beat < .23 and (n.key < 60 or top.key < 60) then
        if n.key > top.key then p.tune[#p.tune] = n end
    else p.tune[#p.tune + 1] = n end
end
for i, p in ipairs(phrases) do
    p.next = phrases[i + 1] and phrases[i + 1].all[1].beat or beats
    for _, n in ipairs(p.tune) do n.tune = true p.force = p.force + n.velocity / 127 / #p.tune end
end

-- Where will the harmony go? Nearest tone among the next few keys.
local function lead(key, beat)
    local best
    for _, n in ipairs(notes) do
        if n.beat > beat - .35 and n.beat < beat + .9 then
            for octave = -36, 36, 12 do
                local k = n.key + octave
                if math.abs(k - key) < math.abs((best or 999) - key) then best = k end
            end
        end
    end
    return best and math.abs(best - key) <= 4 and best or key
end

-- ---------------------------------------------------------------- sing and tap
-- A sung note is a string of overlapping grains. Each reads on from where the
-- last one was, so the finger keeps circling. After `lift` the note leans into
-- `goal` and thins out, so a pedal release is heard as a change of mind.
local span = rim_b - rim_a
local function sing(key, from, lift, goal, gain, bright, pan, tail)
    tail = tail or .75
    local hop, stop = beat_at(GRAIN / 4), math.min(lift + tail, beats - beat_at(GRAIN) - .01)
    local at, tape = math.max(0, from), rand(0, .5 * span)
    while at < stop do
        local swell = math.min(1, (at - from) / math.max(.6, .55 * (lift - from)))
        local fall = at > lift and 1 - (at - lift) / tail or 1
        local lean = at > lift and (1 - fall) ^ .7 or 0
        local k = key + (goal - key) * lean
        local ratio = 2 ^ ((k - cup_key) / 12)
        if tape + GRAIN * ratio > span then tape = 0 end
        play(rim, at, k, .1, { gain = song_level * gain * (.12 + .88 * swell) * fall ^ 1.4, velocity = bright * (.35 + .65 * swell),
                               offset = tape, pan = pan })
        tape = tape + GRAIN / 4 * ratio
        at = at + hop
    end
end
local function tap(key, at, force, pan, ring)
    local dur = math.min(ring or 1.1, beats - at - .16)
    if dur > .05 then play(nail, at, key, dur, { gain = .62 * force * taps_level, pan = pan }) end
end

local learned, kept_notes, taps, report_lines = 0, 0, 0, {}

-- One breath per sung note. If the pedal never lifts there are too many singers
-- for one render, so they all breathe a little sooner.
local breath = 3.2
repeat
    local total = 0
    for _, n in ipairs(notes) do
        local kept = n.ring - n.duration
        if kept > .35 then total = total + math.min(kept, breath) + .75 end
    end
    if total > 95 then breath = breath * .95 end
until total <= 95 or breath < .5

-- Inside a phrase.
for i, n in ipairs(notes) do
    local kept = math.min(n.ring - n.duration, breath)
    local force = n.velocity / 127
    local side = (i % 2 == 0) and .45 or -.45
    if kept > .35 then
        -- The finger has gone, the string has not. Grow out from under it.
        local key, weight = seat(n.key), n.tune and 1 or .42
        local lift = finger(n) + kept
        kept_notes, learned = kept_notes + 1, math.min(1, learned + kept / 48)
        sing(key, finger(n) - .2, lift, lead(key, lift), .165 * weight * force ^ .6, .3 + .7 * force, side * .8)
        if n.tune and kept > 1 then
            play(throat(learned), math.max(0, finger(n) - .1), key, kept, { gain = .07 * force ^ .6, pan = -side * .6 })
        end
    elseif n.tune and n.phrase > 1 and n.phrase < #phrases then
        -- Tap a nail on the cup at the moment the finger leaves.
        taps = taps + 1
        tap(seat(n.key) + 12, finger(n) + .04, .30 * force * (.4 + n.release_velocity / 127), side, .7)
    end
end

-- In the pauses.
for i, p in ipairs(phrases) do
    local ending = i == #phrases
    local ring_until = math.min(p.rung, p.next)
    -- The last silence has no next note, so it is judged as an ordinary long one.
    local pause = math.min(p.next - p.off, 3)
    local tune = p.tune
    if ring_until - p.off > math.max(.25, .4 * pause) then
        -- The pedal holds the door open. Sing the tune back to front, slowly, above it.
        local from, size = p.off + .25, ring_until - p.off - .25
        local count = math.max(2, math.min(4, math.floor(size / .62)))
        local step = size / count
        for j = 1, count do
            local key = seat(tune[math.max(1, #tune - j)].key + 12)
            local after = j < count and key or lead(key, p.next)
            local at = from + (j - 1) * step
            sing(key, at, at + step * .95, after, .17 * p.force ^ .6, .55 + .3 * p.force, (j % 2 - .5) * .7, .55)
        end
        report_lines[i] = { phrase = i, answer = "sings", notes = count, from = from, to = ring_until }
    else
        -- The room is bare. Tap the tune's rhythm back, upside down, and hurry to fit.
        local from = p.rung + .42
        local count, room_left = math.min(5, #tune), p.next - from - (ending and 4.9 or .35)
        local head, length, fit
        repeat
            head = tune[#tune - count + 1]
            length = tune[#tune].beat - head.beat
            fit = length == 0 and 1 or math.max(.2, math.min(.85, room_left / length))
            count = count - 1
        until fit > .5 or count < 3       -- give a short silence fewer notes
        count = count + 1
        local last
        local pivot = tune[#tune].key
        for j = 1, count do
            local n = tune[#tune - count + j]
            local want, key = 2 * pivot - n.key, nil
            for _, m in ipairs(p.all) do          -- stay among the pitches just played
                for octave = m.beat > p.off - 4.5 and -24 or 99, 36, 12 do
                    local k = m.key + octave
                    if k ~= last and (not key or math.abs(k - want) < math.abs(key - want)) then key = k end
                end
            end
            -- The last tap hands over the note the player is about to want.
            if j == count and not ending then key = phrases[i + 1].all[1].key end
            key = key or n.key
            last, taps = key, taps + 1
            tap(seat(key + 12), from + (n.beat - head.beat) * fit, .12 + .85 * n.velocity / 127, (j % 2 - .5) * .9)
        end
        report_lines[i] = { phrase = i, answer = "taps", notes = count, from = from, to = from + length * fit }
    end
    if ending then
        -- Whatever happened, the last word is the player's first note over their last bass.
        local home = p.all[1].key
        for _, n in ipairs(p.all) do if n.beat > p.off - 2.2 then home = math.min(home, n.key) end end
        local at = math.max(report_lines[i].to + .5, p.rung + .12)
        -- Leave the last word to the player if they filled the final rest.
        if at + 1.2 < beats then
            local voice = bell(learned)
            play(voice, at, seat(home + 24), beats - at - .9, { gain = .075, pan = .25 })
            play(voice, at + .11, seat(notes[1].key + 12), beats - at - 1.01, { gain = .085, pan = -.2 })
        end
    end
end

-- When the damper lands, the cup touches its saucer.
for _, press in ipairs(part_pedals()) do
    local lift = press.beat + press.duration
    if press.lifted and lift < beats - .5 then
        local weight = .05 + .02 * math.min(3, press.duration)
        emit(saucer, lift, .4, { gain = weight * taps_level, pan = .1 })
    end
end

report("Cup", { hz = cup, rim_from = rim_a, rim_to = rim_b, strikes = #strikes })
report("Answers", report_lines)
report("Balance", { kept = kept_notes, taps = taps, learned = learned })
room(2.8, .30)

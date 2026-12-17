-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- AFTERIMAGE   4/4, quarter = 96, 96 beats (24 bars, exactly 60 s).
-- Written for a 44.1 or 48 kHz project. Everything is computed here from
-- numbers and a few signals: no recording, no sample, no external file.
--
-- One five-note figure (D F E A C) is struck on a glass voice, captured with
-- buffer.render and then only ever handled as data. Each section looks at it
-- from a different side:
--
--   A  bars 1-4    Strike     the figure, slowly; each note's reversed
--                             ring swells into the next statement
--   B  bars 5-10   Lattice    halved in length, inverted, in canon an
--                             octave down on the other side, with ticks
--   C  bars 11-16  Smear      the struck spectrum frozen, inverted and
--                             stretched four times, through a filter that
--                             opens; the harmony drops a semitone to E-flat
--   D  bars 17-22  Return     the figure high and quick against its own
--                             retrograde low and slow
--   Coda bars 23-24           the figure at half speed; each note is now
--                             preceded by its afterimage
--
-- Every placed sound goes into a left and a right list for buffer.mix, so
-- pan is a pair of gains (and sometimes a few milliseconds of delay).

assert(sample_rate <= 48000, "Afterimage is written for a 44.1 or 48 kHz project")

local W = sample_rate
local function frame(beat) return math.floor(seconds(beat) * W + 0.5) end
local function clamp(x, lo, hi) return math.max(lo, math.min(hi, x)) end

-- Smear: a saturating two-pole state-variable lowpass (with a little of
-- its band output). Used twice: inside the bass voice as a signal, and
-- over the frozen pad as data, with a cutoff that is itself a buffer.
local smear = component [[
struct Smear : Processor {
    double s1 = 0;
    double s2 = 0;
    double process(double in, double hz, double res, double drive) {
        const double g = tan(pi * clamp(hz, 20, 0.45 * rate) / rate);
        const double k = 2 - 2 * clamp(res, 0, 0.95);
        const double a1 = 1 / (1 + g * (g + k));
        const double d = clamp(drive, 0.1, 8);
        const double x = tanh(d * in) / d;
        const double v1 = a1 * s1 + g * a1 * (x - s2);
        const double v2 = s2 + g * v1;
        s1 = 2 * v1 - s1;
        s2 = 2 * v2 - s2;
        return v2 + 0.35 * k * v1;
    }
};]]

-- ---------------------------------------------------------------------------
-- Voices. None of them is ever scheduled: each is rendered once per key.

-- Glass: four struck modes (1, 2.756, 5.404, 8.933) and a short click.
-- Each key is rendered on its own, so its ring time (seconds to fall
-- 60 dB) and touch (brightness) are plain numbers here, which keeps the
-- voice small. resonate fades any mode that nears Nyquist.
local function glassVoice(ring, touch)
    return resonate(0, pitch, ring, 1)
        + resonate(0, pitch * 2.756, ring * 0.32, 0.42 * touch)
        + resonate(0, pitch * 5.404, ring * 0.12, 0.22 * touch)
        + resonate(0, pitch * 8.933, ring * 0.05, 0.10 * touch * touch)
        + bandpass(noise(), min(12000, pitch * 6), 1.2) * decay(0.0025) * (0.5 * touch)
end

-- Bass: saw and sub-octave square through Smear, cutoff falling after the
-- pluck. Drone: two detuned saws through Smear, slowly opening.
local bassVoice = smear(saw(pitch) + 0.6 * square(pitch * 0.5),
    60 + pitch * (1.5 + 9 * decay(0.12)), 0.55, 1.8) * attack(0.006) * decay(1.1)
local droneVoice = smear(saw(pitch) + saw(pitch * 1.004),
    pitch * (1.5 + 2.5 * attack(3)), 0.35, 1.2) * attack(1.2)

-- Ticks: a bright noise tick and a low wooden knock.
local tickVoice = highpass(bandpass(noise(), 7000, 2.5), 2500) * decay(0.012)
local knockVoice = bandpass(noise(), 900, 6) * decay(0.03) + resonate(0, 180, 0.08, 0.5)

-- ---------------------------------------------------------------------------
-- Captures

-- Fade a buffer in and out over the given seconds (each at least 1 frame),
-- at the buffer's own rate.
local function fade(b, inS, outS)
    local n, r = #b, b:rate()
    local a = clamp(math.floor(inS * r), 1, n // 3)
    local z = clamp(math.floor(outS * r), 1, n // 3)
    return b * buffer.concat(buffer.linspace(0, 1, a), buffer.ones(n - a - z),
        buffer.linspace(1, 0, z)):with_rate(r)
end

local function hzOf(key) return 440 * 2 ^ ((key - 69) / 12) end

-- One capture per key (and a softer, darker one for the coda), kept for
-- reuse. The audible ring is about 0.7 of the 60 dB time.
local glassCache = {}
local function glass(key, soft)
    local id = key * 2 + (soft and 1 or 0)
    if not glassCache[id] then
        local ringS = 1.7 * clamp((hzOf(key) / 440) ^ -0.4, 0.45, 1.4)
        local len = ringS * 0.7 + 0.1
        local b = buffer.render(glassVoice(ringS, soft and 0.7 or 0.95), len, {key = key})
        glassCache[id] = fade(b, 0, 0.25):normalize()
    end
    return glassCache[id]
end
-- The afterimage: a note's ring played backwards, so it swells into an onset.
local function reversed(key, soft) return glass(key, soft):reverse() end

local function capture(voice, len, key, outS)
    return fade(buffer.render(voice, len, {key = key}), 0.002, outS):normalize()
end
local bassCache = {}
local function bass(key)
    if not bassCache[key] then bassCache[key] = capture(bassVoice, 2.4, key, 0.4) end
    return bassCache[key]
end
local tick = capture(tickVoice, 0.1, 69, 0.03)
local knock = capture(knockVoice, 0.25, 69, 0.08)

-- Halo: the first 0.3 s of a strike convolved with 0.9 s of darkened,
-- falling noise. A smeared, shimmering copy of the same note.
local irSpan = buffer.time(0.9)
local ir = buffer.filter({0.3}, {1, -0.7}, buffer.normal(#irSpan, 11))
    * (irSpan * (-6.9 / 0.9)):exp()
local haloCache = {}
local function halo(key)
    if not haloCache[key] then
        local head = fade(glass(key):sub(1, math.floor(0.3 * W)), 0, 0.05)
        haloCache[key] = buffer.convolve(head, ir):normalize()
    end
    return haloCache[key]
end

-- ---------------------------------------------------------------------------
-- The figure and its transformations. Each entry is {beat, semitones from D5}.

local FIGURE = {{0, 0}, {0.5, 3}, {0.75, 2}, {1.5, -5}, {2.5, -2}}
local SPAN = 2.5

-- Returns {beat, key} entries: transposed (T), inverted, retrograde,
-- and scaled in time (x), starting at beat `at`.
local function shape(at, T, opts)
    opts = opts or {}
    local x = opts.x or 1
    local out = {}
    for i = 1, #FIGURE do
        local j = opts.retro and (#FIGURE + 1 - i) or i
        local b = opts.retro and (SPAN - FIGURE[j][1]) or FIGURE[j][1]
        local iv = opts.invert and -FIGURE[j][2] or FIGURE[j][2]
        if not opts.take or i <= opts.take then
            out[#out + 1] = {at + b * x, 74 + T + iv}
        end
    end
    return out
end

-- ---------------------------------------------------------------------------
-- Placement. A section is one stereo pair of buffers, mixed in one pass
-- per side and played by one event.

local L, R, base = {}, {}, 0
local strikes = 0

local function put(b, beat, gain, pan, delay)
    local at = frame(beat) - base
    local a = (clamp(pan, -1, 1) + 1) * math.pi / 4
    L[#L + 1] = {b, at, gain * math.cos(a)}
    R[#R + 1] = {b, at + math.floor((delay or 0) * W), gain * math.sin(a)}
end
local function strike(b, beat, gain, pan, delay)
    put(b, beat, gain, pan, delay)
    strikes = strikes + 1
end
-- A reversed ring that ends exactly on `beat`.
local function swell(b, beat, gain, pan)
    local at = frame(beat) - base - #b
    local a = (clamp(pan, -1, 1) + 1) * math.pi / 4
    L[#L + 1] = {b, at, gain * math.cos(a)}
    R[#R + 1] = {b, at, gain * math.sin(a)}
end
local function figure(notes, gain, pan, opts)
    opts = opts or {}
    for i, n in ipairs(notes) do
        local p = type(pan) == "function" and pan(n[1], i) or pan
        strike(glass(n[2] + (opts.octave or 0), opts.soft), n[1], gain, p)
    end
end

local sections = {}
-- `level` is the section's peak in the mix (before the room), so the
-- dynamic shape of the piece is written here rather than left to chance.
local function section(name, first, last, level, build)
    L, R, base = {}, {}, frame(first)
    local extra = build() or {}
    local n = frame(last) - base
    local left, right = buffer.mix(n, L), buffer.mix(n, R)
    L, R = {}, {}
    sections[#sections + 1] = {name = name, first = first, left = left, right = right,
                               level = level, send = extra.send or 0.3}
    for _, layer in ipairs(extra.layers or {}) do
        sections[#sections + 1] = layer
    end
end

local BASS = {D2 = 38, Eb2 = 39, F2 = 41, G1 = 31, A1 = 33, Bb1 = 34}

-- ---------------------------------------------------------------------------
-- A  Strike (bars 1-4): the figure, close to the centre.

section("Strike", 0, 20, 0.5, function()
    local narrow = function(_, i) return ({-0.15, 0.1, 0.2, -0.25, 0.05})[i] end
    strike(bass(BASS.D2), 0, 0.35, -0.05)
    figure(shape(0, 0), 0.5, narrow)

    -- Bar 2: again, with its afterimages swelling in from the first bar,
    -- and an octave echo 3/4 beat later on the other side.
    for _, n in ipairs(shape(4, 0)) do swell(reversed(n[2]), n[1], 0.16, 0.5) end
    figure(shape(4, 0), 0.48, narrow)
    figure(shape(4.75, 0), 0.13, 0.55, {octave = 12})

    -- Bar 3: the figure a fourth up (G B-flat A D F) over B-flat: the same
    -- shape now reads as a major chord with its sixth and seventh.
    strike(bass(BASS.Bb1), 8, 0.35, 0)
    figure(shape(8, 5), 0.45, function(_, i) return 0.3 - 0.15 * i end)

    -- Bar 4: three notes over A, then one long reversed ring into bar 5.
    strike(bass(BASS.A1), 12, 0.32, 0)
    figure(shape(12, 7, {take = 3}), 0.42, -0.2)
    swell(reversed(86), 16, 0.3, 0.35)
end)

-- ---------------------------------------------------------------------------
-- B  Lattice (bars 5-10): halved, inverted, in canon; ticks join.

local LATTICE = {0, 7, 5, 0, 3, 7}
local LATTICE_BASS = {BASS.D2, BASS.A1, BASS.G1, BASS.D2, BASS.F2, BASS.A1}

section("Lattice", 16, 43, 0.72, function()
    for k = 1, 6 do
        local bar = 16 + 4 * (k - 1)
        local T = LATTICE[k]
        strike(bass(LATTICE_BASS[k]), bar, 0.34, -0.1)
        strike(bass(LATTICE_BASS[k]), bar + 2.5, 0.22, 0.1)

        local main
        if k == 1 then
            main = shape(bar, T)
        else
            -- Twice per bar at half length: as written, then upside down.
            main = shape(bar, T, {x = 0.5})
            for _, n in ipairs(shape(bar + 2, T, {x = 0.5, invert = true})) do main[#main + 1] = n end
        end
        figure(main, 0.34, 0.45)

        -- From bar 7 the canon: 3/4 beat later, an octave down, on the left.
        if k >= 3 then
            local canon = {}
            for _, n in ipairs(main) do canon[#canon + 1] = {n[1] + 0.75, n[2] - 12} end
            figure(canon, 0.3, -0.55)
        end

        -- From bar 8 the ticks: eighths, wide, accented on the figure's rhythm.
        if k >= 4 then
            for e = 0, 7 do
                local beat = bar + e * 0.5
                strike(tick, beat, (e % 2 == 0) and 0.2 or 0.12, (e % 2 == 0) and 0.7 or -0.7)
            end
            for _, n in ipairs(FIGURE) do
                strike(knock, bar + n[1], 0.2, 0.15 * math.sin(n[1] * 3))
            end
        end
    end
    -- The lattice dissolves: the opening D5 halo, reversed, into bar 11.
    swell(halo(74):reverse(), 40, 0.3, 0)
end)

-- ---------------------------------------------------------------------------
-- C  Smear (bars 11-16): the struck spectrum frozen and spectrally
-- transposed, inverted and four times slower, under a filter that opens.

-- The spectrum of one D5 strike over its first 30 ms, partials sharpened.
local srcSize = 2048
local src = buffer.stft(glass(74):sub(1, 4 * srcSize), srcSize, srcSize // 4)
local srcFreq = buffer.rfftfreq(srcSize, W)
local srcMag = (src[2]:abs() + src[3]:abs() + src[4]:abs()) ^ 1.5
srcMag = srcMag / srcMag:max()
src = nil

-- The pad runs at half the project rate (its partials and its filter stay
-- below 11 kHz), which halves the spectral and filter work. It is its own
-- pair of buffers, played beside the section's strikes.
local PR = W / 2
local padSize, padHop = 2048, 1024
local padFreq = buffer.rfftfreq(padSize, PR)
local padBins = #padFreq
local function spectrumAt(key)
    -- Spectral transposition: read the D5 spectrum at f / ratio.
    local ratio = hzOf(key) / hzOf(74)
    local m = buffer.interp(padFreq / ratio, srcFreq, srcMag)
    -- A gentle tilt so the upper partials glint without hardening.
    return (m / (1 + padFreq / 3000)):with_rate(PR)
end

-- Inversion x4 on D5, then on F5 (over E-flat: the harmony slips down).
local PAD = {}
for _, n in ipairs(shape(40, 0, {invert = true, x = 4})) do PAD[#PAD + 1] = n end
for _, n in ipairs(shape(52, 3, {invert = true, x = 4})) do PAD[#PAD + 1] = n end
for i, n in ipairs(PAD) do
    local nextBeat = PAD[i + 1] and PAD[i + 1][1] or 64
    n.on, n.off = seconds(n[1]) - seconds(40), seconds(nextBeat + 1) - seconds(40)
    n.mag = spectrumAt(n[2])
end

local padStart, padSeconds = 40, seconds(64) - seconds(40) + 2.5
local padFrames = math.ceil(padSeconds * PR / padHop) + 1
local function envelope(n, s)
    if s < n.on then return 0 end
    local rise = math.min(1, (s - n.on) / 1.2)
    local fall = s > n.off and math.max(0, 1 - (s - n.off) / 2.2) or 1
    return rise * fall
end

-- Magnitudes per frame, shared by both sides.
local silent = PAD[1].mag * 0
local mags = {}
for k = 1, padFrames do
    local s = (k - 1) * padHop / PR
    local m = silent
    for _, n in ipairs(PAD) do
        local a = envelope(n, s)
        if a > 0 then m = m + n.mag * a end
    end
    mags[k] = m
end

-- Phases: each bin starts at a random phase and advances by pi per hop
-- (a steady partial at 50% overlap), plus a random walk that grows across
-- the section, so each partial wanders a little more and the image blurs.
-- Each side walks on its own, which is what makes the pad wide.
local binPhase = buffer.arange(padBins):with_rate(PR) * math.pi
local function padSide(seedBase)
    local frames = {}
    local phase = buffer.noise(padBins, seedBase):with_rate(PR) * math.pi
    for k = 1, padFrames do
        local blur = 0.15 + 1.0 * (k / padFrames) ^ 1.5
        phase = phase + binPhase + buffer.noise(padBins, seedBase + k):with_rate(PR) * blur
        frames[k] = buffer.polar(mags[k], phase)
    end
    return buffer.istft(frames, padHop)
end

-- The cutoff for Smear, in Hz per pad frame time: dark, opening to the
-- second statement, closing for the slip to E-flat, then opening fully.
local padLeft = padSide(1000)
-- Bring both sides into Smear's drive range by the same factor.
local drive = 0.8 / padLeft:peak()
local padTime = buffer.arange(#padLeft):with_rate(PR) / PR
local cut = buffer.interp(padTime,
    buffer.array({0, seconds(51) - seconds(40), seconds(53) - seconds(40), seconds(63) - seconds(40), padSeconds}),
    buffer.array({math.log(320), math.log(4200), math.log(700), math.log(8500), math.log(5000)})):exp()
local function finishPad(side)
    local filtered = smear(side * drive, cut, 0.45, 1.6)
    return fade(filtered, 0.05, 1.5)
end
padLeft = finishPad(padLeft)
local padRight = finishPad(padSide(5000))
local padPeak = math.max(padLeft:peak(), padRight:peak())
padLeft, padRight = padLeft / padPeak, padRight / padPeak
mags = nil

section("Smear", 40, 67, 0.36, function()
    strike(halo(74), 40, 0.42, -0.2, 0.011)
    strike(halo(77), 52, 0.42, 0.2, 0.011)
    -- Drones: D, then E-flat under the second statement.
    strike(capture(droneVoice, 8.2, BASS.D2, 1.6), 40, 0.22, 0)
    strike(capture(droneVoice, 8.8, BASS.Eb2, 2.2), 52, 0.22, 0)
    -- Glints: each pad note struck softly two octaves up, far left or right.
    for i, n in ipairs(PAD) do
        strike(glass(n[2] + 12), n[1] + 0.25, 0.16, (i % 2 == 1) and -0.8 or 0.8)
        strike(glass(n[2] + 12), n[1] + 1.25, 0.06, (i % 2 == 1) and 0.6 or -0.6, 0.017)
    end
    return {send = 0.45, layers = {
        {name = "Smear pad", first = padStart, left = padLeft, right = padRight, level = 0.42, send = 0.6},
    }}
end)

-- ---------------------------------------------------------------------------
-- D  Return (bars 17-22): high and quick against low and slow.

local RETURN_T = {0, 0, 5, 7, 0, 0}
local RETURN_BASS = {BASS.D2, BASS.Bb1, BASS.G1, BASS.A1, BASS.D2, BASS.D2}
-- The high voice's second half-bar: retrograde or inversion, chosen so no
-- B natural sounds over the B-flat bass of bar 18.
local RETURN_SECOND = {{retro = true}, {retro = true}, {invert = true}, {retro = true}, {invert = true}}
-- The low voice every two bars. Bars 19-20 use the retrograde inversion,
-- whose notes (A C F, then E G) fit both G and A.
local RETURN_LOW = {[1] = {retro = true}, [3] = {retro = true, invert = true}, [5] = {retro = true}}

section("Return", 64, 90, 0.78, function()
    local orbit = function(beat) return 0.7 * math.sin(2 * math.pi * (beat - 64) / 8) end
    for k = 1, 6 do
        local bar = 64 + 4 * (k - 1)
        local T = RETURN_T[k]
        local loud = (k == 4) and 1.25 or 1
        strike(bass(RETURN_BASS[k]), bar, 0.36 * loud, -0.05)
        if k < 6 then strike(bass(RETURN_BASS[k]), bar + 2.5, 0.22, 0.05) end

        -- High voice: halved, an octave up; second half retrograde or inverted.
        local high = shape(bar, T + 12, {x = 0.5})
        if k < 6 then
            local mode = RETURN_SECOND[k]
            local second = shape(bar + 2, T + 12, {x = 0.5, retro = mode.retro, invert = mode.invert})
            for _, n in ipairs(second) do high[#high + 1] = n end
        end
        figure(high, 0.26 * loud, orbit)

        -- Low voice: the retrograde, doubled in length, every two bars.
        local low = RETURN_LOW[k]
        if low then
            figure(shape(bar, T - 12, {retro = low.retro, invert = low.invert, x = 2}), 0.36, -0.15)
        end

        if k <= 5 then
            for e = 0, 7 do
                strike(tick, bar + e * 0.5, (e % 2 == 0) and 0.18 or 0.11, (e % 2 == 0) and -0.75 or 0.75)
            end
        end
        if k == 3 or k == 4 then
            for _, n in ipairs(FIGURE) do strike(knock, bar + n[1], 0.24, 0) end
        end
    end
    -- Climax at bar 20 (A), a long afterimage into the return of D at bar 21.
    strike(halo(81), 76, 0.4, 0.3, 0.013)
    swell(halo(74):reverse(), 80, 0.32, -0.3)
    strike(halo(74), 80, 0.36, -0.1, 0.011)
end)

-- ---------------------------------------------------------------------------
-- Coda (bars 23-24): half speed; the afterimage now comes first.

-- Only the coda's own captures are needed from here on.
glassCache = {}

-- The buffer starts two beats early so the first reversed ring is whole.
section("Afterimage", 86, 96, 0.4, function()
    strike(bass(BASS.D2), 88, 0.24, 0)
    for _, n in ipairs(shape(88, 0, {x = 2})) do
        swell(reversed(n[2], true), n[1], 0.14, -0.35)
        strike(glass(n[2], true), n[1], 0.36, 0.1)
    end
    swell(halo(74):reverse(), 94, 0.2, 0.3)
    strike(halo(74), 94, 0.3, 0, 0.009)
end)

-- ---------------------------------------------------------------------------
-- Play each section at its written level. Peaks: 0.5, 0.72, 0.36 + 0.42
-- (the strikes and the pad of C rarely peak together), 0.78, 0.4. Only
-- the short tails where sections overlap can add, so the dry mix stays
-- under about -2 dBFS; the room adds a little on top.

local levels = {}
for _, s in ipairs(sections) do
    local gain = math.min(4, s.level / math.max(s.left:peak(), s.right:peak()))
    levels[#levels + 1] = string.format("%s %.3f", s.name, gain)
    if s.first < beats then
        local length = beat_at(s.left:seconds(), s.first) - s.first
        emit(stereo(s.left:play(t), s.right:play(t)), s.first, math.min(length, beats - s.first),
            {gain = gain, send = s.send})
    end
end

room(2.6, 0.2)
master(1)

report("Afterimage", {strikes = strikes, sections = #sections, gains = levels})

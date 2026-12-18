# Music buffers

Score code can compute with arrays of numbers, the way you would with
NumPy, and then play the result. Use buffers for things that are easier as
data than as a per-note signal graph: an impulse response, a recording run
through a room, a spectrum edited bin by bin, a wavetable from a formula, a
cloud of thousands of grains, a recording frozen in its spectrum.
See [Limits](#limits) for memory and work budgets and [Music code](music-code.md)
for the rest of the language.

Buffers are computed once, offline, when the score compiles. A voice that
plays one renders, previews, traces and auditions normally, but cannot be
installed as a live instrument yet (`music.buffer`). Other instruments in
the same score are unaffected.

## From NumPy

Buffers are one-dimensional, immutable and carry a sample rate. Indexing is
one-based, like every Lua list.

| NumPy | Score Lua |
| --- | --- |
| `np.zeros(n)`, `np.ones(n)`, `np.full(n, v)` | `buffer.zeros(n)`, `buffer.ones(n)`, `buffer.full(n, v)` |
| `np.array([1, 2, 3])` | `buffer.array({1, 2, 3})` |
| `np.arange(n) / sr` | `buffer.time(n / sample_rate)` or `buffer.arange(n) / sample_rate` |
| `np.linspace(a, b, n)`, `np.arange(a, b, s)` | `buffer.linspace(a, b, n)`, `buffer.arange(a, b, s)` |
| `rng.uniform(-1, 1, n)`, `rng.standard_normal(n)` | `buffer.noise(n, seed)`, `buffer.normal(n, seed)` |
| `np.hanning(n)` | `buffer.hann(n)` |
| `len(x)`, `x[0]`, `x[-1]` | `#x`, `x[1]`, `x[#x]` |
| `x[a:b]`, `x[-100:]` | `x:sub(a + 1, b)`, `x:sub(-100)` |
| `np.pad(x, (a, b))`, `np.tile(x, k)`, `np.concatenate([a, b])` | `x:pad(a, b)`, `x:tile(k)`, `buffer.concat(a, b)` |
| `out = np.zeros(n); out[at:at+len(y)] += g * y` (many times) | `buffer.mix(n, {{y, at, g}, ...})`, or `buffer.mix(n, count, fn)` one part at a time |
| `x[idx]` | `x:take(idx)` (one-based positions in a buffer) |
| `np.where(mask, a, b)` | `buffer.where(mask, a, b)` |
| `x[::-1]`, `np.cumsum(x)`, `np.diff(x)` | `x:reverse()`, `x:cumsum()`, `x:diff()` |
| `x * 2`, `1 - x`, `x ** 2`, `a / b` | the same operators |
| `np.exp(x)`, `np.abs(x)`, `np.clip(x, lo, hi)` | `x:exp()`, `x:abs()`, `x:clip(lo, hi)` |
| `np.minimum(a, b)`, `np.arctan2(y, x)` | `buffer.minimum(a, b)`, `buffer.atan2(y, x)` |
| `(x > t).astype(float)` | `x:gt(t)` (also `lt`, `ge`, `le`, `eq`, `ne`) |
| `x.sum()`, `x.mean()`, `x.std()`, `np.argmax(x)` | `x:sum()`, `x:mean()`, `x:std()`, `x:argmax()` (one-based) |
| `np.max(np.abs(x))`, `np.sqrt(np.mean(x**2))` | `x:peak()`, `x:rms()` |
| `x / np.max(np.abs(x))` | `x:normalize()` |
| `np.interp(x, xp, fp)` | `buffer.interp(x, xp, fp)` |
| `scipy.ndimage.map_coordinates(x, [pos * sr], order=3)` (zero outside) | `x:read(pos)` (positions in seconds, Catmull-Rom like `x:play`) |
| `np.fft.rfft(x)`, `np.fft.irfft(X, n)` | `buffer.rfft(x)`, `buffer.irfft(X, n)` |
| `np.fft.fft`, `np.fft.ifft`, `np.fft.rfftfreq(n, 1/sr)` | `buffer.fft`, `buffer.ifft`, `buffer.rfftfreq(n, sr)` |
| `X.real`, `X.imag`, `np.abs(X)`, `np.angle(X)`, `X.conj()` | `X:real()`, `X:imag()`, `X:abs()`, `X:angle()`, `X:conj()` |
| `m * np.exp(1j * p)` | `buffer.polar(m, p)` |
| `np.convolve(a, v, mode)` | `buffer.convolve(a, v, mode)` |
| `scipy.signal.lfilter(b, a, x)` | `buffer.filter(b, a, x)` (lists or buffers) |
| `scipy.signal.resample_poly` | `x:resample(rate)` |

Every method also works as a function: `buffer.sum(x)`.

Things that differ on purpose:

- **No in-place edits.** `x[i] = v` is an error. Build masks and multiply,
  pick with `buffer.where`, or slice and join. To add many sounds into one
  long buffer, give them all to `buffer.mix` at once. Building the same
  thing with `pad` and `+` touches the whole buffer for every sound and
  runs out of work budget.
- **Rates must agree.** Adding a buffer read from a 44.1 kHz recording to
  one built at the score rate fails. Use `x:resample(sample_rate)`, or
  `x:with_rate(r)` to relabel without changing values.
- **Only finite numbers.** `buffer.array({1, 0}):log()` fails and names
  index 2. Add a floor: `(x:abs() + 1e-9):db()`.
- **Data, not signals.** `sine(440) * b` fails. Turn a buffer into a signal
  with `b:play(position)`, then combine signals.
- `b:table()` returns a plain Lua list of up to 65 536 values. `b:info()`
  returns `length`, `rate`, `seconds`, `complex`, `peak` and `rms` for
  `report()`.

## Hearing a buffer

`b:play(position)` is a signal that reads `b` at `position` seconds, at
the buffer's own rate, with cubic interpolation, and is silent outside it.
`t` starts at zero on each note, so `b:play(t)` plays it from the start.
`b:play(t * 0.5)` plays at half speed, and `b:play(b:seconds() - t)` plays it backwards.
Use `stereo(l:play(t), r:play(t))` for two channels.

```lua
local span = buffer.time(0.3)
local hit = (span * (2 * pi * 220)):sin() * buffer.linspace(1, 0, #span)
emit(hit:play(t), 0, beat_at(hit:seconds()), 0.8)
```

`music.check` and `music.preview` answer with a `buffers` object whenever
the score uses buffers: `created`, `work` against `work_limit`,
`memory_limit`, `play_limit`, and `played`, one entry per played buffer with
its `line`, `frames`, `sample_rate`, `seconds`, `peak` and `rms`.
`offline_only` is `true` once anything is played. Scores without buffers
have no `buffers` field. Use `report()` with `b:info()` for buffers you
compute but do not play. A trace shows the stage as `buffer` with a
`position` input.

## Example: a room for a recording

Bind an audio item as the score's input. This builds an impulse response
from numbers and convolves the recording with it.

```lua
-- An impulse response made from numbers: the direct sound, two early
-- reflections and a noise tail falling 60 dB over 0.8 seconds.
local span = buffer.time(0.8)
local function spike(seconds, gain)
    local k = math.floor(seconds * sample_rate)
    return buffer.full(1, gain):pad(k, #span - k - 1)
end
local tail = buffer.normal(#span, 7) * (span * (-6.9 / 0.8)):exp() * 0.02
local ir = (spike(0, 1) + spike(0.013, 0.5) + spike(0.021, -0.35) + tail):normalize()
local dry = buffer.input(0):resample(sample_rate)
local wet = buffer.convolve(dry, ir)
local mix = dry:pad(0, #ir - 1) * 0.6 + wet * 0.4
report("ir", ir:info())
report("mix", mix:info())
emit(mix:play(t), 0, beat_at(mix:seconds()), 1)
```

Raise the `0.02` for a denser tail. Change the seed of `buffer.normal` for
another room with the same shape.

## Example: composable spectral editing

`buffer.stft` returns a Lua list of complex frames. Edit them with ordinary
functions, then `buffer.istft` puts the sound back together. Without edits
it reconstructs the input exactly.

```lua
-- Keep the low, strong partials of a recording and let the rest go.
local x = buffer.input(0)
local size, hop = 2048, 512
local freqs = buffer.rfftfreq(size, x:rate())
local function below(hz) return function(F) return F * freqs:lt(hz) end end
local function gate(level) return function(F) return F * F:abs():gt(level) end end
local function chain(...)
    local steps = {...}
    return function(F)
        for _, step in ipairs(steps) do F = step(F) end
        return F
    end
end
local edit = chain(below(1800), gate(0.5))
local frames = buffer.stft(x, size, hop)
for i, F in ipairs(frames) do frames[i] = edit(F) end
local y = buffer.istft(frames, hop, #x):resample(sample_rate)
report("edit", {frames = #frames, seconds = y:seconds(), peak = y:peak()})
emit(y:play(t), 0, beat_at(y:seconds()), 1)
```

A bin's magnitude is about `amplitude × size / 4` for a steady sine under
the Hann window, so `gate(0.5)` with `size = 2048` drops partials below
about 0.001. More edits follow the same shape: scale with `F * gain`,
tilt with `F * (1 - freqs / x:rate())`, or keep only the magnitudes with
`buffer.complex(F:abs())`. Masks and gains built from `freqs` share the
recording's rate, so they combine with its frames.

## Example: many notes in one buffer

`buffer.mix` places each buffer at a frame (0 is the start) with a gain and
adds them in one pass, cutting whatever falls past either end. It costs the
length plus the frames it writes. `buffer.filter` runs a recursive filter
over data, here a feedback comb: a plucked string from a burst of noise.

```lua
-- Two hundred plucks across a minute: mix[at:at + len(y)] += gain * y
local span = buffer.time(0.5)
local function pluck(hz)
    return (span * (2 * pi * hz)):sin() * (span * -8):exp()
end
local notes = {pluck(220), pluck(277.18), pluck(329.63)}
local places = {}
for i = 0, 199 do
    places[#places + 1] = {notes[i % 3 + 1], math.floor(i * 0.29 * sample_rate), 0.2}
end
local mix = buffer.mix(math.floor(60 * sample_rate), places)
-- A plucked string from a feedback comb: y[n] = x[n] + 0.995 y[n - d]
local d = math.floor(sample_rate / 110)
local comb = buffer.mix(d + 1, {{buffer.ones(1), 0}, {buffer.ones(1), d, -0.995}})
local pluck110 = buffer.filter({1}, comb, buffer.noise(d, 3):pad(0, sample_rate - d))
local piece = mix + buffer.mix(#mix, {{pluck110, 0, 0.3}, {pluck110, #mix - #pluck110, 0.3}})
report("piece", piece:info())
emit(piece:normalize(0.9):play(t), 0, beat_at(piece:seconds()), 1)
```

The filter's coefficients are `a = {1, 0, ..., 0, -0.995}`, built here with
`buffer.mix` too. A filter costs `2 × #x × max(#b, #a)` work units, so this
one-second comb with `#a = 437` uses about 42 million of the 600 million.
Keep the feedback below 1 in magnitude: an unstable filter fails with a
non-finite value and says so.

## Example: a grain cloud over a recording

`x:read(positions)` gives the values `x:play` would play at those
positions (seconds, Catmull-Rom between samples, silence outside), as a
buffer at the positions' rate. Reading `times * ratio + from` is a grain
at another speed: no resampling table, no search. `buffer.mix(n, count,
fn)` calls `fn(i)` for each part and adds what it returns (`b, at
[, gain]`, or `nil` to skip), so only one grain is alive at a time.

```lua
-- 900 grains in 12 seconds, drifting through the recording in a chord.
local x = buffer.input(0)
local sr = x:rate()
local times = buffer.time(0.09, sr)              -- 90 ms of read times
local window = buffer.hann(#times):with_rate(sr)
local n = math.floor(12 * sr)
local semis = {0, 7, 12, -12, 19}
local cloud = buffer.mix(n, 900, function(i)
    local from = (0.1 + 0.8 * i / 900) * x:seconds() + (rand() - 0.5) * 0.25
    local ratio = 2 ^ (semis[i % 5 + 1] / 12)
    local at = math.floor((i - 1) / 900 * (n - #times) + (rand() - 0.5) * 0.02 * sr)
    return x:read(times * ratio + from) * window, at, 0.12 + 0.08 * rand()
end)
report("cloud", cloud:info())
emit(cloud:play(t), 0, beat_at(cloud:seconds()), 1)
```

This costs about 46 million work units and a few MiB at 48 kHz. Reading
does not filter: a grain read at speed 3 folds anything above a sixth of
the rate back down. Low-pass the source first (`buffer.filter`) for clean
upward shifts. Positions outside the recording read silence, so a grain
that starts near either end fades in or out of nothing. Build the same
cloud as a list (`{{grain, at, gain}, ...}`) and every grain stays alive
until `mix` returns: 3600 grains of 90 ms pass 128 MiB.

## Example: a freeze that drifts

`buffer.istft(count, hop, fn [, length])` asks `fn(k)` for frame `k` when
it needs it and adds it at once. A long stretch then holds the result and
one frame, not a list of every frame. Here a read head moves through the
recording's spectrum along a curve (0 is the start, 1 the end): at its own
speed, then slowing to a standstill that holds one moment as a drone, then
drifting on. Magnitudes are interpolated between analysis frames, and each
bin's phase advances by its own step between them.

```lua
local x = buffer.input(0, 0, 4)                  -- at most four seconds
local size, hop = 2048, 512
local F = buffer.stft(x, size, hop)
local mags, steps = {}, {}
for j = 1, #F do mags[j] = F[j]:abs() end
for j = 1, #F - 1 do steps[j] = F[j + 1]:angle() - F[j]:angle() end
local frames = math.floor(12 * x:rate() / hop)   -- twelve seconds out
local knots = buffer.array({0, 0.15, 0.4, 0.75, 1})
local places = buffer.array({0, 0.3, 0.45, 0.45, 0.9})
local phase = F[1]:angle()
local y = buffer.istft(frames, hop, function(k)
    local p = 1 + buffer.interp((k - 1) / (frames - 1), knots, places) * (#F - 2)
    local j = math.floor(p)
    local f = p - j
    local frame = buffer.polar(mags[j] * (1 - f) + mags[j + 1] * f, phase)
    phase = phase + steps[j]
    return frame
end)
report("freeze", y:info())
emit(y:play(t), 0, beat_at(y:seconds()), 1)
```

The FFTs are almost all of the cost: about 150 thousand units per frame
at size 2048, so twelve seconds at 48 kHz take about 250 million and
twenty take 374 million. Past about 25 seconds use a Background check
(12 billion units) or a larger hop. Slice long recordings with
`buffer.input(0, start, seconds)` before `stft`. To wrap a phase into
−π..π, for example to compare it with a bin's expected advance, use
`d - tau * (d / tau):round()`.

## Limits

- Live buffers: 128 MiB, including values you no longer reference that
  have not been collected yet. A loop that replaces its buffer keeps
  working. A loop that keeps every result stops with `music.limit`.
- Work: 600 million units per compilation, roughly one per value touched,
  with FFTs at `6 n log2 n`. `buffer.mix` pays for its length and the
  frames it writes, so 200 half-second notes in a minute cost about 8
  million.
- One buffer: 16 777 216 values. FFT and convolution length: 4 194 304.
  STFT: 16 384 frames, even sizes 16 to 65 536, hop up to `size / 2`.
- Resample by 1/8 to 8 per call. Resampling works in 32-bit floats.
- Up to 64 distinct buffers played per score.
- `buffer.mix(n, count, fn)` and `buffer.istft(count, hop, fn)` call a Lua
  function per part or frame, which spends score instructions as well as
  buffer work: a few hundred thousand calls fit in the 2 million
  instructions. A streamed `istft` takes up to 1 048 576 frames.
- Played buffers stay offline. Rebuild a voice from signals and `sample()`
  when it must become a live instrument.

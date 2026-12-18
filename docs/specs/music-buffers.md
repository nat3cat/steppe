# Music buffers

[ADR-0150](../decisions/0150-music-buffers.md) sets the design. The
[guide](../../skill/guides/music-buffers.md) gives worked examples and a
NumPy map. This page is the contract for the `buffer` namespace of score
Lua ([music code](music-code.md)) and its C++ surface in `libs/music`.

## Values

A buffer is an immutable, one-dimensional array of finite doubles with a
sample rate in Hz. It is **real** or **complex** (bins). It holds at least
one value. Every operation returns a new buffer or a Lua number. Constructors
use the score's `sample_rate` unless stated otherwise.

Positions are one-based like Lua lists:

- `#b` is the number of values (bins for a complex buffer).
- `b[i]` reads a real value for a whole `i` in `1..#b` and returns `nil`
  outside, so `ipairs(b)` stops at the end. A fractional index, an index
  into complex bins and any assignment (`b[i] = v`) are errors.
- `b:sub(first [, last])` copies an inclusive range. Negative positions count
  from the end like `string.sub`. Out-of-range ends are clamped. An empty
  selection is an error.

Elementwise operations between two buffers need equal lengths and equal
rates. A number can be on either side. The result takes the buffer's rate.

## Functions

Each method is also available as `buffer.name(b, ...)`.

| Group | Calls |
| --- | --- |
| Constructors | `zeros(n)`, `ones(n)`, `full(n, v)`, `array(list)`, `time(seconds [, rate])`, `linspace(a, b, n)`, `arange(stop)`, `arange(start, stop [, step])`, `noise(n [, seed])` (uniform −1..1), `normal(n [, seed])`, `hann(n)` (symmetric), `fftfreq(n [, rate])`, `rfftfreq(n [, rate])`, `input([channel, start_s, duration_s])`, `complex(re [, im])`, `polar(magnitude, phase)` |
| Inspection | `b:rate()`, `b:seconds()`, `b:is_complex()`, `b:info()` (table of `length`, `rate`, `seconds`, `complex`, `peak`, `rms`), `b:table()` (at most 65 536 real values) |
| Statistics | `sum`, `mean`, `min`, `max`, `peak` (largest magnitude), `rms`, `var`, `std` (population), `argmin`, `argmax` (one-based), `buffer.dot(a, b)` |
| Arithmetic | `+ - * / ^`, unary `-`, `buffer.minimum`, `buffer.maximum`, `buffer.atan2(y, x)`, `b:clip(lo, hi)`, `b:normalize([peak = 1])` |
| Comparison | `b:gt(x)`, `b:lt(x)`, `b:ge(x)`, `b:le(x)`, `b:eq(x)`, `b:ne(x)` (masks of 0 and 1), `buffer.where(mask, a, b)` |
| Math | `abs sqrt exp log log10 log2 sin cos tan tanh atan floor ceil round sign`, `db` (20 log10 \|x\|), `undb` (10^(x/20)) |
| Shape | `sub`, `take(positions)`, `read(position)` (cubic), `pad(before [, after])` (zeros), `tile(times)`, `buffer.concat(a, ...)` (1 to 256 parts), `buffer.mix(length, {{b, at [, gain]}, ...} [, rate])`, `buffer.mix(length, count, fn [, rate])`, `reverse`, `cumsum`, `diff`, `with_rate(rate)` (same values, new rate) |
| Complex | `real`, `imag`, `abs`, `angle`, `conj`, and `+ - * /` with real or complex operands |
| Filters | `buffer.filter(b, a, x)` (`scipy.signal.lfilter`) |
| Transforms | `fft`, `ifft`, `rfft` (`n/2 + 1` bins), `irfft(bins [, n])` (default `2(bins − 1)`), `stft(x, size, hop)`, `istft(frames, hop [, length])`, `istft(count, hop, fn [, length])`, `convolve(a, v [, "full" \| "same" \| "valid"])`, `resample(b, rate)`, `interp(x, xp, fp)` |
| Playback | `b:play(position)`: a signal |

Semantics follow NumPy where a counterpart exists: `linspace` includes both
ends and sets the last value exactly; `arange` has `ceil((stop − start) /
step)` values; `fftfreq` and `rfftfreq` match `numpy.fft`; `fft` is
unscaled and `ifft`/`irfft` scale by `1/n`; `irfft` zero-pads missing bins
and ignores extra ones; `convolve` matches `numpy.convolve` in all three
modes; `interp` holds the end values and needs strictly increasing `xp`.
`round` rounds halves away from zero.

**Masks and selection.** Comparisons need real operands and return 1 where
the comparison holds and 0 elsewhere (`eq` and `ne` compare exactly).
`buffer.where(mask, a, b)` takes `a` where the real `mask` is nonzero and
`b` elsewhere; `a` and `b` are buffers or numbers, and the result is
complex when either is. `b:take(positions)` gathers `b[p]` for each value
of a real buffer of whole positions, one-based, with negative positions
counting from the end as in `sub`; any other position is a `music.buffer`
error that names the entry and its value. The result has `#positions`
values, `b`'s kind and `b`'s rate.

See [Grains and streamed spectra](music-grains.md) for cubic reads and the
callback forms of `mix` and `istft`, including memory and work costs.

**Mixing.** `buffer.mix(length, placements [, rate])` is overlap-add, the
NumPy `out[at:at + len(y)] += gain * y`. It makes `length` zeros and adds
each placement `{b, at [, gain = 1]}` in list order, `b` starting at frame
`at` (whole, 0 is the first frame, negative starts before it). Frames that
fall outside `0..length − 1` are dropped. Placements are real buffers of
one rate; the result takes `rate` when given (every placement must match
it), otherwise the placements' rate, otherwise the score's. An empty list
gives silence. Entries are read raw (no metamethods), and each problem
names the entry: not a table, no buffer, complex bins, a fractional `at`, a
non-numeric gain or another rate. An overflowing sum is a non-finite
`buffer.mix` error.

**Filtering.** `buffer.filter(b, a, x)` matches `scipy.signal.lfilter`
from rest: `a[1]·y[n] = Σ b[k]·x[n − k + 1] − Σ_{k ≥ 2} a[k]·y[n − k + 1]`,
computed in transposed direct form II after dividing both by `a[1]`. `b`
and `a` are real buffers or Lua lists of 1 to 65 536 finite numbers;
`a[1] = 0` is refused. `x` is real; the result has its length and rate. An
unstable or overflowing filter is a non-finite error whose hint says so.

**Statistics.** RMS, mean and standard deviation use values scaled by the
peak to avoid overflow when squaring large samples. A statistic outside the
finite double range fails with `music.buffer`. For example, a constant
buffer of `1e200` has RMS `1e200` and zero variance. The variance of
`{-1e200, 1e200}` is too large to represent.

**Noise.** `noise` and `normal` draw from a SplitMix64 stream keyed by the
score seed and the buffer seed (0..2147483647, default 0). They do not
consume the `rand()` stream. `normal` uses Box–Muller with one cosine per
value.

**Input.** `buffer.input` reads the bound recording at its own rate.
Channel 0 (default) averages a stereo recording; 1 and 2 pick a side; a mono
recording answers every channel with its only channel. Start and duration
are in seconds and clamp to the recording. Without a recording it fails
with `music.input`.

**Spectra.** `stft` frames are centred on multiples of `hop`: frame `k`
covers samples `k·hop − size/2 .. k·hop + size/2 − 1`, zero outside the
signal, with a periodic Hann window. There are `ceil(#x / hop) + 1` frames,
each `size/2 + 1` complex bins. `size` is even, 16..65 536; `hop` is
1..`size/2`. `istft` accepts 2 to 16 384 frames of the same size and rate,
with 9 to 32 769 bins each. It overlap-adds each inverse frame times the same window
and divides by the summed squared window, which is at least 1/2 everywhere
in range. Unedited frames reconstruct `x` to rounding. `length` is at most
`(frames − 1)·hop` and defaults to it.

**Convolution.** The direct sum is used when `#a·#v` is smaller than the
estimated FFT work, otherwise an FFT of the smallest 5-smooth size at least
`#a + #v − 1`. Both need one rate. The choice depends only on the lengths.

**Resampling.** `resample` uses `audio::resample` (Kaiser-windowed sinc, 32-bit
float, `round(n · ratio)` values). The ratio must be 1/8..8. Equal rates copy
exactly. Values above 1e30 in magnitude are refused.

## Playback

`b:play(position)` returns a mono signal that reads `b` at `position`
seconds (a signal or number) times `b:rate()`, with the four-point
Catmull-Rom interpolation of `sample()` and zero outside `[0, #b)`. A
stereo position gives a pair. Complex buffers cannot be played. Up to
`kBufferPlays` (64) distinct buffers can be played per program; playing the
same buffer again reuses its slot.

The program keeps every played buffer. It renders in `render`,
`renderEvent`, `renderKey`, `music.preview` and traces (stage op `buffer`,
input `position` in `s`). It costs one weighted node per frame.
`music::instrument`, `matchInstrument` and `voiceSource` refuse a voice
with a played buffer: `music.buffer`, "a voice that plays a computed buffer
cannot become a live instrument yet". Nothing is embedded in a live script.
Only the voices that play a buffer are refused: another instrument in the
same score still becomes live, and buffers change no ids, recipes or take
replay.

## Command reports

`music.check` and `music.preview` add a `buffers` object when the score
created a buffer or charged buffer work, and leave it out otherwise:

| Field | Meaning |
| --- | --- |
| `created` | buffers produced, including garbage |
| `work`, `work_limit` | charged units and the selected profile’s work limit |
| `memory_limit` | live buffer bytes allowed by the selected profile |
| `play_limit` | `kBufferPlays` |
| `played` | one `{line, frames, sample_rate, seconds, peak, rms}` per played buffer, in order of first `play` |
| `offline_only` | `true` when anything is played: those voices render offline only |
| `live` | present with `offline_only`: a one-line reminder that `music.instrument` refuses only the playing voices |

Every number is finite (a non-finite statistic would be `null`), and the
object repeats exactly for the same profile, source, seed and input.
`BufferStats::peakBytes` and `collections` follow Lua's collector, whose
timing can vary with its per-state string hash seed, so commands do not
report them.

## Budgets

Per compilation, checked **before** each operation allocates or computes:

- **Live memory** `kBufferBytes` (128 MiB) of buffer values plus the
  operation's estimated scratch space. FFT sizes with large prime factors
  can need extra workspace, so a slightly longer power of two may fit
  when the original length exceeds the budget. Values that Lua can no longer reach
  still count until collected. When a request would exceed the limit, the
  compiler forces one full collection and checks again.
- **Work** `kBufferWork` (600 million units). Units are elements touched:
  `n` for a copy or elementwise operation, `6 n ⌈log2 n⌉ + 4 n` per FFT,
  `min(direct, FFT)` for a convolution, the full table and taps for a
  resample, `length` plus the frames written plus 16 per placement for
  `mix` (the placements and their scratch list are charged before the
  list is read, and the result is checked again with that list still
  live, so `mix` pays 16 per call twice), `2 · #x · max(#b, #a)` for
  `filter`, plus 16 per call. Two
  hundred half-second placements in a minute at 48 kHz cost about 7.7
  million units.
- **Sizes.** At most 16 777 216 values per buffer (a complex bin is two),
  FFT and convolution length 4 194 304, 16 384 STFT frames, `b:table()`
  65 536 values.
- Cancellation is checked before every operation, and every 65 536 work
  units inside the long loops of `mix` and `filter`.

The Lua budgets (8 MiB heap, 2 million instructions) still apply to the
script around the buffers.

These are the Interactive figures. The Background and Extended
[execution profiles](music-code.md#execution-profiles) raise live memory to
512 MiB and work to 12 billion units (the messages name the profile's
figures); the per-buffer sizes and `buffer.render`'s 12,000,000 frames stay
the same.

In those profiles evaluation holds its Lua heap plus live buffer limit from
the process-wide pool (`kProfilePoolBytes`), and played buffers keep their
bytes there after it. When compilation succeeds, the bytes of each distinct
played buffer move out of the evaluation's share into a share owned together
with that buffer; the move does not touch the pool, so those bytes are never
free in between and never counted twice. The rest of the evaluation's share
returns once the Lua state closes, unplayed garbage included. A buffer's share
returns when the last holder of it goes: the program, every copy of its plan
and the one-note plans of `renderEvent` and `renderKey`. A failed or cancelled
compilation keeps nothing. A render's own estimate leaves played buffers
out, so they are not counted twice while it runs. Admission is unchanged: an
evaluation reserves its fixed share up front and fails at once with
`music.busy` when it does not fit. Interactive never touches the pool.

## Errors

All errors stop compilation with the score's line in `loc` and a `hint`.

| Code | When |
| --- | --- |
| `music.buffer` | length or rate mismatch, a non-finite result (message names the operation and one-based index), a complex buffer where real is needed or the reverse, empty results, assignment, unknown method, a buffer used as a signal or a signal used as a buffer, live export |
| `music.arguments` | wrong count, type, whole-number or range of an argument (the message gives the value; `pad` with a negative count points at `buffer.mix` and `sub`) |
| `music.limit` | sizes, live memory, work, plays or `b:table()` above the limits |
| `music.input` | no bound recording, or a non-finite sample in it |
| `music.memory` | the allocator failed |
| `job.cancelled` | the caller cancelled |

## C++ surface

`supple/music/music.h`:

- `kBufferBytes`, `kBufferWork`, `kBufferPlays`.
- `Score::buffers`: one `BufferUse {line, frames, sampleRate, peak, rms}`
  per played buffer, in order of first `play`.
- `Score::bufferStats`: `BufferStats {work, created, peakBytes,
  collections}` for the whole compilation.

`host/engine/src/music_commands.cpp` (`describeBuffers`) turns both into the
command report above.

Internal (`libs/music/src`): `Op::Play` (`x` indexes `Plan::buffers`, `a` is
the position), `BufferData` (values, rate, complex flag, ledger),
`detail::liveBufferBytes()` (process-wide live bytes, for leak tests),
`detail::holdPlayedBuffers` (moves played bytes into per-buffer pool shares) and
`detail::sameBuffers` (part of `samePerformance`). `buffer.h` gives other
bindings the same path: `toBuffer`, `checkBuffer`, `checkRealBuffer`,
`bufferError`, `admitBuffer`, `newBuffer`, `pushBuffer`, `produceBuffer`
and `guarded`.

## Implementation rules

Lua is compiled as C++ (`third_party/CMakeLists.txt`), so a Lua error is a
C++ exception that runs destructors as it unwinds. A binding:

1. reads and checks its arguments and calls `admitBuffer(work, bytes)`
   before allocating any buffer;
2. computes into a `shared_ptr<BufferData>` from `newBuffer` inside
   `produceBuffer`, which scans for non-finite values and pushes the
   handle (a userdata with a `__gc` finalizer);
3. raises through the library's ordinary error path (`fail`, or
   `bufferError` with a hint) wherever a problem is found, including inside
   the computation;
4. is registered as `guarded<fn>`, which turns `std::bad_alloc` into
   `music.memory`. Nothing catches every exception: Lua's own errors are
   exceptions and must reach `lua_pcall`.

Tests (`libs/music/tests/test_buffer.cpp`) cover NumPy agreement, FFT and
convolution against direct sums, STFT reconstruction, sample-exact playback
timing, both guide examples, every error class, memory and work abuse with
garbage, cancellation and process-wide leak checks. `host/engine/tests/test_music_commands.cpp`
(`music buffers:` cases) covers the command report for computed-only and
played buffers, scores without buffers, repeat runs and take replay, and the
refusal of only the playing voice in a mixed score.

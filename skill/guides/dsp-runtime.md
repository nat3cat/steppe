# DSP runtime library

## Math and DSP objects

Math (all in double; `min`, `max`, `clamp`, `abs` also take ints): `sin`
`cos` `tan` `asin` `acos` `atan` `atan2` `sinh` `cosh` `tanh` `exp` `exp2`
`log` `log2` `log10` `pow` `sqrt` `cbrt` `floor` `ceil` `trunc` `round`
`fmod` `hypot` `abs` `min` `max` `clamp` `lerp(a, b, t)` `sign` `isFinite`,
and the constants `pi`, `twoPi`.

Conversions: `dbToGain(db)`, `gainToDb(g)` (floored at -120), `mtof(note)`,
`ftom(hz)`, `toInt` `floorToInt` `ceilToInt` `roundToInt`, `idiv` `imod`
`wrap`. `compressorGainDb(levelDb, thresholdDb, ratio, kneeDb)` is a
compressor's curve: the gain change in dB (0 or less) for a level, with a
soft knee `kneeDb` wide (0 is hard).

DSP objects (each starts silent; `clear()` returns it there):

| Object | Use |
|---|---|
| `Biquad` | `lowpass` `highpass` `bandpass` `notch` `allpass` `(hz, q)`, `peak` `lowShelf` `highShelf` `(hz, q, gainDb)`; `process(x)`; `responseDb(hz)`; `tail()`: how many samples it rings on (for `setTail`) |
| `OnePole` | `setCutoff(hz)`; `lowpass(x)`, `highpass(x)` |
| `EnvelopeFollower` | A compressor's detector: `set(attackMs, releaseMs)`; `process(x)` gives the level (linear, rectified); `level()` |
| `DelayLine` | `prepare(maxSamples)` in `prepare()`; `push(x)` once per frame; `read(delaySamples)` (fractional, 0 is the sample just pushed) |
| `Oscillator` | `setShape(Oscillator::Shape::Saw)` (Sine, Saw, Square, Triangle, anti-aliased), `setFrequency(hz)`, `setPulseWidth`, `setPhase`, `next()` |
| `Adsr` | `set(attackMs, decayMs, sustain, releaseMs)`, `gate(on)`, `next()`, `active()` |
| `Oversampler` | For anything nonlinear, one per channel: `prepare(factor)` (1, 2, 4, 8, 16; 1 passes samples through) in `prepare()`; per sample `up(x)`, then `set(k, f(sample(k)))` for `k < factor()`, then `down()`; `latency()` (report it with `setLatency`), `tail()` (how many samples its filters ring on, for `setTail`). Minimum-phase filters, 3 to 5 samples of latency; `prepare(factor, Oversampler::Phase::Linear)` for linear phase (no phase change, so a dry signal delayed by `latency()` mixes exactly; 65 to 75 samples) |
| `Stft` | Spectral effects, one per channel: `prepare(size, overlap)` in `prepare()` (`1024, 4`); per sample `if (s.push(x))` change bins `0 .. bins()-1`, then `y = s.pull()`, `latency()` samples late (report it). Bins: `magnitude(k)` (a sine of amplitude 1 reads 1), `phase(k)`, `real(k)`, `imag(k)`, `set(k, re, im)`, `setPolar(k, mag, phase)`, `scale(k, gain)`, `binHz(k)`. An analyser that only reads bins calls `prepareAnalysis(size, overlap)` instead, at about half the cost: `push(x)` alone each sample, bins readable until the next `push()`, no output |
| `Fft` | A prepared transform you frame yourself: `prepare(size)` in `prepare()` (a power of two, 16 to 65536; anything else is refused, `script.call.fft_size` when constant). A frame of `size()` samples, `sample(n)` / `setSample(n, x)`, and `bins()` bins (`real`, `imag`, `magnitude`, `phase`, `set`, `setPolar`, `scale`, `binHz` as on `Stft`). `forward()` frame to bins, `inverse()` bins to frame. Whole-frame operations: `applyWindow(Fft::Window::Hann)` (`Hamming`, `Blackman`; periodic), `scaleAll(g)`, `multiply(other)` (circular convolution), `multiplyConjugate(other)` (correlation), `copyFrom(other)`, `peakBin()`, `energy()`, `clear()`. See [Spectral work](#spectral-work-fft) |
| `Random` | `seed(n)`, `next()` (0..1), `bipolar()`, `gaussian()`, `below(n)`; the same sequence everywhere for a seed |
| `Noise` | `seed(n)`; `white()`, `pink()`, `brown()` |

Coefficients are cheap to set in `update()`; setting them per sample (for a
smoothed cutoff, say) works too.

## Spectral work: `Fft`

`Stft` frames, windows and overlaps for you. When a script needs its own
framing (a hop of its choice, zero padding, two signals in one spectrum,
convolution or correlation), an `Fft` is the transform alone, with its own
work storage sized once in `prepare()`:

- Its bins are the plain transform: bin `k` is the sum of `sample(n)` times
  e^(-2πikn/size). A constant 1 reads `size()` at bin 0; a sine of amplitude
  1 on bin `k` reads `size() / 2` there (`Stft` scales its bins to read 1).
- `inverse()` treats the bins as a real signal's (the imaginary parts of bin
  0 and the last bin are ignored) and divides by `size()`, so `forward()`
  then `inverse()` gives the frame back.
- `multiply(other)` and `copyFrom(other)` need `other` prepared at the same
  size. A refused call, an index outside the frame or bins, or use before
  `prepare()` changes nothing, reads 0 (`peakBin()` reads -1) and is
  reported in the instance's `problems` like an invalid index.
- No call allocates after `prepare()`, and each touches at most `size()`
  samples and bins.

A pitch follower: every 512 samples, the loudest frequency of the last
2048, which a sine then plays.

```cpp
#include <supple/script.h>

struct Follow : Effect {
    static constexpr Info info = {.name = "Follow", .id = "com.example.follow"};
    Param mix = percent("Mix", 50);

    static constexpr int kSize = 2048;
    Fft fft;
    Buffer<double> recent;  // the last kSize samples, a ring
    Oscillator tone;
    int position = 0;
    int untilFrame = 512;

    void prepare() {
        fft.prepare(kSize);
        recent.resize(kSize);
    }

    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            recent[position] = io[0][i];
            position = (position + 1) & (kSize - 1);
            if (--untilFrame == 0) {
                untilFrame = 512;
                for (int n = 0; n < kSize; ++n)
                    fft.setSample(n, recent[(position + n) & (kSize - 1)]);
                fft.applyWindow(Fft::Window::Hann);
                fft.forward();
                tone.setFrequency(fft.binHz(fft.peakBin()));
            }
            const double y = 0.25 * tone.next();
            for (int c = 0; c < io.channels; ++c) io[c][i] = lerp(io[c][i], y, mix);
        }
    }
};
```

`plugins/suite/examples/brickwall.cpp` frames, filters and overlap-adds
with an `Fft` for a brick-wall band-pass.

## Files

A sampler's sample or a reverb's room is a file the user (or an agent)
picks, declared as a member of the plugin struct like a parameter:

```cpp
AudioFile sample = audioFile("Sample").help("The sound every key plays.");
Convolver room = impulseResponse("Room").help("A recording of a space's echo.");
```

Its path is a property of the plugin, saved with it and set in a patch,
`{"properties": {"sample": "/home/me/kick.wav"}}` (the key is the member's
name in snake_case, or `.withKey("...")`). File keys use lowercase letters,
digits and underscores, without dots. The runtime loads WAV, AIFF or FLAC
off the audio thread, resamples to the session's rate, and hands
it over at the start of a block; until then, and with no file, `loaded()`
is false. Not in `prepare()`: files arrive after it.

| Object | Use |
|---|---|
| `AudioFile` | `loaded()`, `channels()`, `frames()`, `revision()`; `sample(c, i)` (0 outside; a channel past the file's last reads its last), `read(c, position)` between samples (cubic), for playing at another speed; `peak(c, from, to)` and `rms(c, from, to)` of frames [from, to), measured when the file loads, so the whole file costs about what a few hundred `sample()` calls do (a waveform overview, onsets, normalizing) |
| `Convolver` | `process(c, x)`: channel `c` through the impulse response (its first 20 s), no latency; 0 until loaded. `loaded()`, `length()` |

For wide pitch shifts declare `AudioFile s = audioFile("Sound").forSampler();`
and use `s.readPitched(c, position, step)`. Advance the position yourself.
The filter follows the absolute step in source frames per output sample,
up to 64 in either direction. A step of 2 plays an octave higher.
Integer positions at the original speed play back exactly. The loader
prepares the lower octaves, roughly doubling the file's memory use.
On an ordinary `audioFile()` this method gives the same result as `read()`.

`.forSampler()` also finds attacks. `s.onsets()` gives the count, in
time order. Read `s.onsetFrame(i)` and `s.onsetStrength(i)` for indices
from zero to count minus one. An invalid index gives −1 and 0 respectively.
`s.nearestOnset(frame)` gives an index, preferring the earlier attack
on a tie, or −1 if there are none. Strength runs from 0 to 1. Try 0.3 as
a starting threshold and use a lower one to catch quiet strokes.

Declare files as individual members of the plugin struct. A method can
select one for a voice, an editor or a drawing. Return the member itself
and use the selection as a reference.

```cpp
AudioFile soft = audioFile("Soft");
AudioFile hard = audioFile("Hard");
const AudioFile& hit(double velocity) const {
    if (velocity < .65) return soft;
    return hard;
}
```

Each call to `hit(velocity).read(0, frame)` sees the current binding of
the selected file. A file cannot be assigned or copied.

Compare the integer `revision()` with the last value you saw to notice a
replacement or a clear, including two sounds of equal length. The counter
belongs to the copy reading it. A reset starts the audio copy fresh. A
[drawing](dsp-editors.md) can see fewer changes between frames, so compare
successive values within one copy only.

**Loading and resampling.** Files decode off the audio thread (up to 20 seconds
for `Convolver` impulse responses and 600 seconds for `AudioFile` samples; the
editor's file line says when a file was longer).
Empty files with zero frames or channels are rejected. Rate mismatches resample
to the session rate, `peak()` and `rms()` block pyramids and convolution
partitions build off the audio thread, and the finished file swaps in at block
start without audio-thread work (see `docs/specs/dsp-scripts.md` for loader
and resampler details).

**Factory files.** A native plugin built from a script can embed audio assets
inside its binary. Stock plugins embed any `samples/*.flac` files in their
plugin folder automatically through `plugins/stock/CMakeLists.txt`. Standalone
source exports from `dsp.export` list their factory files in
`product/product.cmake` under `PRODUCT_ASSETS` (the exporter leaves that list
empty for you to populate). A file property references an embedded asset as
`"factory:<name>"` (such as `"factory:pad.flac"`), allowing it to play in any
host on any system. `audioFile("Sample").withDefault("factory:pad.flac")` starts
every new instance with that asset, and a factory patch selects one with
`.file(sample, "factory:keys.flac")`. Patches and agents can set any asset
listed in the plugin's schema. In `Script Player`, factory defaults report as
missing with `loaded()` false and `factory:` paths are refused, while the built
native plugin loads and plays them. Once shipped, a factory file's name and
audio content are permanent like a parameter key because saved sessions store
that name.

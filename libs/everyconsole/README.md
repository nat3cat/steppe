# EveryConsole

Six consoles by Airwindows as encoder and decoder curves, for the mixer's sums
([why](../../docs/decisions/0019-console9-strips.md)). Console 9 has its own library, `libs/console9`.
Original code © 2018 Chris Johnson, MIT, see `LICENSE`; the unmodified sources are in
`third_party/airwindows-everyconsole/` and are only used by the tests.

| `Algorithm` | From | Encode, x ≥ 0 | Decode, x ≥ 0 |
|---|---|---|---|
| `Original` | EveryConsole 0/1 ("Retro") | `x − (0.83x)³` | `x + (0.885x)³` |
| `SinAsin` | EveryConsole 2/3 (Console 8, PurestConsole) | `sin x` | `asin x` |
| `Console6` | Console6Channel/Buss | `x(2 − x)` | `x / (1 + √(1 − x))` |
| `Console7` | EveryConsole 6/7 (Spiral) | `0.8·sin(x·x)/x + 0.2·sin x` | `0.618·asin(x·x)/x + 0.382·asin x` |
| `BShifty` | PurestConsole3Channel/Buss | `x − x³/8 + x⁵/128 − x⁷/4096 + x⁹/262144` | `x + x³/4 + x⁵/8 + x⁷/16 + x⁹/32` |
| `ConsoleZero` | EveryConsole 10/11 | `(x/2)(2.8274 − x)` | `2x / (3 − x)` |

```cpp
using namespace supple::everyconsole;
Encode encode;                                    // at the end of a strip
encode.setAlgorithm(Algorithm::Console6);
encode.setStaging(Staging::Unity);
encode.reset(seedsFor(projectSeed, stripSalt));
encode.process(in, out, frames, faderGain);       // Decode is the same, at the start of a buss
```

A stage has no filter and no sample rate: only its curve, its scaling and two dither streams. Block size
never changes the output. Nothing allocates or locks.

## Two scalings

`Staging::Native` is Airwindows' arithmetic, bit for bit, for comparison. The engine uses `Staging::Unity`,
where a quiet signal passes every encoder and every decoder at its own level. Any two of them, Console 9
included, can therefore be combined without a change in level (within 0.002 dB at −80 dBFS).

Unity adds a constant before or after the curves of Console6 and ConsoleZero, and limits the input where a
polynomial would fold back or grow without bound: the encoders of Original and BShifty, and their decoders.
Every stage is finite for any input.

Only SinAsin and Console6 undo themselves. With the others a single track already changes a little at full
scale: up to −4.4 dB with Original, +1.3 dB with BShifty.

## Things to know

- Gain goes **before** an encoder's curve and **after** a decoder's, 0 to 4. There are no ramps; the caller
  passes a gain for each sample.
- NaN and infinity become 0. Airwindows passes NaN on.
- Silence is noise near −150 dBFS, as in the original. `reset` restarts it; `carry(old)` continues another
  stage's streams, so that a new plan does not interrupt them.
- Of the original EveryConsole, only cases 0 and 1 can be reached: it computes `(int) A*11.999`. The other
  curves are compared with their own plug-ins, or with their equations.

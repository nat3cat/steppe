# Factory rack patch levels

Measured on Linux with the Clang release build on 2026-12-21. Each patch
runs in a fresh project at 48 kHz and 120 BPM. These are post-fader
`analyze.track` measurements rounded to 0.1 dB. The effects depend on the
source and the instruments on voicing, velocity and overlap. The figures
describe this test performance only.

## Reproducing the test

Use a new rack on each of two tracks. On track two connect a VCO saw to a
VCA set to −6 dB and its output to Out L. On track one place this score at
beat zero.

```text
voice v; 1: C3:q E3:q G3:q C4:q | [C3 E3 G3 B3]:w | A2:e C3:e E3:e A3:e G3:h
```

Load the factory patch on track one with the default I/O join and send
track two to its In, if present. Keep both channel faders at unity.
Run `analyze.track` on track one from beat zero to beat 16. A separate
pass to beat 352 checks the full generative scores and the return to the
first cue of Paper Theatre. The long column gives the true peak there.

The [engine fixture](../../host/engine/tests/rack_patches_support.h)
loads by factory name. The figures here use the same engine and patch
files loaded by path. A [second test](../../host/engine/tests/test_rack_patches.cpp)
plays all six drum pads together and wide keyboard chords at velocity 127.
It checks both peak measures over the attack and release. To run the
automated checks, including long passes, use a release build.

```sh
SUPPLE_TESTS_FULL=1 ctest --test-dir build/release -R '^engine.tests.test_rack_patches' --output-on-failure
```

## Measured results

Every patch must sound and both peak measures must stay at or below
−3 dB for these signals. Gains are set within each patch so that joining
an existing rack does not rely on overwriting its Out level.

| Patch | Sample peak (dBFS) | True peak (dBTP) | Integrated (LUFS) | 88 bars (dBTP) |
|---|---:|---:|---:|---:|
| Bellwether | −6.1 | −6.1 | −19.1 | −5.6 |
| Carbon Waltz | −7.5 | −7.5 | −19.1 | −7.3 |
| Counterweights | −6.0 | −6.0 | −24.8 | −6.0 |
| Glass Orchard | −8.0 | −8.0 | −18.8 | −6.8 |
| Jackdaws | −8.5 | −8.4 | −22.9 | −7.4 |
| Paper Theatre | −14.6 | −14.6 | −23.9 | −5.6 |
| Tide Tables | −8.7 | −8.6 | −20.7 | −8.5 |
| Felt & Nickel | −8.4 | −8.4 | −24.0 | — |
| Ink Wash | −9.6 | −9.6 | −24.0 | — |
| Night Letters | −11.7 | −11.7 | −23.6 | — |
| Second Nature | −8.3 | −8.3 | −19.8 | — |
| Tar Bass | −9.3 | −9.3 | −19.8 | — |
| Three Bridges | −9.3 | −9.3 | −20.1 | — |
| Tin Parade | −6.2 | −5.1 | −23.7 | — |
| Weather Vane | −8.0 | −8.0 | −22.9 | — |
| Willow Choir | −11.4 | −11.4 | −18.7 | — |
| Borrowed Body | −7.3 | −7.1 | −15.6 | — |
| Copper & Pine | −13.0 | −13.0 | −17.9 | — |
| Cut Paper | −11.3 | −10.9 | −14.9 | — |
| Fire Escape | −9.4 | −9.4 | −15.8 | — |
| First Snow | −8.5 | −8.4 | −19.8 | — |
| Map Room | −13.7 | −13.7 | −20.2 | — |
| Pressure Test | −7.3 | −6.2 | −16.2 | — |
| Split Rail | −8.4 | −8.4 | −13.8 | — |
| Undertow | −10.3 | −10.3 | −14.4 | — |
| Wire Choir | −12.4 | −12.4 | −18.3 | — |

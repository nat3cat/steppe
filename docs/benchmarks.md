# Benchmarks

What was measured, on which machine, and how to measure it again. Numbers are
from one workstation (Core Ultra 5 225F, `powersave` governor, Arc B580, kernel
7.2.9-rt3) and say nothing about another. Replace a number when you measure it
again; don't append.

## Capacity

The largest number of tracks that plays for five minutes without an xrun, and
passes a second time. Each track is a synthesizer pad with an equaliser and a
compressor (at the versions named, plug-ins that Steppe no longer has), playing
eight-note chords; one more track monitors an input. 48 kHz, 64 frames, a MOTU M4
through PipeWire's JACK.

| host | tracks | version |
|---|---:|---|
| Steppe, rendering ahead | 75 | bb2a099 |
| Steppe, everything in the callback | 28 | f9fe815 |
| REAPER, default anticipative FX | 82 | 7.82 |

Run it with [tools/bench](../tools/bench/README.md). REAPER's underruns are
polled timestamps, a coarser count than JACK's xruns.

## GUI

Release build, offscreen, 1920 × 1080, 64 tracks with items, scripted zooming
and scrolling for 600 frames. All four designs measure alike.

| measure | target | result |
|---|---|---|
| UI thread per frame, 95th percentile | 8 ms | 1.8 to 1.9 ms |
| UI tasks over 2 ms (a command, a panel update, an input event) | none | none |
| Cold start to the first frame, empty project | 300 ms | 71 to 75 ms |
| Idle CPU, no input for 10 s | about 0 | 0.3 to 0.6 % |

```sh
steppe --offscreen --no-socket --workdir DIR --size 1920x1080 --audio none \
      --generate 64 --script --frames 600 --idle 10 --bench --theme slate
steppe --offscreen --no-socket --workdir DIR --size 1920x1080 --audio none \
      --frames 1 --bench --theme slate          # cold start
```

Frame time is CPU time in `Root::frame()`, without GPU execution. Counting
starts once every waveform is ready. Measure cold start on an empty project:
`--generate` writes eight 30 s WAV files first.

## Bridge

`bridge-bench` (`host/clap-host/tools/`) prints what a bridged `process()` costs
against the same plug-in in process, per block size, instance count and
isolation mode.

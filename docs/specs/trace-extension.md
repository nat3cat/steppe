# CLAP extension: trace

`com.suppleaudio.trace/1`, `plugins/suite/semantic/include/supple/clap/trace.h`. A plug-in's code says what a value was while it ran,
such as a script's `trace("envelope", value)`, and the host gets the values over time. For debugging, by agents above all: they
can't attach a debugger. Traces are in no patch and no project.

Both functions are called on the main thread and **only while the plug-in is inactive**, so nothing needs a lock.

- `start(interval, bins)` begins a new trace with the next block that is processed. `bins` 0 stops it. It returns false for more
  bins than the plug-in keeps; that is at least 4,096.
- `read(out)` writes the result:

```json
{
  "schema": "supple.trace/1.0",
  "interval": 480,
  "bins": 3,
  "traces": [{"name": "envelope", "last": [0.12, 0.15, null], "low": [0.0, 0.14, null], "high": [0.12, 0.15, null],
              "non_finite": 0}],
  "dropped": 0
}
```

A bin covers `interval` frames and has the last, lowest and highest value, or `null` if there was none. `non_finite` counts NaN and
infinity, `dropped` the values under names beyond the limit.

The struct grows only at its end; anything else gets `/2`. Plug-ins in a bridge offer no traces.

**In scripts**, a name is a literal of up to 47 characters, at most 16 of them, and not in editor code. `trace(name, value, i)` gives
the frame within the block. Without a trace running a call costs one atomic load. `dsp.test` returns traces for each signal.

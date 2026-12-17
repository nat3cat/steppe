# Music capture

`buffer.render` turns a signal into a [buffer](music-buffers.md): one note
of the signal, rendered once while the score compiles, so you can convolve,
reverse, slice or edit its spectrum and then play it with `b:play(position)`.
This page is the contract for that call in score Lua ([music code](music-code.md))
and its implementation, `detail::renderBuffer` in `libs/music/src/render.cpp`.

```lua
local hit = buffer.render(resonate(noise() * decay(.002), pitch, .4), .5, {key = 'A3'})
local swell = buffer.concat(hit:reverse(), hit)
emit(swell:play(t), 0, 2)
```

## Call

```
buffer.render(signal, seconds [, {key, velocity, pressure, offset, gate}])
```

| Argument | Meaning | Default |
| --- | --- | --- |
| `signal` | Any signal, or a number (a constant) | required |
| `seconds` | Length of the result. It must round to 1 to 12 000 000 frames at the score's `sample_rate` | required |
| `key` | MIDI key as a number or a name (`'C4'`, `60`, `60.5`). A fraction becomes cents, as with `play` | 69 (`A4`) |
| `velocity` | `velocity` signal, 0..1 | 1 |
| `pressure` | `pressure` signal, 0..1 | 0 |
| `offset` | `offset` signal in seconds, 0..86400. Non-zero only for a voice that reads `offset` | 0 |
| `gate` | Seconds from onset to note-off, 0..86400. `adsr` releases from there | `seconds` (held to the end) |

The options are a table only. An unknown name, a number out of range or a
positional third argument is `music.arguments`.

## Result

- A mono signal returns one real buffer. A stereo signal (`stereo`, `pan`, or
  arithmetic on either) returns two: `local l, r = buffer.render(...)`.
- Each buffer has exactly `samplesAt(seconds, sample_rate)` values at the
  score's sample rate. Value `i` (one-based) is the voice at frame `i - 1`
  after the onset.
- The values are the voice's own output, as doubles. Gain, pan, master, the
  2 ms end taper, sends, `echo` and `room` are not applied. A note scored at
  frame 0 with gain 1, pan 0 and master 1 renders the same numbers rounded to
  `float`, frame for frame, until its end taper starts.
- The call uses the renderer that scored notes use (`Player` in
  `render.cpp`), block for block, so every operation, component, `b:play`
  and `sample` behaves as it does in a note.
- A note's state starts fresh on each call. `noise` and `drift` use the
  stream of the first note of `key` at frame 0 under the score's seed, so a
  render is repeatable for the same source, seed and options, and two
  renders of the same signal and key are identical.
- `one_shot` lengths count from the onset against `seconds`. `by_key` reads
  `key`.

## The score is unchanged

Rendering adds no event, voice, MIDI note or control. A signal compiled for
a render and never played leaves no voice in the plan, and the events,
noise streams and audio of the rest of the score are the same with or
without the call. Signal nodes created to build the signal stay in the
wiring as for any other expression. A `b:play` inside the rendered signal
registers that buffer as played, exactly as constructing the signal did.

## Budget

A render is buffer work ([budgets](music-buffers.md#budgets)), charged
before anything is allocated:

- **Work:** `frames × work per frame` of the voice (the node-sample weight in
  `workPerFrame`, so formant banks, harmonic series and components cost what
  they cost in a note), plus 16, against the 600 million unit `kBufferWork`
  total shared with every other buffer operation. Renders accumulate.
- **Memory:** the result (8 bytes per frame, twice for stereo) plus the
  player's scratch (one 256-frame block and one state per node, and each
  component's fields) must fit the 128 MiB live buffer budget, after one
  forced collection.

Neither the Lua instruction budget nor the score's 800 million node-sample
`kWorkLimit` is charged: the capture is not part of the preview.

## Errors

| Code | When |
| --- | --- |
| `music.arguments` | Wrong arity, `seconds` that rounds to no frame, a bad option |
| `music.buffer` | `signal` is a buffer (play it with `b:play(position)` first) |
| `music.key` | A `by_key` voice without `key`, or a key outside its map |
| `music.offset` | Non-zero `offset` for a voice that does not read it |
| `music.signal` | A non-finite sample, or a magnitude above 1e6, as in a note. The message names the line of the failing operation when it differs from the call |
| `music.limit` | More than 12 000 000 frames, buffer work or live memory exceeded |
| `music.memory` | Allocation failed |
| `job.cancelled` | The job's cancel flag, checked before charging and every 256 frames |

Each error is located at the line of the `buffer.render` call. Buffers made
by a failed or cancelled call are released.

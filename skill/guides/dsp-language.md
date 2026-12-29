# DSP scripts

Steppe compiles a checked subset of C++ from one source file. The same
source also builds as ordinary C++ against `<supple/script.h>`. Script Player
hosts effects and instruments. A rack runs a `Module` with its own ports
and processing hooks. `dsp.check` compiles a plugin without installing it.

| Subject | Reference |
|---|---|
| C++ subset, memory limits, evaluation order and diagnostics | [Compiler](dsp-compiler.md) |
| Filters, oscillators, buffers, transforms, files and convolution | [Runtime library](dsp-runtime.md) |
| Factories, units, stable keys, smoothing and factory patches | [Parameters](dsp-parameters.md) |
| Voice allocation, note events, sustain and expression | [Instruments](dsp-instruments.md) |
| Global and per-voice sources, routing and depth | [Modulation](dsp-modulation.md) |
| Layout, Canvas, pointer input and sharing audio state | [Editors](dsp-editors.md) |
| Custom rack processors, polyphonic ports and panels | [Modules](modules.md) |

## Plugin structure

```cpp
#include <supple/script.h>

struct Level : Effect {
    static constexpr Info info = {.name = "Level", .id = "com.example.level", .vendor = "Example"};
    Param gain = decibels("Gain", -60, 6, 0).smoothed(10);

    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            double scale = dbToGain(gain.at(i));
            for (int c = 0; c < io.channels; ++c)
                io[c][i] *= scale;
        }
    }
};
```

The host sees the declared range and unit. `gain.at(i)` reads the smoothed
value at frame `i` in dB. The sample multiplication uses the linear gain.
A parameter's patch key and CLAP ID identify it across edits.

- Every script requires `#include <supple/script.h>`. Sampler scripts may also
  add `#include <supple/sampler.h>` once to use the fixed bundled voice, filter
  and hit-detection library for sample instruments. No other `#include`
  is accepted, and the compiler never reads arbitrary files from disk (repeating
  `<supple/sampler.h>` fails with `script.include.duplicate`, and any other
  header or relative path such as `<../supple/sampler.h>` fails with
  `script.unsupported.include`).
- One struct derives from `Effect` (audio in, audio out) or `Instrument`
  (notes in, audio out, see [instruments](dsp-instruments.md)): the plugin. Others are
  plain structs it holds as members. `NoteEffect` is refused: scripts send
  no notes yet.
- `static constexpr Info info` is its identity; `Param` members are its
  parameters; `prepare()`, `update()` and `process(Block&)` are the hooks.
- Every member has a starting value (`double phase = 0.0;`), or is an object
  that starts empty (`Biquad`, `DelayLine`, `Array<...>`).
- Numeric literals use a decimal point (`1.25`, `1.25f`) regardless of the
  host's locale. Float literals round directly to float; underflow can give zero.

## Identity: `Info`

| Field | Meaning |
|---|---|
| `name` | Shown in hosts and in `plugin.list` |
| `id` | Reverse DNS, `com.example.tilt-eq`: words of letters, digits and `-` joined by `.` (no `_`). Saved sessions find the plugin by it: never change it once the plugin is used |
| `version` | Major, minor, patch: `"1.0.0"` (the default) |
| `vendor`, `description`, `url` | As they say |
| `features` | What the plugin is, as CLAP features after the main category (which the kind gives): `{"reverb"}`, `{"equalizer", "stereo"}`; up to four, each up to 32 characters in lower case, digits and `-`. Prefix a custom feature with a namespace, as in `example:strings` or `org.example:harp`. The plug-in browser shows the first feature of a stock plug-in without the namespace |
| `channels` | Main bus widths offered, the first the default: `{2, 1}` (the default) is stereo, then mono |
| `sidechain` | `true`: a key input as wide as the main bus (`io.sidechain(c)`) |
| `outputs` | Names of extra outputs (`io.output(bus, c)`) |
| `voices` | An instrument's voices, 1 to 64 (8 when not given) |
| `latency` | Samples of delay the plugin adds, reported to the host |
| `tail` | Samples of output after the input stops, or after an instrument's last voice: `0` stops with it. `-1`, which is also what leaving it out means, may go on for ever, so no host cuts it off. `setTail()` when it follows the settings |
| `retiredKeys` | Removed parameter keys, e.g. `{"old_gain"}`. List each lower snake case key once and never reuse it. The plugin discards its value when reading old patches. |

## Types and statements

Scalars are `double`, `float`, `int` and `bool`. Locals need initial values.
`Array<T, N>` has fixed capacity. `Buffer<T>` is a numeric member sized in
`prepare()`. The [compiler rules](dsp-compiler.md#types-and-statements)
specify the allowed operations, temporary storage, bounds and conversions.

## Hooks

| Hook | When | What goes there |
|---|---|---|
| `void prepare()` | Before audio starts, and when the sample rate or block size changes. `sampleRate()` and `maxBlockSize()` are known | Allocation (`DelayLine::prepare`, `Buffer::resize`), seeding, anything sized from the sample rate |
| `void update()` | After `prepare()`, then at the start of a block whenever a parameter changed (blocks are split at each change, so automation is sample-accurate) | Turning parameters into coefficients; `p.changed()` says which moved |
| `void process(Block& io)` | Every block | The audio |
| `void editor(Editor& e)`, `void draw(Canvas& g)`, `void pointer(const Pointer& p)` | The editor's (optional) | Its controls, its drawing, and what the pointer does to the drawing: see [editors](dsp-editors.md) |
| `void noteNames(NoteNames& names)` | When a host asks, and when a parameter has moved (optional, an instrument's) | The names of its keys: see [instruments](dsp-instruments.md) |

There is no `reset()` to write: the runtime returns every member to what
`prepare()` left, by itself, including the tail set there. `prepare()` need
not clear anything either, nor remember that it ran: it always starts from a
new plugin's members, so a table needs no "already made" flag. (A display that
scrolls can [go on over a restart](dsp-editors.md).) A hot reload also keeps
the new code's prepared tail until `update()` or `process()` changes it. The
only hook the script may call itself is `update()`. Values that
glide or fade of the script's own should jump to where they are going until
the first block plays (a member `bool unplayed = true;`, cleared at the top
of `process()`): a host sets a fresh instance's values
after `update()` has already run once, and a render must depend only on the
values it is given, as `.smoothed()` parameters do by themselves.

`Block`: `io.channels`, `io.frames` (a block may be a single frame),
`io[c][i]` (read the input, write the output, in place), `io.transport`
(`playing`, `tempo`, `beats`, `barStart`, time signature, and `offset`,
always 0 in a plugin: `beats` is the block's start),
`io.sidechain(c)[i]` (the key input with Info's `.sidechain`; silent until
`io.sidechainConnected`, which is false while nothing is routed to the key
in Steppe and in hosts that deactivate an unused port; a host that always
feeds the port reports it connected, so a plugin there may want a choice
parameter for its key), `io.output(bus, c)[i]`.
From any member function: `sampleRate()`, `maxBlockSize()`, `channels()`,
`offline()` (the host renders a bounce; it may change between blocks, and
a script that sounds different offline no longer renders the same as it
plays). In `prepare()`, `setLatency(samples)` reports a delay the plugin
adds that depends on the sample rate (an `Oversampler`'s, a lookahead),
where Info's `.latency` is fixed. A delay a parameter chooses (a
lookahead switch) needs `.restarts()` on that parameter: the latency
changes only across a restart, which `prepare()` sees. A tail that follows
the settings or the song, as a delay's follows its time, feedback and the
tempo, is `setTail(samples)` (`-1` forever) from `prepare()`, `update()` or
`process()`: the host hears of each change, and a render ends when it has
passed. Give the time until the output stays 120 dB under full scale, and
round it up; `Biquad` and `Oversampler` have a `tail()` for it.

**Rest.** A host may stop calling a plugin that has nothing to do. That is
when its tail is over and what it would play next no longer depends on how
long the silence lasts: `setSettling(samples)` says how long after the input
stops, from the same hooks. Until then the plugin's delay lines, loops and
grain buffers have to be empty: they stand still while nobody calls, and a
longer time would bring back what they hold. So a line that feeds back needs
the time to its last echo and then its own length. Without `setSettling()`
that is the tail and, after it, the longest `DelayLine` or `Buffer` that
`prepare()` leaves empty, and at least ten seconds, which covers most gains
and envelopes. A compressor with a slow release needs longer, and a plugin
whose random numbers run on in silence says `-1`, never. An LFO that runs on
by itself moves on by `io.slept`, the frames that went by without a call
before this block. A voice that sounds, an open editor and a tail of `-1`
keep a plugin awake.

**Tracing.** `trace("name", value)` in `prepare()`, `update()`, `process()`
or a voice hook records a value at the block's start, `trace("name", value,
i)` at its frame `i`, for whoever is debugging: `exec {"command": "dsp.test"}` returns each
name's last, lowest and highest values over the signal (`traces`), and says
when one was NaN. The name is a string literal of up to 47 characters, at
most 16 names a plugin. While nothing traces, a call costs a check, so a
trace left in is harmless, but take them out before the plugin ships.

Saving a script while it plays swaps the new code in with a 10 ms crossfade
when the plugin is otherwise the same. When a save changes what the plugin
says of itself (its name, parameters, keys, help, patches, buses, latency or
tail), the plugin is redefined instead: the host restarts it, which may be
heard.

## Real time

`process()`, and everything it calls, never allocates: `DelayLine::prepare`,
`Fft::prepare` and `Buffer::resize` belong in `prepare()`, and the compiler
says so anywhere else. There is no network or clock access, and files come only
through `AudioFile` and `Convolver` members.

## Spectral work: `Fft`

[Transform sizes, buffers and framing](dsp-runtime.md#spectral-work-fft)
describe the prepared transform, including its real-time restrictions.

[Complete script examples](../generated/dsp-examples.md) are available separately.

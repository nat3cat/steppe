# DSP parameters and patches

A parameter is a member made from a description:
`Param gain = decibels("Gain", -24, 24, 0);`. The description sets its name,
range, default and unit; Steppe, hosts and agents see it in that unit (a
patch says `"gain": -3`), exactly as with the stock plugins.

| Factory | Unit, travel |
|---|---|
| `decibels(name, min, max, def)` | dB, linear |
| `frequency(name, min, max, def)` | Hz, logarithmic |
| `milliseconds(name, min, max, def)` | ms; logarithmic when `min > 0`, else cubic |
| `percent(name, def, min = 0, max = 100)` | given in percent, **read as a fraction** (30 reads 0.3) |
| `ratio(name, min, max, def)` | a ratio (4 is 4:1), logarithmic |
| `semitones`, `cents`, `octaves`, `degrees` `(name, min, max, def)` | as named, linear |
| `integer(name, min, max, def)` | a whole number; read `.index()` |
| `choice(name, {"Low Pass", "High Pass"}, def)` | an option; read `.index()` (0, 1, ...) |
| `toggle(name, def)` | on or off; read `.on()` |
| `continuous(name, min, max, def, Unit::...)` | anything else: `Unit::Bpm`, `Unit::Samples`, `Unit::Meters` (a distance: a room's size), or no unit (`Unit::None`, the default) |

Modifiers chain: `decibels("Output", -24, 12, 0).smoothed(20).help("...")`.
Ranges and smoothing times must be finite, power-curve exponents finite and
positive, and integer parameter ranges must fit in `int`.

| Modifier | Effect |
|---|---|
| `.help("one sentence")` | The tooltip and the schema's description. Write one for every parameter |
| `.in("Group")` | A section in the editor and in hosts |
| `.smoothed(ms)` | The framework glides it per sample; read `p.at(i)` in `process` |
| `.offAtMin()` | Its minimum means off ("-inf dB"); `.gain()` is exactly 0 there |
| `.meter()` | An output the plugin reports with `p.set(v)`: read-only, never saved |
| `.modulated()` | The host may modulate it, and so may the patch's routes from global sources: read `p.routed(i)` (see [modulation](dsp-modulation.md)) |
| `.notAutomatable()` | As named |
| `.restarts()` | Changing it restarts the plugin (the host stops and starts it), so `prepare()` runs again with the new value and may `setLatency()` for it: a lookahead. Not automatable |
| `.polyModulated()` | An instrument's: modulated per note by the host and by routes from any source; each voice reads `p.forVoice(v)` |
| `.routeRange(min, max)` | How far routes may move it, past its own range: a fine tune of ±100 ct that an envelope sweeps by octaves, `.routeRange(-4800, 4800)` |
| `.role({"level"})` | What it does, for agents: `level`, `time`, `brightness` ... |
| `.keys({"db12", "db24"})` | A choice's patch keys, one per option, where its labels make poor ones (see below) |
| `.curved(Curve::Log)`, `.curved(Curve::Pow, k)` | Knob travel |
| `.activeWhen(on)`, `.activeWhen(mode, {"Bell", "Notch"})` | It applies only while the toggle `on` is on, or the choice `mode` is one of these options (see below) |
| `.activeUnless(on)`, `.activeUnless(mode, {"Low Cut"})` | The other way about: while `on` is off, or `mode` is none of these |
| `.activeAbove(voices, 1)`, `.activeBelow(depth, 90)` | It applies only while the number (continuous or integer) is above, or below, the value: in its unit as a patch says it (a percent as 30) |
| `.withKey("key")`, `.withId(n)` | Override the patch key or the CLAP id (see below) |

Reading: a `Param` reads as a `double` in its unit (`gain * 0.5`), with
`.value()`, `.at(i)` (the glide at frame `i`), `.index()`, `.on()`,
`.gain()` (dB as linear gain) and, in `update()`, `.changed()`.

**When a parameter applies.** A setting that only matters sometimes says
so: a band's controls while the band is on, a shelf's gain but not a cut's,
a free rate unless synced.

```cpp
Param on = toggle("Band On", true);
Param shape = choice("Shape", {"Bell", "Low Shelf", "Low Cut"}, 0).activeWhen(on);
Param gain = decibels("Gain", -24, 24, 0).activeWhen(on).activeUnless(shape, {"Low Cut"});
```

A number's conditions say a range, strictly: unison's detune and spread with
`.activeAbove(voices, 1)`, an LFO's rate with `.activeAbove(depth, 0)`, and
both together for a window.

Each call adds a condition and all must hold. A condition names a toggle, a
choice (its options by label or key) or a number declared above, and the
parameter it names must apply too: `gain` above needs no `.activeWhen(on)` of its own if
`shape`'s already has one, but saying so does no harm. At most 4 per
parameter. Hosts and agents see which parameters apply (the schema's
`"active": false`, described in its `active_when`), descriptions leave the
others out, and the editor dims their controls (the automatic one too). The audio code is the
script's: it still reads every value, and an inactive one keeps its value
for when it applies again.

**Repeating parameters.** When a plugin has matching bands, oscillators, LFOs
or pads, call `.repeat(name, key, group)` or
`.repeat(name, key, group, default)` on an earlier `Param` member of the same
plugin. The new parameter copies the original's kind, unit, range, curve,
choices and choice keys, smoothing, modulation (`modulated`, `polyModulated`,
`routeRange`), flags (`offAtMin`, `restarts`, `notAutomatable`, `meter`), roles
and `.help()` text. Its display name, non-empty patch key, group, CLAP ID
(hashed from the new key), default and activity conditions stay independent.
Omitting the fourth argument reuses the original default, while passing one sets
a new default checked against the copied range (`script.param.range`). Activity
conditions are never copied from the original, so attach each repeated
parameter's own conditions. Only activity conditions and `.withId()` may follow
`.repeat()`, and shared modifiers belong on the original parameter
(`script.param.repeat`).

```cpp
Param b1On = toggle("Band 1 On", true).in("Band 1").withKey("band1.on");
Param b1Shape = choice("Band 1 Shape", {"Bell", "Low Shelf", "Low Cut"}, 0)
                    .keys({"bell", "low_shelf", "low_cut"})
                    .in("Band 1")
                    .withKey("band1.shape")
                    .activeWhen(b1On)
                    .help("Filter shape for this band.");
Param b1Gain = decibels("Band 1 Gain", -24, 24, 0)
                   .smoothed(20)
                   .modulated()
                   .in("Band 1")
                   .withKey("band1.gain")
                   .activeUnless(b1Shape, {"Low Cut"})
                   .help("Boost or cut for bell and shelf shapes.");

// b2On overrides the default to false, and b2Shape overrides the default
// index to 1 ("Low Shelf") while copying options, keys and help.
// b2Gain reuses b1Gain's default (0 dB), range, smoothing, modulation and help.
// Each gets a fresh CLAP ID from its new key (or .withId() if overridden)
// and declares its own activity rules.
Param b2On = b1On.repeat("Band 2 On", "band2.on", "Band 2", false);
Param b2Shape = b1Shape.repeat("Band 2 Shape", "band2.shape", "Band 2", 1).activeWhen(b2On);
Param b2Gain = b1Gain.repeat("Band 2 Gain", "band2.gain", "Band 2")
                   .activeUnless(b2Shape, {"Low Cut"});
```

**Factory patches** are declared in the plugin struct, in patch values (a
percent as 30, though the audio code reads it as 0.3):

```cpp
void factoryPatches(Patches& p) {
    p.add("Flat").set(tilt, 0).set(pivot, 1000).set(output, 0);
    p.add("Warm").set(tilt, -3).set(pivot, 800).set(output, 0);
    p.add("Air").set(tilt, 3).set(pivot, 2500).set(output, -1);
}
```

Each patch is `p.add("Name")` and `.set(member, value)` calls with a
constant, a bool or a choice's key (`.set(shape, "soft")`), `.route()`
calls for its routes (see [modulation](dsp-modulation.md)), and `.file(sample, "factory:pad.flac")`
for a file member's factory file (see [files](dsp-runtime.md#files)); a parameter left out takes its
default. Nothing else belongs here (no loops or locals), and
the compiler checks names, ranges and choices.

**Keys and IDs.** A parameter's patch key is its member's name in
snake_case (`lowCut` is `low_cut`), and its CLAP id is a hash of the key.
Renaming a member changes both, and sessions that saved the old one lose
that value: give the new name `.withKey("old_key")` to keep it. A choice's
options have keys too, each its label in snake_case (`"Low Pass"` is
`low_pass`, and a label that starts with a digit gains a `p`: `"12 dB/oct"`
is `p12_db_oct`). Where labels make poor keys, name them: a unit before the
number, as the stock plugins do, `choice("Slope", {"12 dB/oct", "24 dB/oct"},
0).keys({"db12", "db24"})`. Patches may give a choice by key or by label. A member
cannot share its factory's name, as in C++ (`Param ratio = ratio(...)`
does not compile): write `Param slope = ratio("Ratio", 1, 20, 4).withKey("ratio")`.

Follow the stock plugins: physical units with sensible ranges, a name a
person would say ("Cutoff", not "Freq1"), a `.help()` line for each, `.in()`
groups once there are more than five or six, and `.smoothed()` on anything
that scales audio directly (levels, mix) so that moving it does not click.

## Parameters in a complete effect

```cpp
#include <supple/script.h>

// A tilt equaliser: highs up and lows down around a pivot, or the reverse.
struct Tilt : Effect {
    static constexpr Info info = {.name = "Tilt", .id = "com.example.tilt", .vendor = "Example"};

    Param tilt = decibels("Tilt", -6, 6, 0).help("Positive brightens: highs up, lows down.");
    Param pivot = frequency("Pivot", 200, 5000, 1000).help("Where the two shelves meet.");
    Param output = decibels("Output", -12, 12, 0).smoothed(20);

    Array<Biquad, 2> low, high;

    void update() {
        for (int c = 0; c < 2; ++c) {
            low[c].lowShelf(pivot, 0.707, -tilt * 0.5);
            high[c].highShelf(pivot, 0.707, tilt * 0.5);
        }
    }

    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) {
                double x = high[c].process(low[c].process(io[c][i]));
                io[c][i] = x * dbToGain(output.at(i));
            }
    }
};
```

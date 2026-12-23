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

**Groups.** Matching bands, oscillators, LFOs or pads are one struct of
parameters, several times over:

```cpp
#include <supple/script.h>

struct Band {
    Param on = toggle("On", true).defaults({1, 1, 0});
    Param shape = choice("Shape", {"Bell", "Low Shelf", "Low Cut"}, 0).activeWhen(on);
    Param freq = frequency("Frequency", 20, 20000, 1000)
                     .defaults({120, 1000, 6000})
                     .activeWhen(on)
                     .help("The band's centre or corner.");
    Param gain = decibels("Gain", -24, 24, 0)
                     .smoothed(20)
                     .activeWhen(on)
                     .activeUnless(shape, {"Low Cut"})
                     .help("Boost or cut of the bell and the shelf.");
};

struct Bands : Effect {
    static constexpr Info info = {.name = "Bands", .id = "com.example.bands"};
    Group<Band, 3> bands = group("Band");
    Array<Array<Biquad, 2>, 3> filters;

    void tune(const Band& band, Array<Biquad, 2>& pair) {
        for (Biquad& f : pair) {
            if (band.shape.index() == 0) f.peak(band.freq, 0.7, band.gain);
            if (band.shape.index() == 1) f.lowShelf(band.freq, 0.7, band.gain);
            if (band.shape.index() == 2) f.highpass(band.freq, 0.7);
        }
    }
    void update() {
        for (int k = 0; k < bands.size(); ++k) tune(bands[k], filters[k]);
    }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i)
                for (int k = 0; k < bands.size(); ++k)
                    if (bands[k].on) io[c][i] = filters[k][c].process(io[c][i]);
    }
    void factoryPatches(Patches& p) {
        p.add("Open").set(bands[1].gain, -3).set(bands[2].on, true).set(bands[2].gain, 4);
    }
};
```

`bands[2].gain` is a parameter like any other: "Band 3 Gain" in the section
"Band 3", with the patch key `band3.gain`. The key takes the group's name in
snake_case, the number from 1 and the member's name; `group("Oscillator",
"osc")` gives another stem (`osc1.level`), and `.withKey("cutoff")` in the
struct another last part. `.in("Fine")` there is a section within the
element's: "Band 3/Fine". `.defaults({...})` gives each element its own
default, in order: one for each.

A group has 1 to 64 elements. Its struct holds only parameters, and functions
that read them. Conditions name parameters of the same element. Pass an
element on as a `const Band&`; it cannot be copied. In `process()` and
`update()` the index may be any `int`, and one outside the group reads
zeros and counts as an out-of-range access. In declarations and factory
patches it is a constant.

One parameter many times needs no struct: `Params<8> steps =
semitones("Step", -24, 24, 0);` is "Step 1" to "Step 8", with the keys
`steps_1` to `steps_8` (see [declaration arrays](modules.md#declaration-arrays)).

`.repeat(name, key, group[, default])` on an earlier parameter declares one
more like it, with its own name, key, section and conditions. It copies the
rest, so only conditions and `.withId()` may follow it. Use it when the
copies differ too much for a group.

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
default. You can continue a patch on a new statement. For example,
`p.add("Warm"); p.set(tilt, -3); p.set(pivot, 800);` builds one patch.
The next `p.add()` starts a new one. Only these declarations are allowed.
The compiler checks names, ranges, choices and repeated assignments across
all statements in a patch.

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

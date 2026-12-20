# DSP modulation sources and routes

A plugin's modulators are its own code; where their values go is the
patch's. A **source** is a member the script sets, and the patch's
**routes** connect sources to parameters, each with an amount:

```cpp
Param cutoff = frequency("Cutoff", 200, 16000, 3000).polyModulated();
Source lfo = voiceSource("LFO").help("A sine for each note, from its start.");
// in process(), every 16 frames of a voice:
lfo.set(v, sin(twoPi * phase));
filter.lowpass(cutoff.forVoice(v), 0.707);  // the cutoff with its routes, now
```

```json
"routes": {"lfo>cutoff": {"amount": "+1.5 oct"}, "velocity>cutoff": {"amount": 1}}
```

| Declaration | A source |
|---|---|
| `Source s = source("Macro 1")` | One value for the whole plugin; `s.set(x)` |
| `Source s = voiceSource("LFO 1")` | An instrument's: a value per voice, `s.set(v, x)` (or `s.set(x)` for every voice) |
| `.unipolar()` | Its values are 0..1 (an envelope); otherwise -1..1 (an LFO). Values are kept to the range |
| `.help("...")`, `.withKey("lfo1")` | As a parameter's; the routes name a source by its key (the member's name in snake_case) |

At most 32. `s.get(v)` reads one back. An instrument also has these sources
of its own, which the script never sets: `velocity`, `key` (-1 at key 0, 0 at
middle C, 1 at key 120: an amount of 5 oct tracks a cutoff an octave per
octave), `random` (new for each note), `pressure` and `slide` (the note's
pressure and brightness expressions) per voice, and `modwheel`, `breath`,
`expression` (CC 11), `aftertouch` and `pitchbend` for all voices.

MIDI polyphonic key pressure reaches both `voicePressure(v)` and the
`pressure` source. A value of 127 gives 1 on all voices already sounding
on that port, channel and key. New notes start at zero. For a keyboard
that sends one pressure value for the whole chord, route `aftertouch`.

Routes move a parameter marked `.modulated()` (from global sources) or, in
an instrument, `.polyModulated()` (from any source). The audio code reads
the moved value where it uses it: `p.forVoice(v)` for a voice, `p.routed(i)`
at frame `i` otherwise. Each is the parameter's value plus each route's
amount times its source's value (and its `via` source's), from the values
the sources hold at that moment, kept to the parameter's range (or its
`.routeRange()`). So set a source before reading what it moves, and read
moved values as often as they should move: per frame, or every few frames
of a voice. Nothing is read at a fixed rate for you, and `value()` and
`at(i)` never include routes.

An amount is in the parameter's unit at the source's full value: dB for a
level, semitones or cents for a pitch, percent for a percent; a frequency's
is in octaves. A patch may write it with a unit that converts (`"12 st"` for
an octave, `"50 ct"`). A route through a second source, `{"amount": 0.2,
"via": "modwheel"}`, scales by that source too: vibrato under the mod wheel.
A source with a value per voice cannot move a global parameter. At most 64
routes. Factory patches route too, by key:
`p.add("Wah").set(cutoff, 900).route("lfo>cutoff", 1.5).route("velocity>cutoff", 1)`,
and `.route("lfo>pitch", 0.2, "modwheel")` through a second source.

The schema lists the sources (`"sources"`) and, for each parameter routes
move, the unit of its amounts and whether a voice's sources reach it
(`"route"`); routes are saved with the plugin and its presets, and a
plugin's description in prose ends with them. In the editor they are a list
(the automatic editor's, or `e.routes(...)` in a script's own): a menu for
a route's source, parameter and via source, and its amount a bar to drag,
turn with the wheel or type into after a double click.

# Rack patch integration fixtures

End-to-end rack patching and generative composition fixtures exercised by
`host/engine/tests/test_rack_recipes.cpp`.

## Recipes

<!-- host/engine/tests/test_rack_recipes.cpp patches every JSON block here as printed. -->

Each is tested as printed (it is run and probed). Each starts from
`rack.add {track}`; the Out is then `mo_1`. Pass the block to `rack.patch`
with `"rack"` added.

**A subtractive voice** (the `rack.patch` above): Notes plays a saw through
a low-pass filter that tracks the keyboard and opens with the envelope.
Probe `amp.out` with `notes: "voice v; 1: [C3 E3 G3]:h [D3 F3 A3]:h"`:
it reports the chord's pitch and the envelope's sweep.

**Generative bells**: the song's sixteenths through a Euclidean rhythm
clock a shift register; its melody, quantized to C minor, pings a low-pass
gate into a delay and a reverb.

```json
{"modules": {"clock": {"type": "transport"},
             "rhythm": {"type": "euclid", "params": {"steps": 16, "pulses": 7}},
             "melody": {"type": "turing", "params": {"flip": 15, "scale": 2}},
             "key": {"type": "quantizer", "params": {"scale": "minor"}},
             "osc": {"type": "vco"}, "gate": {"type": "lpg"},
             "echo": {"type": "delay"}, "room": {"type": "reverb", "params": {"mix": 25}}},
 "cables": [["clock.clock", "rhythm.clock"], ["rhythm.gate", "melody.clock"],
            ["melody.out", "key.pitch"], ["key.out", "osc.pitch"],
            ["osc.triangle", "gate.in"], ["rhythm.gate", "gate.ping"],
            ["gate.out", "echo.in_l"], ["echo.out_l", "room.in_l"], ["echo.out_r", "room.in_r"],
            ["room.out_l", "mo_1.l"], ["room.out_r", "mo_1.r"]]}
```

Then lower the Out: `module.set {module: "mo_1", params: {level: -9}}`.
`flip` sets how often the melody changes (0 locks a loop, 50 is random);
`pulses` the density. Probe `key.out` to see the notes it visits.

**A plug-in in a rack**: an instrument played by Notes, its output through
a filter an LFO sweeps.

```json
{"modules": {"keys": {"type": "notes"}, "synth": {"plugin": "com.suppleaudio.marram"},
             "sweep": {"type": "lfo", "params": {"rate": 0.5}},
             "filt": {"type": "filter", "params": {"cutoff": 800}}},
 "cables": [["keys.pitch", "synth.pitch"], ["keys.gate", "synth.gate"],
            ["keys.velocity", "synth.velocity"], ["synth.out_l", "filt.in"],
            ["sweep.out", "filt.cutoff", 2], ["filt.low", "mo_1.l"]]}
```

**A rack as an effect**: a frequency shifter swirled by a slow LFO into a
long delay, fed by a send from another track.

```json
{"modules": {"space": {"type": "in"}, "shift": {"type": "shift"},
             "echo": {"type": "delay", "params": {"feedback": 70, "mix": 100}},
             "drift": {"type": "lfo", "params": {"rate": 0.2}}},
 "cables": [["space.l", "shift.in"], ["shift.up", "echo.in_l"],
            ["drift.out", "shift.shift", 5],
            ["echo.out_l", "mo_1.l"], ["echo.out_r", "mo_1.r"]]}
```

Then `route.add {from: "tr_2", to: "<space's id>"}`.

**Polyrhythmic drums**: four drums on Polyrhythm's lanes, 4 against 3
against 5 against 7 in a bar; Hits accents the kick and hat where lanes
meet.

```json
{"modules": {"lanes": {"type": "polyrhythm", "params": {"width": 10}},
             "kick": {"type": "drum", "params": {"model": "kick", "level": -6}},
             "clap": {"type": "drum", "params": {"model": "clap", "level": -6}},
             "rim": {"type": "drum", "params": {"model": "rimshot", "level": -9}},
             "hat": {"type": "drum", "params": {"model": "closed_hat", "level": -10}},
             "mix": {"type": "mixer", "params": {"pan_3": -45, "pan_4": 45, "master": -6}}},
 "cables": [["lanes.gate_1", "kick.trigger"], ["lanes.gate_2", "clap.trigger"],
            ["lanes.gate_3", "rim.trigger"], ["lanes.gate_4", "hat.trigger"],
            ["lanes.hits", "kick.accent"], ["lanes.hits", "hat.accent"],
            ["kick.out", "mix.in_1"], ["clap.out", "mix.in_2"], ["rim.out", "mix.in_3"],
            ["hat.out", "mix.in_4"], ["mix.left", "mo_1.l"], ["mix.right", "mo_1.r"]]}
```

Probed for 4 s: `lanes.any` 32 starts (16 a bar), `mix.left` peak −7 dB.
`count_1`…`count_4` set the lanes; `span` stretches them over 2 or 4 bars.

**An evolving melody**: an L-system tune in D dorian, looped every two bars
(`loop` 16 symbols), plucked through a low-pass gate into a dotted-eighth
delay; a slow drift cabled into `move_b` makes each pass a variation.

```json
{"modules": {"tune": {"type": "lsystem", "params": {"depth": 6, "loop": 16, "rest": "c",
                                                      "scale": "dorian", "root": "d", "octave": -1}},
             "wander": {"type": "drift", "params": {"rate": 0.2, "voices": 1}},
             "osc": {"type": "vco"}, "gate": {"type": "lpg", "params": {"decay": 180}},
             "amp": {"type": "vca", "params": {"level": -12}},
             "echo": {"type": "delay", "params": {"sync": "n8d"}},
             "room": {"type": "reverb", "params": {"mix": 25}}},
 "cables": [["tune.pitch", "osc.pitch"], ["osc.triangle", "gate.in"], ["tune.gate", "gate.ping"],
            ["wander.out", "tune.move_b", 3], ["gate.out", "amp.in"], ["amp.out", "echo.in_l"],
            ["echo.out_l", "room.in_l"], ["echo.out_r", "room.in_r"],
            ["room.out_l", "mo_1.l"], ["room.out_r", "mo_1.r"]]}
```

Probed for 10 s: `tune.start` 3, ten notes from A2 to C4 that change from
pass to pass (without the drift cable each pass repeats), `room.out_l`
peak −3 dB. `depth` and the `rule_` knobs grow other strings.

**A modulation web**: Matrix mixes a Lorenz attractor (A), a looping
Stages gesture (B) and a four-bar ramp (C) into a low drone's filter,
pulse width, level and reverb mix; D, unpatched, adds offsets.

```json
{"modules": {"storm": {"type": "chaos", "params": {"rate": 0.2}},
             "gesture": {"type": "stages", "params": {"mode": "loop", "speed": 0.5}},
             "sweep": {"type": "polyrhythm", "params": {"span": "bars_4", "count_1": 1}},
             "web": {"type": "matrix", "params": {"a_to_1": 50, "c_to_1": 80, "b_to_2": 60, "d_to_2": -30,
                                                  "b_to_3": 40, "d_to_3": 60, "a_to_4": 50}},
             "osc": {"type": "vco", "params": {"coarse": -24}},
             "filt": {"type": "filter", "params": {"cutoff": 250, "resonance": 55}},
             "amp": {"type": "vca", "params": {"level": -12}}, "room": {"type": "reverb"}},
 "cables": [["storm.x", "web.a"], ["gesture.out", "web.b"], ["sweep.ramp_1", "web.c"],
            ["web.out_1", "filt.fm"], ["web.out_2", "osc.pulse_width", 40],
            ["web.out_3", "amp.cv"], ["web.out_4", "room.mix", 30],
            ["osc.pulse", "filt.in"], ["filt.low", "amp.in"], ["amp.out", "room.in_l"],
            ["room.out_l", "mo_1.l"], ["room.out_r", "mo_1.r"]]}
```

Probed for 10 s: `web.out_2` ±0.3 at the gesture's 0.5 Hz, `web.out_3`
0.6 to 1, `filt.low` C2, `room.out_l` peak −8 dB. Turn `a_to_1`…`d_to_4`
to reroute; below 0 inverts.

**A song that writes itself**: Changes plays chords in D dorian under a
pad; Phrase writes calls and answers, fitted to each chord by Fit; Counter
plays a bass line against them; Form's sections open the pad's filter
with their energy and ask Phrase for a new call at each change.

```json
{"modules": {"song": {"type": "form", "params": {"bars": "bars_4"}},
             "prog": {"type": "changes", "params": {"key": "d", "mode": "dorian", "octave": -1}},
             "tune": {"type": "phrase", "params": {"key": "d", "mode": "dorian", "renew": 0}},
             "snap": {"type": "fit"}, "low": {"type": "counter", "params": {"key": "d", "mode": "dorian"}},
             "lead": {"type": "vco"}, "pluck": {"type": "lpg"},
             "bass": {"type": "vco", "params": {"coarse": -12}}, "thump": {"type": "lpg"},
             "pad": {"type": "vco"}, "dark": {"type": "filter", "params": {"cutoff": 300}},
             "mix": {"type": "mixer", "params": {"level_3": -12, "master": -9}}},
 "cables": [["prog.chord", "snap.chord"], ["tune.pitch", "snap.pitch"], ["song.change", "tune.write"],
            ["snap.out", "lead.pitch"], ["lead.triangle", "pluck.in"], ["tune.gate", "pluck.ping"],
            ["snap.out", "low.lead"], ["tune.gate", "low.lead_gate"],
            ["low.pitch", "bass.pitch"], ["bass.triangle", "thump.in"], ["low.gate", "thump.ping"],
            ["prog.chord", "pad.pitch"], ["pad.saw", "dark.in"], ["song.energy", "dark.cutoff", 4],
            ["pluck.out", "mix.in_1"], ["thump.out", "mix.in_2"], ["dark.low", "mix.in_3"],
            ["mix.left", "mo_1.l"], ["mix.right", "mo_1.r"]]}
```

Probed for 10 s: `snap.out` only the chords' tones, `low.interval` 3 to
16 semitones below the lead, `song.edge` then `song.a` (intro, verse),
`mix.left` peak −4 dB. Form's position is the song's bar, so a probe
`from_beat` lands in the right section; `plan` and `bars` reshape it.

## Compose with a rack

A rack can write the parts and leave the playing to instruments: it
generates notes, you probe them, `rack.capture` prints them to MIDI items,
you edit those like any MIDI, and plug-ins play them. The rack makes no
sound of its own here; its outputs are notes.

<!-- host/engine/tests/test_rack_recipes.cpp runs every json block below, named by the command
     after its fence, in order on a fresh project (the fx step when the stock plug-ins are built)
     and checks the notes it captures. -->

The worked example writes a 28-bar song in D dorian: Form lays out the
sections (an intro, verses, choruses, a bridge, an outro) and asks Phrase for
a new call at each change; Phrase writes the lead; Counter a bass line
against it; Changes the chords; Rhythm the drums, busier as Form's energy
rises, with Groove's accents; Layers arranges them by the same energy. Each
step is one call, as printed, on an empty project.

**1. A rack and a channel for each part.** The rack's own channel (`tr_1`)
stays silent.

```json batch
{"steps": [{"command": "rack.add", "args": {"name": "Writer"}},
           {"command": "track.add", "args": {"name": "Lead"}},
           {"command": "track.add", "args": {"name": "Bass"}},
           {"command": "track.add", "args": {"name": "Chords"}},
           {"command": "track.add", "args": {"name": "Drums"}}]}
```

**2. Generate.** A drum part is one poly pitch and one poly gate: Scale's
three offsets are the drums' keys in octaves from C4 (−2 is C2, 36, a kick;
−1.8333 D2, 38, a snare; −1.5 F♯2, 42, a closed hat: Drumlin's and General
MIDI's), merged by one Poly beside Rhythm's three gates merged by another.
Groove gives those gates a backbeat's velocities. Layers passes each
part's gates from the energy its Enter names: the chords always, the drums
from the intro's second bar, the bass from the verses and the lead in the
verses and choruses, so the bridge is instrumental and the outro thins out.

```json rack.patch
{"rack": "rk_1",
 "modules": {"song": {"type": "form", "params": {"bars": "bars_4", "loop": false}},
             "prog": {"type": "changes", "params": {"key": "d", "mode": "dorian", "octave": -1}},
             "tune": {"type": "phrase", "params": {"key": "d", "mode": "dorian"}},
             "low": {"type": "counter", "params": {"key": "d", "mode": "dorian"}},
             "beat": {"type": "rhythm", "params": {"y": 0}},
             "feel": {"type": "groove", "params": {"feel": "backbeat", "human": 20}},
             "parts": {"type": "layers", "params": {"enter_1": 0, "enter_2": 30, "enter_3": 40, "enter_4": 50}},
             "drum_keys": {"type": "scale", "params": {"offset_1": -2, "offset_2": -1.8333, "offset_3": -1.5}},
             "keys": {"type": "poly"}, "hits": {"type": "poly"}},
 "cables": [["song.change", "tune.write"], ["tune.pitch", "low.lead"], ["tune.gate", "low.lead_gate"],
            ["song.energy", "beat.y", 100], ["song.energy", "parts.level"],
            ["drum_keys.out_1", "keys.merge_1"], ["drum_keys.out_2", "keys.merge_2"],
            ["drum_keys.out_3", "keys.merge_3"],
            ["beat.kick", "hits.merge_1"], ["beat.snare", "hits.merge_2"], ["beat.hat", "hits.merge_3"],
            ["hits.merged", "feel.gate"], ["beat.accent", "feel.accent"],
            ["prog.gate", "parts.gate_1"], ["feel.out", "parts.gate_2"],
            ["low.gate", "parts.gate_3"], ["tune.gate", "parts.gate_4"]]}
```

It returns the ids by name: `song` `mo_2`, `prog` `mo_3`, `tune` `mo_4`,
`low` `mo_5`, `beat` `mo_6`, `feel` `mo_7`, `parts` `mo_8`, `drum_keys`
`mo_9`, `keys` `mo_10`, `hits` `mo_11`. Probe, capture and `module.set` take ids, so use the ones your
call returned; in another project they differ.

**3. Probe** the parts before printing them: the notes each visits, the
interval between lead and bass, the drums' velocities, how many parts play.

```json rack.probe
{"rack": "rk_1", "seconds": 10, "ports": ["mo_4.pitch", "mo_5.interval", "mo_3.chord", "mo_7.velocity", "mo_8.count"]}
```

`mo_4.pitch` visits D dorian's notes from A3 to G4, `mo_5.interval` stays
3 to 16 semitones below (−1.33 to −0.25 octaves), the chord has 3 voices,
`mo_7.velocity` moves between the weak and strong steps, and `mo_8.count`
rises from one part to four as the intro becomes the first verse.
To change a part, `module.set` its module and probe again: `prog`'s
`change` redraws chords, `tune`'s `density` and `contrast` reshape the
phrases, `low`'s `motion` and `hold` the bass.

**4. Capture** each part for the whole song (28 bars, 112 beats), on
sixteenths, through Layers so each part plays only where it is arranged.
Phrase's Accent gives the lead its velocities and Groove the drums'.
Quantize snaps Groove's small timing moves to the grid and keeps its
velocities; leave it off a part to keep its swing and lay-back.

```json batch
{"steps": [
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_4.pitch", "gate": "mo_8.out_4", "velocity": "mo_4.accent",
                                       "track": "tr_2", "beats": 112, "quantize": 0.25, "name": "Lead"}},
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_5.pitch", "gate": "mo_8.out_3",
                                       "track": "tr_3", "beats": 112, "quantize": 0.25, "name": "Bass"}},
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_3.chord", "gate": "mo_8.out_1",
                                       "track": "tr_4", "beats": 112, "quantize": 0.25, "name": "Chords"}},
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_10.merged", "gate": "mo_8.out_2", "velocity": "mo_7.velocity",
                                       "track": "tr_5", "beats": 112, "quantize": 0.25, "name": "Drums"}}]}
```

The items are `it_1` to `it_4`: the lead in the verses and choruses, the
bass from the first verse, 28 chords of three, and the drums from the
intro's second bar, going from kick and hat to a backbeat in the verses and
sixteenth hats in the choruses. Each capture renders the project again, so
a long song takes a few seconds a part. `midi.get {item}` reads a part as
notation.

**5. Edit.** The progression loops, so the song stops on its third chord;
end it on the home chord instead. `midi.notes {item: "it_3"}` lists the
chords' notes by start: the last three, 81 to 83, are the last bar's.

```json midi.edit
{"item": "it_3", "ops": [{"op": "remove", "notes": [81, 82, 83]},
                         {"op": "add", "pitch": 50, "start": 108, "length": 4},
                         {"op": "add", "pitch": 53, "start": 108, "length": 4},
                         {"op": "add", "pitch": 57, "start": 108, "length": 4}]}
```

Edit freely from here: `move` a note, `velocity` an accent, `quantize`
with `strength`, or `midi.write` a bar of notation over the item. The
rack is unchanged; capture again to start over.

**6. Play** the parts through instruments: Marram's factory sounds for
the lead, bass and chords, Drumlin for the drums.

```json batch
{"steps": [
  {"command": "fx.add", "args": {"track": "tr_2", "plugin": "com.suppleaudio.marram"}, "as": "lead"},
  {"command": "fx.preset.load", "args": {"fx": "${lead.fx}", "name": "Vowel Lead"}},
  {"command": "fx.add", "args": {"track": "tr_3", "plugin": "com.suppleaudio.marram"}, "as": "bass"},
  {"command": "fx.preset.load", "args": {"fx": "${bass.fx}", "name": "Pluck Bass"}},
  {"command": "fx.add", "args": {"track": "tr_4", "plugin": "com.suppleaudio.marram"}, "as": "pad"},
  {"command": "fx.preset.load", "args": {"fx": "${pad.fx}", "name": "Dune Pad"}},
  {"command": "fx.add", "args": {"track": "tr_5", "plugin": "com.suppleaudio.drumlin"}}]}
```

Then mix and render as for any song (`guides/mixing.md`). To hear the
patch itself while you shape it, cable voices into the Out as in the
recipes, then remove them before you capture, or keep the rack as one
more part.


# From a pulse to a score

These patches use the same modules, knobs and cables as the rack window. Try
one by hand, or send its JSON to `rack.patch`. The last section prints an
arrangement to ordinary MIDI items. The engine tests run the examples from
this page.

## Recipes

Start each recipe in a new project. Run `rack.add` with `{"name":"Workshop"}`.
The first rack is `rk_1` and its Out is `mo_1`. Press Play for the rhythm and
melody examples. A number on a cable to a knob is its depth in that
knob's units, in octaves for frequency. Unpatched clocks here follow the
song. See [the rack manual](manual.md) for the window.

**A bell for each opening** uses a necklace of thirteen steps against the
bar. Voice Pool gives each mallet its own pitch until the plate has rung
out. Turn Drift to zero to fix the pattern. Drag the point on the plate
and listen to the two pickups, panned apart on Four Faders.

```json
{"rack": "rk_1", "modules": {
  "ring": {"type": "necklace", "params": {"steps": 13, "hits": 5, "drift": 1}},
  "walk": {"type": "walk"}, "scale": {"type": "keyring", "preset": "Major pentatonic"},
  "pool": {"type": "allocator", "params": {"voices": 5, "length": 160}},
  "bell": {"type": "plates", "params": {"tune": 7, "decay": 2600}},
  "mix": {"type": "desk", "params": {"master": -4, "pan_1": -100, "pan_2": 100}}},
 "cables": [["ring.gate", "walk.clock"], ["walk.pitch", "scale.in"],
   ["scale.pitch", "pool.note"], ["walk.gate", "pool.clock"], ["ring.velocity", "pool.level"],
   ["pool.pitch", "bell.pitch"], ["pool.gate", "bell.strike"], ["pool.velocity", "bell.velocity"],
   ["bell.out", "mix.in_1"], ["bell.far", "mix.in_2"],
   ["mix.left", "mo_1.l"], ["mix.right", "mo_1.r"]]}
```

**A plug-in with a moving mouth** plays the Sundog instrument from the
rack's Notes input. Choose a bright sound and play a chord. Drag in
Vowel Plane while the slow oscillator changes the opening.

```json
{"rack": "rk_1", "modules": {
  "keys": {"type": "notes"}, "voice": {"plugin": "com.suppleaudio.sundog"},
  "sweep": {"type": "lfo", "params": {"rate": 0.5}}, "mouth": {"type": "vowelbank"}},
 "cables": [["keys.pitch", "voice.pitch"], ["keys.gate", "voice.gate"],
   ["keys.velocity", "voice.velocity"], ["voice.out_l", "mouth.in"],
   ["sweep.out", "mouth.open", 39], ["mouth.out", "mo_1.l"]]}
```

**A guitar pedal** starts with a coupling capacitor. The op amp raises
the level until the diodes conduct. Send a guitar track to the In module.
Change the capacitor or resistance to set how much bass reaches the drive
stage. Move Skew away from centre to break the symmetry.

```json
{"rack": "rk_1", "modules": {
  "jack": {"type": "in"}, "cap": {"type": "capacitor", "params": {"resistance": 100, "capacitance": 22}},
  "push": {"type": "opamp", "params": {"gain": 15, "slew": 24}},
  "clip": {"type": "diode", "params": {"skew": 18, "trim": -12}},
  "tone": {"type": "tilt", "params": {"tilt": -5, "pivot": 1400}}},
 "cables": [["jack.l", "cap.in"], ["cap.ac", "push.in"], ["push.out", "clip.in"],
   ["clip.out", "tone.in"], ["tone.out", "mo_1.l"]]}
```

**Polyrhythmic drums** play four, three, five and seven equal divisions
of the same bar. The four hands meet on the downbeat. Kit Writer combines
their attacks into three cables for note capture and has a separate Any
pulse for the sixteen distinct starts per bar.

```json
{"rack": "rk_1", "modules": {
  "left": {"type": "ratios", "params": {"count_a": 4, "beats_a": 4, "count_b": 3, "beats_b": 4}},
  "right": {"type": "ratios", "params": {"count_a": 5, "beats_a": 4, "count_b": 7, "beats_b": 4}},
  "lanes": {"type": "kit"}, "bass": {"type": "impact"},
  "rim": {"type": "membrane", "preset": "Rim"},
  "wood": {"type": "impact", "preset": "Taut knock"},
  "hat": {"type": "strike", "preset": "Wire brush", "params": {"decay": 72}},
  "mix": {"type": "desk", "params": {"level_2": -4, "level_3": -8, "level_4": -9, "master": -7}}},
 "cables": [["left.tick_a", "bass.trigger"], ["left.tick_b", "rim.strike"],
   ["right.tick_a", "wood.trigger"], ["right.tick_b", "hat.trigger"],
   ["left.tick_a", "lanes.hit_1"], ["left.tick_b", "lanes.hit_2"],
   ["right.tick_a", "lanes.hit_3"], ["right.tick_b", "lanes.hit_4"],
   ["bass.out", "mix.in_1"], ["rim.out", "mix.in_2"],
   ["wood.out", "mix.in_3"], ["hat.out", "mix.in_4"],
   ["mix.left", "mo_1.l"], ["mix.right", "mo_1.r"]]}
```

**An evolving melody** returns to the same four anchors every two bars.
Seedbed varies the notes between them. Try reducing Detail, then raise
Layers to stretch the phrase. Key Ring keeps the new notes in D Dorian.

```json
{"rack": "rk_1", "modules": {
  "tune": {"type": "seedbed", "params": {"a": 2, "b": 9, "c": 5, "d": 0,
    "layers": 2, "detail": 100, "limit": false, "bend": 7}},
  "key": {"type": "keyring", "preset": "Dorian in D"},
  "string": {"type": "wire", "preset": "Nylon"},
  "trim": {"type": "vca", "params": {"level": -6}}},
 "cables": [["tune.pitch", "key.in"], ["tune.gate", "key.strike"],
   ["key.pitch", "string.pitch"], ["key.gate", "string.pluck"],
   ["tune.velocity", "string.velocity"], ["string.out", "trim.in"], ["trim.out", "mo_1.l"]]}
```

**A modulation web** starts a continuous drone. Pin Matrix sends a little
chaos and the opposite of a slow wave to the filter. Scale & Offset sets the centre
of the pulse width sweep. The same wave opens
and closes the amplifier around a standing level. Flip a pin's sign to
reverse the motion in just one destination.

```json
{"rack": "rk_1", "modules": {
  "motion": {"type": "chaosfield", "params": {"rate": 2, "glide": 460}},
  "slow": {"type": "lfo", "params": {"rate": 0.5}},
  "trim": {"type": "affine", "params": {"gain_a": 50, "bias_b": 0.61}},
  "web": {"type": "crosspoint", "params": {"a1": 27, "b1": -57, "b3": 25}},
  "osc": {"type": "vco", "params": {"coarse": -12}},
  "tone": {"type": "filter", "params": {"cutoff": 730}},
  "amp": {"type": "vca", "params": {"response": "linear", "level": -11}}},
 "cables": [["motion.x", "web.row_a"], ["slow.out", "web.row_b"], ["web.out_2", "trim.a"], ["web.out_3", "trim.b"],
   ["web.out_1", "tone.cutoff", 2], ["trim.out_a", "osc.pulse_width", 38],
   ["trim.out_b", "amp.cv"], ["osc.pulse", "tone.in"], ["tone.low", "amp.in"], ["amp.out", "mo_1.l"]]}
```

**A song that writes itself** answers a four-note theme in a lower
register. Voice Pool holds the pitch of each reply as the lead moves on.
The first three bars stay close to the theme. In the next two
bars the upper voice opens and the answer stretches its rhythm. Edit the
cards to change the order of the variations.

```json
{"rack": "rk_1", "modules": {
  "song": {"type": "cue", "params": {"length": 2, "bars_1": 3, "bars_2": 2}},
  "book": {"type": "motifs"}, "low": {"type": "transpose", "params": {"octave": -1}},
  "steps": {"type": "necklace", "params": {"hits": 5}}, "lead": {"type": "wire"},
  "echo": {"type": "allocator", "params": {"voices": 3, "length": 250}},
  "answer": {"type": "plates", "params": {"stiff": 14, "decay": 740}},
  "mix": {"type": "desk", "params": {"master": -2, "pan_1": -18, "pan_2": 18}}},
 "cables": [["book.pitch", "lead.pitch"], ["book.gate", "lead.pluck"],
   ["book.velocity", "lead.velocity"], ["song.b", "lead.tone", 0.9],
   ["book.theme", "low.in"], ["steps.gate", "low.strike"], ["song.b", "steps.hits", -2],
   ["low.pitch", "echo.note"], ["low.gate", "echo.clock"], ["steps.velocity", "echo.level"],
   ["echo.pitch", "answer.pitch"], ["echo.gate", "answer.strike"], ["echo.velocity", "answer.velocity"],
   ["lead.out", "mix.in_1"], ["answer.out", "mix.in_2"],
   ["mix.left", "mo_1.l"], ["mix.right", "mo_1.r"]]}
```

## Compose with a rack

Start a fresh project for *Second Wind*, a 28-bar piece in D Dorian.
Use the default 4/4 meter at 120 BPM. The rhythm section, the harmony and
the tune share one score. Changing a scene edits the orchestration without
rewriting the notes. Each block below names a command and supplies its
arguments.

**1. Reserve the players.** The rack owns the first track. Four empty
tracks will hold the captures.

```json batch
{"steps": [{"command": "rack.add", "args": {"name": "Writer"}},
           {"command": "track.add", "args": {"name": "Lead"}},
           {"command": "track.add", "args": {"name": "Bass"}},
           {"command": "track.add", "args": {"name": "Chords"}},
           {"command": "track.add", "args": {"name": "Drums"}}]}
```

**2. Write the parts.** Each row of Cast is a set of invitations.
A starts with just the chords. B adds drums. C opens the whole band.
D drops the lead for the bridge at bars 19–22. A second Cue Sheet
adds hat strokes in the choruses at bars 7–10 and 23–26.

Seedbed fills in four notes. Key Ring tunes them and shares its scale
with Degree Stack and Contrary. Contrary remembers the line and answers
two notes back, reflecting it around the opening note. The independent
eighth-note clock keeps the bass going through rests. One long gate per
bar plays a chord from Motif Book. Kit Writer gives each percussion
voice a pitch, a gate and its own varying velocity. Keys 48, 50 and 52
play the kick, snare and closed hat in Tin Parade.

```json rack.patch
{"rack": "rk_1", "modules": {
  "song": {"type": "cue", "params": {
    "scene_1": "a", "scene_2": "b", "scene_3": "c", "scene_4": "c",
    "scene_5": "c", "scene_6": "d", "scene_7": "c", "scene_8": "c",
    "bars_1": 1, "bars_2": 1, "bars_3": 4, "bars_4": 4,
    "bars_5": 8, "bars_6": 4, "bars_7": 4, "bars_8": 2}},
  "prog": {"type": "degrees", "params": {"voices": 3, "stride": 2}},
  "tune": {"type": "seedbed", "params": {"a": 2, "b": 7, "c": 5, "d": 0,
    "bend": 3, "limit": false, "pages": 7, "detail": 81}},
  "low": {"type": "transpose", "params": {"octave": -1}},
  "beat": {"type": "pulsebank", "params": {"steps": 2, "width": 60}},
  "feel": {"type": "kit", "params": {"key_a": 48, "key_b": 50, "key_c": 52,
    "vary": 18, "time": 64, "level_3": 51}},
  "parts": {"type": "cast"},
  "roots": {"type": "motifs", "params": {"one": -10, "two": -5, "three": -12,
    "four": -7, "length": 2, "card_2": "back"}},
  "keys": {"type": "keyring", "preset": "Dorian in D"},
  "answer": {"type": "contrary", "params": {"first_note": true, "lag": 2, "reach": 66}},
  "kick": {"type": "necklace", "params": {"hits": 4}},
  "snare": {"type": "necklace", "params": {"hits": 2, "turn": 4}},
  "hat": {"type": "necklace", "params": {"hits": 4}},
  "bars": {"type": "gatehold", "params": {"duration": 1840}},
  "lift": {"type": "cue", "params": {"length": 6,
    "scene_1": "a", "scene_2": "b", "scene_3": "a", "scene_4": "c",
    "scene_5": "b", "scene_6": "a", "bars_1": 6, "bars_2": 4,
    "bars_3": 8, "bars_4": 4, "bars_5": 4, "bars_6": 2}}},
 "cables": [
   ["song.scene", "parts.select"], ["song.first", "tune.reset"], ["beat.gate", "tune.clock"],
   ["tune.pitch", "keys.in"], ["tune.gate", "keys.strike"], ["tune.velocity", "keys.touch"],
   ["keys.pitch", "answer.in"], ["keys.gate", "answer.strike"], ["keys.scale", "answer.scale"],
   ["keys.velocity", "answer.touch"], ["beat.gate", "answer.clock"],
   ["answer.pitch", "low.in"], ["answer.gate", "low.strike"], ["answer.velocity", "low.touch"],
   ["beat.down", "bars.gate"], ["bars.out", "roots.clock"], ["roots.pitch", "prog.in"],
   ["roots.gate", "prog.strike"], ["roots.velocity", "prog.touch"], ["keys.scale", "prog.scale"],
   ["kick.gate", "feel.hit_1"], ["snare.gate", "feel.hit_2"], ["hat.gate", "feel.hit_3"],
   ["song.c", "hat.hits", 3], ["lift.b", "hat.hits", 6], ["beat.beat", "feel.accent"],
   ["prog.gate", "parts.part_1"], ["feel.gate", "parts.part_2"],
   ["low.gate", "parts.part_3"], ["keys.gate", "parts.part_4"]]}
```

**3. Check the score.** These are the module IDs in a fresh session.
Use the IDs returned by `rack.patch` if you already have a rack.
Check the melody, the octave drop, the three-voice chord cable, the
drum velocities and the fraction of invited players. The last reading
should reach one as the full band enters.

```json rack.probe
{"rack": "rk_1", "seconds": 10, "ports": ["mo_10.pitch", "mo_5.interval", "mo_3.pitch", "mo_7.velocity", "mo_8.count"]}
```

**4. Print the parts.** Each capture uses a pitch and a velocity from
one player and the corresponding gate from Cast. They all start at
beat zero. The clock keeps running under the rests. Each part hears
the same performance because the rack starts with the same project seed.

```json batch
{"steps": [
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_10.pitch", "gate": "mo_8.play_4",
    "velocity": "mo_10.velocity", "track": "tr_2", "beats": 112, "quantize": 0.25, "link": true, "name": "Lead"}},
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_5.pitch", "gate": "mo_8.play_3",
    "velocity": "mo_5.velocity", "track": "tr_3", "beats": 112, "quantize": 0.25, "link": true, "name": "Bass"}},
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_3.pitch", "gate": "mo_8.play_1",
    "velocity": "mo_3.velocity", "track": "tr_4", "beats": 112, "quantize": 0.25, "link": true, "name": "Chords"}},
  {"command": "rack.capture", "args": {"rack": "rk_1", "pitch": "mo_7.pitch", "gate": "mo_8.play_2",
    "velocity": "mo_7.velocity", "track": "tr_5", "beats": 112, "quantize": 0.25, "link": true, "name": "Drums"}}]}
```

**5. Give it an ending.** Keep the generated first 27 bars and replace
the last chord with a full bar of D, F and A.

```json midi.edit
{"item": "it_3", "ops": [{"op": "remove", "notes": [81, 82, 83]},
                         {"op": "add", "pitch": 50, "start": 108, "length": 4},
                         {"op": "add", "pitch": 53, "start": 108, "length": 4},
                         {"op": "add", "pitch": 57, "start": 108, "length": 4}]}
```

**6. Play the score.** Put Felt & Nickel on the melody and Tar Bass on
the answer. Ink Wash holds the chords slightly to the right. Tin Parade
plays the three drum keys set above. The Writer rack is silent.

```json batch
{"steps": [
  {"command": "rack.add", "args": {"track": "tr_2", "name": "Felt & Nickel"}},
  {"command": "rack.preset.load", "args": {"rack": "rk_2", "name": "Felt & Nickel"}},
  {"command": "track.set", "args": {"track": "tr_2", "volume_db": 1, "pan": -10}},
  {"command": "rack.add", "args": {"track": "tr_3", "name": "Tar Bass"}},
  {"command": "rack.preset.load", "args": {"rack": "rk_3", "name": "Tar Bass"}},
  {"command": "track.set", "args": {"track": "tr_3", "volume_db": -8}},
  {"command": "rack.add", "args": {"track": "tr_4", "name": "Ink Wash"}},
  {"command": "rack.preset.load", "args": {"rack": "rk_4", "name": "Ink Wash"}},
  {"command": "track.set", "args": {"track": "tr_4", "volume_db": -4, "pan": 14}},
  {"command": "rack.add", "args": {"track": "tr_5", "name": "Tin Parade"}},
  {"command": "rack.preset.load", "args": {"rack": "rk_5", "name": "Tin Parade"}},
  {"command": "track.set", "args": {"track": "tr_5", "volume_db": 5}}]}
```

Try changing the four anchors in Tune (Seedbed). Right-click Tune in
Writer, choose **Capture notes to track…**, then **Linked captures…**.
Refresh just the lead to play it against the old bass answer, then
refresh the bass to hear how Contrary responds. The chord take is
marked as edited because of the last bar.

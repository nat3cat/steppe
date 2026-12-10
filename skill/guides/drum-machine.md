# Drumlin: the acoustic drum kit

Drumlin (`com.suppleaudio.drumlin`) is Steppe's drum kit: an acoustic
stave-shell kit and its cymbals, synthesized with no samples, as a stereo
pair over the kit hears it. A kick with a hard and a round beater, two
snares with wires that go on and off, four toms, a hi-hat with a
continuous pedal, two rides, three crashes, two chinas, a splash, an accent
bell and a cowbell. Each piece goes on ringing: strokes add up, a hand or
the pedal stops a cymbal, the wires buzz under the kick, and no two
strokes are quite alike. The exact keys, units and ranges are in
`plugin_describe` / `fx_describe`; this guide says what they do. For a kit
from your own samples, use Pollard (`guides/drum-sampler.md`).

Up to 0.7.3 Drumlin was a drum machine with sixteen pads. Its `padN.*`
parameters are gone and a patch that names one is refused
(`params.unknown_key`); see Troubleshooting for a project saved with it.

## Which note plays what (and remapping)

Call `fx_describe {"fx": "<id>"}` (or `plugin_describe` in the sandbox) to
read the instance's live `note_names` array — each entry gives the exact
currently mapped MIDI `key` (0–127), `note` (C4 = 60, usable in `midi_write`
as `n<key>` or `<note>`), and articulation `name`. Always check `note_names`
on an existing session in case the user remapped pieces.

By default, the kit sits on General MIDI's drum keys (the notation's drum
names `kick`, `snare`, `hat`, …) plus extended articulations and chokes on
keys 21–34 (`n25`, `n26`, …). Every articulation can be remapped to any MIDI
key `0`–`127` or disabled (`-1`) via its `map_*` parameter in the `MIDI Map`
group (`fx_patch_merge` or the editor's `MAP` tab):

| default | param key | notation | plays |
|---:|---|---|---|
| 36 | `map_kick` | `kick` | Kick, hard beater |
| 35 | `map_kick_round` | `kick2` | Kick, round beater (softer, rounder) |
| 38 | `map_snare` | `snare` | Snare 1 |
| 40 | `map_snare2` | `snare2` | Snare 2 (deeper and drier) |
| 37 | `map_snare_stick` | `rim` | Snare 1 cross-stick |
| 25 | `map_snare_ghost` | `n25` | Snare 1 ghost note |
| 28 | `map_snare2_ghost` | `n28` | Snare 2 ghost note |
| 27 (39) | `map_snare_off` | `n27`, `clap` | Snare 1 with its wires off (39 is GM alias while at 27) |
| 29 | `map_snare2_off` | `n29` | Snare 2 with its wires off |
| 42 | `map_hat_closed` | `hat` | Hi-hat closed |
| 26 | `map_hat_half` | `n26` | Hi-hat half open (as far as `hat_half_open` says) |
| 46 | `map_hat_open` | `ohat` | Hi-hat open |
| 44 | `map_hat_chick` | `pedal` | Hi-hat foot chick (closes it) |
| 24 | `map_hat_splash` | `n24` | Hi-hat foot splash (opens it) |
| 54 | `map_hat_tip` | `tamb` | A light tip on the hi-hat, wherever its pedal is |
| 41 (43) | `map_tom_floor` | `tom_floor`, `n43` | Floor tom (43 is GM alias while at 41) |
| 45 | `map_tom_low` | `tom_low` | Low tom |
| 47 (48) | `map_tom_mid` | `tom_mid`, `n48` | Mid tom (48 is GM alias while at 47) |
| 50 | `map_tom_high` | `tom_high` | High tom |
| 49 | `map_crash1` | `crash` | Crash 1 |
| 57 | `map_crash2` | `crash2` | Crash 2 |
| 32 | `map_crash3` | `n32` | Crash 3 |
| 55 | `map_splash` | `splash` | Splash |
| 52 | `map_china1` | `china` | China 1 |
| 33 | `map_china2` | `n33` | China 2 |
| 51 | `map_ride` | `ride` | Bright ride, bow |
| 53 | `map_ride_bell` | `ride_bell` | Bright ride, bell |
| 59 | `map_ride2` | `n59` | Dark ride, bow |
| 30 | `map_ride2_bell` | `n30` | Dark ride, bell |
| 31 | `map_ride2_edge` | `n31` | Dark ride, crashed on its edge |
| 34 | `map_bell` | `n34` | Accent bell |
| 56 | `map_cowbell` | `cowbell` | Cowbell |
| 21 | `map_choke_ride` | `n21` | A hand on both rides: stops them |
| 22 | `map_choke_crash` | `n22` | A hand on the crashes, the splash and the accent bell |
| 23 | `map_choke_china` | `n23` | A hand on both chinas |

Every other key is silent (`shaker`, `clave`, `cabasa`, 58, 60 and up at defaults).
Note lengths do not matter: drums play out.

## Playing it like a drummer

- **Velocity is tone as well as level.** Every piece was fitted at up to
  four strengths, and a soft stroke has a soft stroke's sound. Use the
  range: backbeats at `vel 100`–`120`, hats at `vel 50`–`90` with accents,
  ghost notes soft. One velocity for everything sounds like a machine.
- **Ghost notes** (25, 28) keep the snare's softest tone at any velocity,
  so velocity only sets how loud they are. Put them between backbeats at
  `vel 30`–`60`.
- **The hi-hat is one cymbal pair with a pedal.** A closed stroke (42) or
  the foot (44) after an open one (46) cuts it off as a foot does: write
  `ohat` then `hat` or `pedal` an eighth later for the classic open-close.
  Key 26 opens it part-way; `hat_half_open` says how far (0 % nearly
  closed and tight, 100 % open), and a ringing half-open hat follows that
  parameter, so automating it or moving the mod wheel (the factory patches
  route it) opens and closes the hat under the sticks.
- **Choke a cymbal** with its hand key a moment after the stroke: `crash`
  then `n22` a sixteenth or an eighth later. A harder hand stops it faster.
  The next stroke on that cymbal rings freely again.
- **Wires off**: keys 27, 29 and 39 play a snare without its wires for
  single strokes; for a whole part set `snare_wires` (and `snare2_wires`)
  to 0, which makes every snare key wires-off (the Wires Off Tribal patch).
- Flams and rolls are strokes close together; the drum adds them up, so
  there is no machine-gun restart.

## Factory patches

Load one with `exec {"command": "fx.preset.load", "args": {"fx": "fx_1",
"name": "Tight Funk Kit"}}` (in the sandbox `preset_load {instance, name,
source: "factory"}`), then `fx_patch_get {fx, changed_only: true}` to see
what it sets.

| Patch | What it is |
|---|---|
| Studio Stave Kit | The defaults: the measured kit in its studio |
| Dry Close Booth | A small dead booth, narrower, shorter toms and crashes |
| Tight Funk Kit | A short hard kick, a tight high snare, tight hats, Punch |
| Open Live Room | A bigger live room, longer kick and toms, more buzz between the drums |
| Wires Off Tribal | Both snares' wires off, low bending toms, a soft stick, live room |
| Soft Jazz Kit | Soft stick and beater, a higher open kick, loose wires, a washy ride, a wide dynamic range |
| Heavy Rock Punch | A hard low kick, a low long snare, blooming crashes, less range, Punch and Glue |
| Deep Vintage Thud | Everything tuned down and short, darker, a little Glue |
| Low-Tuned Ballad Hall | Low long snares and toms in a hall |
| Separate Outs | Kick, snares, toms, hi-hat, rides, crashes and percussion on `out1` to `out7` |

Every one routes the mod wheel to `hat_half_open` (+55 % at a full wheel).

## Parameters

```json
{"params": {"kick_beater": 80, "kick_decay": 70, "snare_tune": 2,
            "snare_wire_tension": 70, "hat_tightness": 75, "stick": 60,
            "space": "booth", "punch": 30}}
```

Each group has a Tune (st, ±12), a Decay (%, 25–200, 100 as measured), a
Level (dB, −60 to +12; off at the minimum) and an Output (`main`, `out1` …
`out8`).

**Kick** (`kick_tune`, `kick_decay`, `kick_level`, `kick_pan`,
`kick_output`)

- **Beater** (`kick_beater`, %, 50 as measured): soft and round to hard
  and clicky. Key 35 is the round beater's own recording, key 36 the hard
  one's; Beater moves both.

**Snare** (`snare_tune`, `snare_decay`, `snare_level`, `snare_pan`,
`snare_output`; Tune, Decay, Pan and Output are both snares')

- **Wires** (`snare_wires`, %, 0–200): how much wire there is in snare 1's
  sound; 0 throws them off. `snare2_wires` is snare 2's.
- **Wire Tension** (`snare_wire_tension`, %): loose and long to tight,
  short and bright, for both snares. Inactive with `snare_wires` at 0.
- **Snare 2** (`snare2_tune` against Snare Tune, `snare2_level`).

**Toms** (`toms_tune`, `toms_decay`, `toms_level`, `toms_output`)

- **Spread** (`toms_spread`, %, 50–150): the intervals between the four;
  more puts the floor tom lower and the high tom higher.
- **Bend** (`toms_bend`, %, 0–200): how far the pitch falls after a hard
  stroke. 0 is a steady note, 200 a deep dive.
- **Width** (`toms_width`, %, 0–150): how far apart they sit; the floor
  tom is on the right as the drummer sees it.

**Hi-Hat** (`hat_tune`, `hat_decay`, `hat_level`, `hat_pan`, `hat_output`)

- **Half Open** (`hat_half_open`, %, 45 by default): where the pedal
  stands for key 26. The one modulation target.
- **Tightness** (`hat_tightness`, %): the foot's pressure when closed;
  higher is shorter and drier.

**Ride** (`ride_tune`, `ride_decay`, `ride_level`, `ride_pan`,
`ride_output`; both rides)

- **Bell** (`ride_bell`, dB, ±12): the ping against the wash.
- **Wash** (`ride_wash`, %, 0–200): the bow's wash, the slow shimmer under
  the ping that repeated strokes build up.

**Crash** (`crash_tune`, `crash_decay`, `crash_output`: crashes, chinas
and splash)

- **Bloom** (`crash_bloom`, %, 0–200): how long the wash takes to swell
  after the stroke.
- **Levels**: `crash_level` (the crashes and the splash), `china_level`.
- **Width** (`crash_width`, %, 0–150): how far around the kit they sit.

**Perc** (`perc_tune`, `perc_decay`, `perc_level`, `perc_pan`,
`perc_output`): the accent bell and the cowbell.

**Kit**

- **Humanize** (`humanize`, %, 0–200): how much one stroke differs from
  the next in level, tone, decay and (for drums) pitch; 100 % is what the
  recorded drummer's strokes did; at 0 % equal strokes are alike but for
  their noise.
- **Dynamics** (`dynamics`, %, 0–200): how much quieter a soft stroke is.
  Lower for a dense mix (the tone still changes with velocity), higher for
  jazz.
- **Stick** (`stick`, %, 50 as measured): soft to hard, for everything but
  the kick.
- **Sympathetic** (`sympathetic`, %, 0–200): the wires' buzz and the
  drums' answer when another drum is struck. 0 for a clean, gated kit.

**Space**

- **Space** (`space`: `studio`, `booth`, `live_room`, `hall`, `dry`): the
  measured studio (about 0.3 s), a small dead booth, a live room (0.9 s), a
  hall (2.2 s), or no room, for the mix's own reverb.
- **Mix** (`space_mix`, %, 0–150) and **Decay** (`space_decay`, %,
  50–200). Inactive with `dry`.
- **Width** (`width`, %, 0–150): 0 % is mono, 100 % as recorded.

**Bus**

- **Tone** (`tone`, dB, ±6): a tilt, darker or brighter.
- **Punch** (`punch`, %): lifts the attacks, up to 6 dB.
- **Glue** (`glue`, %): a bus compressor, up to 3:1.
- **Output** (`output`, dB, −36 to +12): every output's level; a gentle
  limit bends what is above −1 dBFS.

A route in a patch:

```json
{"routes": {"modwheel>hat_half_open": {"amount": "+55 %"}}}
```

## Separate outputs

Each group's `*_output` moves it from the main mix to an extra stereo
output, for its own track, EQ and compressor:

```json
{"params": {"kick_output": "out1", "snare_output": "out2",
            "toms_output": "out3", "hat_output": "out4"}}
```

An extra output is dry and misses the bus's Tone, Punch and Glue. The room
stays on the main output, so with `space` not `dry` the main output still
carries the moved pieces' room: keep it as the kit's room track, or choose
`dry`. These are the overhead pair's sound of each piece, not close
microphones: the kick is as an overhead hears it, so give it its own
output and some low end if the song wants a close kick.

## Recipes

- **Rock:** Heavy Rock Punch; kick and snare hard (`vel 110`+), `crash` on
  the ones, and `n22` to choke a crash before a stop.
- **Funk:** Tight Funk Kit; sixteenths on `hat` with accents, ghost notes
  on `n25` at `vel 35`–`50`, `ohat` on an offbeat closed by the next `hat`.
- **Jazz:** Soft Jazz Kit; `ride` with `ride_bell` accents, `pedal` on two
  and four, `kick2` feathered at `vel 30`–`50`.
- **Toms and no wires:** Wires Off Tribal; patterns across `tom_floor`,
  `tom_low`, `tom_mid`, `tom_high` and `snare`.
- **In a busy mix:** `dynamics` 70, `punch` 40, `glue` 30, `space` `booth`
  or `dry`, and the kick on its own output.

## Measuring it

Render a stroke or a bar and `analyze`: velocity moves both the peak and
`centroid_hz` (a piece's hardest layer is 11 to 26 dB over its softest);
the open hat rings over 3 s alone and under 1 s when a closed stroke
follows; wires on raise the snare's `centroid_hz` by half again or more;
Tune +7 st raises a tom's `note` by a fifth; the room shows in the tail and
in `correlation`, and Width 0 % gives a correlation of 1. With Humanize
above 0 two renders of one part are identical (the variation is the same
every time), but two equal strokes in it differ.

## Troubleshooting

- **A project saved with the old drum machine is silent** and the plan
  warns `the patch was rejected by the plugin`: the saved patch names the
  old `padN.*` parameters. `fx_describe`, `fx_patch_get` and
  `fx_patch_merge` fail on that instance too. Remove it and add Drumlin
  again (`fx.remove`, then `fx_add`); the part plays the kit at its
  defaults.
- Silence on a note: it is not in the table (58, 60 and up, the three hand
  keys), or its group's Level is at the minimum.
- A piece missing from the main mix: its `*_output` is an extra one.
- A cymbal cut short: a hand key (21 to 23) followed it, or for the
  hi-hat a closed stroke or the pedal did.
- Key 26 sounds closed or fully open: `hat_half_open` is near 0 or 100 %,
  or the mod wheel is moving it.
- No wires on the snare: `snare_wires` is 0, or the part uses 27, 29 or 39.
- The kick is too quiet: it is an overhead's kick. Raise `kick_level`,
  harden `kick_beater`, add `punch`, or mix it on its own output.
- Too roomy or too dead: `space` and `space_mix`; `dry` leaves the room to
  the mix.
- Every stroke the same: `humanize` is 0, or every note has one velocity.

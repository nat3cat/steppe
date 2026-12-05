# Larch: the antique upright piano

Larch (`com.suppleaudio.larch`) is Steppe's antique upright piano: an old
honky-tonk saloon upright (88 keys, A0 to C8, MIDI 21 to 108) synthesized
from physics, with no samples, 32 voices. Each note is a bank of stiff-string
partials; the lowest six sound once per unison string, a few cents apart, so
the strings beat against each other as a tired upright's do. The hammer and
keybed knock, a sympathetic harp, a coincident stereo pair at the player's
head and a small saloon (or a closer parlor) surround it. The exact keys,
units and ranges are in `plugin_describe` / `fx_describe`; this guide says
what they do.

## Playing it

Write it as a piano: stride and ragtime left hands (octaves and tenths
against mid-range chords), barrelhouse blues, waltzes, parlor songs.
Velocity matters twice: louder (about 35 dB from `vel 10` to `vel 127`)
and brighter, so vary it through a part (`vel 55` to `vel 110`) rather
than using one level. The sustain pedal (CC 64) holds the dampers off and
opens the sympathetic harp; keys above F#6 have no dampers and ring on
whatever you do. A key struck again while it rings chokes its old note
quickly, as a real hammer does. Notes outside A0–C8 still play, voiced as
the end keys are.

The detuning is the instrument: unisons beat slowly in the bass and fast in
the treble, and the tuning sags in the low bass and runs flat in the upper
treble against the tenor, exactly as measured. For a cleaner piano lower
Honky-Tonk and Age rather than fighting it with EQ.

## Factory patches

| Patch | What it is |
|---|---|
| Saloon Upright | The defaults: the measured piano in its saloon |
| Small Parlor | The same piano in a closer, smaller, drier room |
| Barroom Ragtime | Honky-Tonk 155 %, a harder hammer, brighter, more knock |
| Dusty Waltz | A slow wobble, soft and dark, a longer room, more sympathetic ring |
| Ghostly Attic | Strong wobble, wild unisons, a big dark wash of room |
| Mellow Felt | Soft hammers, darker, little knock, tamer unisons, in the parlor |
| Tack Piano | The hardest hammer, bright, loud knock, wide unisons, tight dampers |
| Tuned Parlor | Freshly tuned (Age 10 %, Honky-Tonk 18 %) in the parlor |
| Dry Studio Upright | No room, milder tuning and unisons: for the mix's own reverb |
| Mono Honky-Tonk | The parlor in mono, wide unisons, a harder hammer |

## Parameters

```json
{"params": {"honky_tonk": 150, "hammer": 70, "tone": 2, "space": "parlor", "space_mix": 80}}
```

**Piano**

- **Hammer** (`hammer`, %, 50 the measured piano): the felt. Lower is soft
  and round with a longer contact, higher hard and bright with a sharper
  knock.
- **Tone** (`tone`, dB, ±6): a tilt around 1 kHz for each new note; positive
  lifts the upper partials, negative darkens them.
- **Knock** (`knock`, %, 0–200): the hammer, key and keybed's wooden knock,
  100 % as measured. It is loudest in the top two octaves.
- **Damper** (`damper`, %, 50 the measured piano): how fast a released key
  falls silent: 0 % tight, 100 % old and leaky.
- **Sympathetic** (`sympathetic`, %, 30 by default): the undamped bass
  strings ringing along while two or more notes ring undamped (pedalled
  chords); nothing happens with single notes or with the dampers down.

**Character**

- **Honky-Tonk** (`honky_tonk`, %, 0–200): how far each key's unison
  strings stray from each other. 0 % is in tune (one string per note),
  100 % the measured saloon piano, 200 % a wild barroom piano.
- **Age** (`age`, %, 100 by default): the measured tuning (sagging bass,
  per-key drift of about 10 cents), stiffer strings and the jangle of the
  A#5–A#6 strings. 0 % is a freshly tuned upright with a mild modern
  stretch.
- **Wobble** (`wobble`, %, 0 by default): a slow, dreamy pitch wander and
  flutter, as of a worn recording; exactly nothing at 0 %.

**Space**

- **Space** (`space`: `saloon`, `parlor`, `dry`): the measured saloon (a
  short, bright room heard from the player's seat); a closer, smaller
  parlor, drier and narrower, played at the same loudness; or no room.
- **Space Mix** (`space_mix`, %, 0–150): the room against the piano, 100 %
  as measured. Inactive with `dry`.
- **Space Decay** (`space_decay`, %, 50–200): how long the room rings.
  Inactive with `dry`.
- **Width** (`width`, %, 0–150): the microphones' stereo width; 0 % is mono
  (the left and right sum to the same piano), 150 % wider than measured.
- **Volume** (`volume`, dB, −48 to +12; off at the minimum). At 0 dB the
  piano's own peaks bend softly below full scale.

## Recipes

- **Saloon stride:** start from Barroom Ragtime; play the left hand at
  `vel 90`–`100`, the right a little softer; `space_mix` 120.
- **Old record:** `wobble` 45, `tone` −3, `width` 40, `space` `parlor`;
  then a lo-fi EQ on the track if you want the band-limited sound.
- **In a dense mix:** Dry Studio Upright, `tone` +1.5, `width` 70; add the
  mix's own reverb. Lower `sympathetic` if pedalled chords cloud it.
- **Barely out of tune:** `honky_tonk` 35, `age` 40: still an upright,
  without the saloon's sourness.

## The editor

The editor is the piano standing against crimson-and-gold damask
wallpaper. On the walnut lid sit a brass plaque (on the left: the name and
a warm output meter at rest, or the name and value of the control under
the pointer, or the key and velocity being played) and a lit candle (on
the right), whose glow on the wallpaper swells as the room rings. The
upright's front has three framed panels: `PIANO` (Hammer, Tone, Knock;
Damper and Sympathetic), `CHARACTER` (the LARCH nameplate over Age, the
larger Honky-Tonk knob and Wobble) and `SPACE` (the `SALOON` · `PARLOR` ·
`DRY` selector: click a pill; then Space Mix, Decay, Width and Volume;
Space Mix and Decay dim while Dry is chosen). Below the fallboard and the
red felt are all 88 aged-ivory keys: they light with candlelight while
they sound and play when clicked (harder towards the front; drag across
them for a glissando). Knobs drag up and down (Shift finely), turn with
the wheel and reset on a double click.

## Measuring it

Render held notes or a short phrase and `analyze`: the beating of the
unisons shows as spectral `flux` on a held note (it rises with
Honky-Tonk and is steady at 0 %); Hammer and Tone move `centroid_hz`; the
room shows in the tail's length after the last note and in `correlation`
(the parlor is more correlated than the saloon, Dry the most). Width 0 %
gives a correlation of 1.

## Troubleshooting

- Too sour or seasick: lower `honky_tonk` (and `age`); check `wobble` is 0.
- Muddy pedalled chords: lower `sympathetic`, or `space_decay`, or use
  `parlor`.
- High notes ring on after release: keys above F#6 have no dampers, as on
  a real piano.
- Thin or boxy: `space` `dry` removes the room's colour; the saloon's
  early reflections are part of the measured sound.
- Too quiet: a single note at velocity 100 peaks around −13 to −18 dBFS by
  design (level-matched to the other stock instruments); raise `volume` or
  play harder.

# Spruce: the modern concert grand piano

Spruce (`com.suppleaudio.spruce`) is Steppe's concert grand piano: a modern
concert grand (88 keys, A0 to C8, MIDI 21 to 108) synthesized from physics,
with no samples and no impulse responses, 32 voices. Each note is a bank of
stiff-string partials at the measured inharmonicity and stretch; the lowest
four sound once per unison string, a cent or two apart, so the strings beat
gently, and each partial dies in two stages (a fast prompt sound, then the
long aftersound). Felt hammers brighten with the strike across sixteen
measured strike strengths. The action's thump and the keys' release thud,
the undamped top strings' shimmer (duplex), a sympathetic harp under the
pedal, the lid, a spaced stereo pair close over the strings and a studio, a
concert hall or a close room surround it. The exact keys, units and ranges
are in `plugin_describe` / `fx_describe`; this guide says what they do.

## Playing it

Write it as a concert grand: open voicings across the keyboard, singing
melodies over pedalled accompaniment, octaves in the bass. Velocity matters
twice: louder (about 26 dB at C4 and 35 dB at C2 from `vel 8` to `vel 127`)
and brighter, as the felt's corner sweeps up more than four octaves, so
shape phrases with it (`vel 40` to `vel 115`) rather than using one level.
The sustain pedal (CC 64) holds the dampers off and opens the sympathetic
harp; keys from F6 up have no dampers and ring on whatever you do. A key
struck again while it rings chokes its old note quickly, as a real hammer
does. Notes outside A0–C8 still play, voiced as the end keys are.

## Factory patches

| Patch | What it is |
|---|---|
| Concert Grand | The defaults: the measured piano, lid open, in the studio |
| Intimate Felt | Soft hammers, a lower lid, darker, a quieter range, in the close room |
| Recital Hall | A little harder, a wider range, more ring, in the concert hall |
| Pop Bright | Hard hammers and Tone up, tighter dampers, close and present |
| Cinematic Wide | A big range, long dampers, lush unisons, wide, in a wet hall |
| Warm Lounge | Half lid, soft and dark, lusher unisons, a touch of drift |
| Close Studio | A little brighter, in the close room |
| Solo Ballad | Softer hammers, an expressive range, long dampers, in the hall |
| Vintage Detuned | Wide unisons, 300 % Character with its slow drift, a stretched tuning |
| Dry Grand | No room, no duplex, no harp: for the mix's own reverb |

## Parameters

```json
{"params": {"hammer": 65, "dynamics": 130, "lid": 80, "space": "hall", "space_mix": 110}}
```

**Piano**

- **Lid** (`lid`, %, 100 fully open as measured): lower is darker (a shelf
  above about 1.2–1.5 kHz down to −8 dB and a small dip at 650 Hz closed),
  narrower and with quieter early reflections.
- **Hammer** (`hammer`, %, 50 the measured concert voicing): the felt. It
  moves the brightening corner of every strike: lower is soft and intimate
  with a slower bloom, higher hard and bright with a snappier contact.
- **Dynamics** (`dynamics`, %, 0–200): the range from the softest strike to
  the hardest; 100 % as measured, 150 % an expressive concert range, 0 %
  every strike equally loud (still brighter when harder).
- **Tone** (`tone`, dB, ±6): a tilt around 800 Hz for each new note.
- **Damper** (`damper`, %, 40–200): how long the felt dampers take to
  silence a released key; 100 % as measured, 40 % tight, 200 % long.
- **Action** (`action`, %, 0–200): the hammer and keybed's thump at the
  strike and the key's thud as it comes up.

**Strings**

- **Unison** (`unison`, %, 0–250): how far each key's unison strings stray
  from each other; 0 % one pitch, 100 % the measured concert tuning, more a
  lusher chorus.
- **Sympathetic** (`sympathetic`, %, 50 by default): the open bass strings
  ringing along while two or more notes ring undamped (pedalled chords);
  nothing happens with single notes or with the dampers down.
- **Duplex** (`duplex`, %, 50 the measured piano): the undamped top
  strings' shimmer (sixteen resonances from 1.3 to 3.6 kHz) under every
  note.
- **Character** (`character`, %, 0–300): each key's own tuning scatter;
  0 % exact, 100 % the measured 1.8 cents, 300 % about 5.4 cents with a
  slow vintage drift (above 150 %).
- **Stretch** (`stretch`, %, 0–150): the tuning's stretch; 0 % equal
  temperament, 100 % the measured concert stretch (about −25 cents at A0
  and +17.5 at C7).

**Space**

- **Space** (`space`: `studio`, `hall`, `close`, `dry`): the measured studio
  (RT 0.8 s, 1.1 s at 125 Hz), a concert hall (about 2.2 s, reflections
  three times as far apart), a close and drier room (0.5 s), or no room.
- **Space Mix** (`space_mix`, %, 0–150): the room against the piano, 100 %
  as measured. Inactive with `dry`.
- **Space Decay** (`space_decay`, %, 50–200): how long the room rings.
  Inactive with `dry`.
- **Width** (`width`, %, 0–150): the pair's stereo width; 0 % is mono,
  150 % wider than measured.
- **Volume** (`volume`, dB, −48 to +12; off at the minimum). At 0 dB the
  piano's own peaks bend softly before a −6 dB output trim so pedalled
  chords stay well clear of full scale and sit at the same level as the
  other stock instruments.

## Recipes

- **Classical recital:** Recital Hall; `dynamics` 140; play the full range
  of velocities and pedal each harmony.
- **Pop ballad in a mix:** Pop Bright or Close Studio, `width` 80, then the
  mix's own compression; lower `sympathetic` if pedalled chords cloud it.
- **Film underscore:** Cinematic Wide, soft velocities (`vel 30`–`60`),
  long pedals, `space_decay` 140.
- **Softer, warmer piano:** `hammer` 25, `lid` 50, `tone` −2: still a grand,
  as if voiced for a small room.

## The editor

The editor is an open concert grand seen from the bench, against ivory
studio curtains. The raised lid stands on its stick over the gold plate,
the spruce soundboard and the strings; it lowers and shades the harp as
Lid comes down, and the strings glow champagne gold as the open strings
ring (Sympathetic, Duplex). The black music desk shows the name, the name
and value of the control under the pointer (or the key and velocity being
played; at rest the room and the lid) and a warm output meter. The ebony
deck below has three sections: `PIANO` (Lid, Hammer, Dynamics, Tone,
Damper, Action), `STRINGS` (Unison, Sympathetic, Duplex, Character,
Stretch) and `SPACE` (the `STUDIO` · `HALL` · `CLOSE` · `DRY` selector:
click a pill; then Space Mix, Decay, Width and Volume; Space Mix and Decay
dim while Dry is chosen). Below the fallboard and the crimson felt are all
88 keys, A0 to C8: they glow gold while they sound and play when clicked
(harder towards the front; drag across them for a glissando). Knobs drag
up and down (Shift finely), turn with the wheel and reset on a double
click.

## Measuring it

Render held notes or a short phrase and `analyze`: velocity moves both the
peak and `centroid_hz` (the hardest C4 is about 30 dB louder and nearly
twice as bright as the softest); Hammer and Lid move `centroid_hz`; the
unisons' beating shows as spectral `flux` on a held note (it rises with
Unison); Stretch shows in the treble's `note` (C7 about 25 cents higher at
150 % than at 0 %); the room shows in the tail after the last note and in
`correlation` (the close room is more correlated than the hall). Width 0 %
gives a correlation of 1.

## Troubleshooting

- Too dark or too bright: `hammer` first (it follows the strike), then
  `tone`, then `lid`.
- Muddy pedalled chords: lower `sympathetic`, `space_decay`, or use `close`.
- High notes ring on after release: keys from F6 up have no dampers, as on
  a real piano; `duplex` adds their shimmer to every note.
- Phasey in mono: a spaced pair's treble is barely correlated, as measured;
  lower `width` (or 0 % for mono).
- Too quiet: a single note at velocity 100 peaks around −16 to −20 dBFS by
  design (level-matched to the other stock instruments); raise `volume` or
  play harder.

# Alder: the electric piano

Alder (`com.suppleaudio.alder`) is Steppe's electric piano: a 73-key stage
tine piano (E1 to E7, MIDI 28 to 100) synthesized from physics, with no
samples, 32 voices. Each note is a decaying tine with its bell overtones,
seen through a magnetic pickup whose nonlinearity makes the whole tone: a
hard bass strike barks, the middle is round and woody, the treble nearly
pure. The exact keys, units and ranges are in `plugin_describe` /
`fx_describe`; this guide says what they do.

## Playing it

Velocity is the instrument's main control: a soft note is mellow, a hard
one bright and growling, the pickup alone giving about 22 dB from soft to
hard. Write parts with a spread of velocities (`vel 60` to `vel 115`), not
one level; chords voiced in the middle (C3 to C5) sound most like the
instrument. Notes outside E1–E7 still play, voiced as the end keys are.
The sustain pedal (CC 64) holds the dampers off.

## Factory patches

| Patch | What it is |
|---|---|
| 1977 Stage 73 | The defaults: the measured instrument, a light double, a touch of room |
| Stage Mono | No double, no room: the dry stage output |
| Studio Double | The recording's full width (100 %), mod wheel opens it further |
| Per-Note Swirl | Per-note vibrato at 0.75 Hz: each note pans on its own |
| Suitcase 73 | The twin-speaker cabinet's vibrato at 4.2 Hz, bass up, a little drive |
| Dyno Bright | Bell and treble up, less bark, wide: the 80s ballad sound |
| Neo-Soul Warm | Soft bark and bell, darker, a slow cabinet vibrato, more room |
| Bark & Grit | Tines near the pickups, preamp driven: rock and funk |
| Road-Worn 77 | Age 90 %: keys out of voicing and tune, a bit of drive, a cabinet vibrato |
| Glass Bell | Little bark, bell +12 dB, long decay, wide and roomy |

## Parameters

```json
{"params": {"bark": 70, "bell": 4, "treble": 3, "vibrato_mode": "suitcase", "vibrato_rate": 4.5}}
```

**Voicing**

- **Bark** (`bark`, %, 50 the measured instrument): how close the tines sit
  to their pickups. Lower is rounder and sweeter, higher a deeper growl on
  hard notes. Its effect grows with velocity.
- **Bell** (`bell`, dB, ±18): the inharmonic bell overtones of the attack,
  most audible in the middle and treble.
- **Hammer** (`hammer`, %, 0–200): the strike's noise, the harp's thump and
  knock, and the dampers' thud on release.
- **Decay** (`decay`, %, 30–200): how long the tines ring.
- **Damper** (`release`, %, 40–200): how fast a released key is silenced
  (0.5 s in the bass to 0.2 s in the treble at 100 %).
- **Age** (`age`, %, 35 by default): each key's own scatter of tuning,
  pickup, bell and decay. 0 % is a perfectly voiced instrument, 90 % a
  road-worn one. The same key always scatters the same way.
- **Dynamics** (`dynamics`, %, 25 by default): extra loudness for harder
  playing on top of the pickup's own. Raise it for an expressive solo part,
  lower it for comping that sits still in a mix.

**Preamp**

- **Bass Boost** (`bass`, dB, ±12): a low shelf at 160 Hz.
- **Treble** (`treble`, dB, ±12): a high shelf at 2.2 kHz.
- **Drive** (`drive`, %): preamp warmth up to overdrive, level-matched for
  soft playing, so it mostly changes hard notes.
- **Volume** (`volume`, dB, −48 to +12; off at the minimum).
- **Oversampling** (`oversampling`: `off`, `x2`; `off` by default): runs
  the tines, pickup and preamp at twice the session's rate, which removes
  the faint aliasing of hard bark and heavy drive (in the top octave, at
  44.1 or 48 kHz). The tone is otherwise the same. Off has no latency; 2x
  adds 1 sample and about 40 % more CPU. Changing it restarts the
  plugin (not automatable); nothing switches it on by itself, at any
  sample rate.

**Stereo**

- **Stereo Double** (`stereo_width`, %, 0–150, 50 by default): a slightly
  detuned copy of each note in the side signal only. 0 % is mono; the left
  and right always sum back to the mono piano, so it is mono-safe.
  Modulatable (the Studio Double patch routes the mod wheel to it).
- **Double Detune** (`detune`, ct, 0.5–12): how far the copy is detuned
  (inactive at Stereo Double 0 %).
- **Vibrato** (`vibrato_mode`: `off`, `per_note`, `suitcase`): a stereo pan
  from side to side. `per_note` restarts with each note; `suitcase` is one
  sweep for every note, as a twin-speaker cabinet does.
- **Vib Rate** (`vibrato_rate`, Hz, 0.2–10): 0.75 Hz per note as measured,
  3.5 to 5.5 Hz for a classic cabinet. **Vib Depth** (`vibrato_depth`, %).
  Both inactive while Vibrato is off.
- **Space** (`room`, %): a small studio room; 0 % is completely dry.

## Recipes

- **Warm ballad:** `bark` 30, `bell` −4, `treble` −3, `room` 25, Vibrato
  `suitcase` at 2.5 Hz, depth 35.
- **Funk / rock bark:** `bark` 80, `drive` 40, `hammer` 130, `stereo_width`
  20; play hard (`vel 105`+).
- **Bright 80s:** start from Dyno Bright; add `decay` 130 for pads.
- **Sits in a dense mix:** `bass` −3, `dynamics` 10, `stereo_width` 0 or a
  narrow double, `room` 0 (add the mix's own reverb instead).

## The editor

The editor is the instrument itself: a black lid, the aluminium name rail
with the preamp plate (Bass Boost, Volume, Treble, Drive, Dynamics, and the
`OVERSAMPLE` slide under `STAGE PIANO`: click it to switch between `OFF`
and `2×`), the Alder emblem over the six Voicing knobs, and the stereo and
vibrato plate (the pilot lamp, which glows with the vibrato's sweep, the
three-position Vibrato switch, Vib Rate, Vib Depth, Space, Double and
Detune); then the red felt and all 73 keys. Keys light while they sound
and play when clicked (harder towards the front; drag across them for a
glissando). Knobs drag up and down (Shift finely), turn with the wheel and
reset on a double click; the readout on the lid shows the value under the
pointer.

## Measuring it

Render a few held chords at two velocities and `analyze`: compare
`centroid_hz` (brightness) of soft and hard renders to see what Bark, Bell
and Drive did. Stereo Double and Vibrato show in the stereo `width` and
`correlation` (the double keeps the mono sum unchanged, so a mono
fold-down loses nothing).

## Troubleshooting

- A faint metallic haze on very hard bass notes with Bark or Drive high:
  set `oversampling` to `x2`.
- Too quiet: the soft strike's fundamental is about −36 dBFS by design
  (hard chords peak near 0 dBFS). Play harder or raise `volume`.
- Hard notes too loud against soft ones: lower `dynamics`, or add Drive.
- A wobble you did not ask for: Vibrato is on (`vibrato_mode`), or Age is
  high (its tuning scatter beats in chords).
- Mono and stereo sound alike: Stereo Double is 0 %, or the part is in
  the bass, where the double's 798 Hz high-pass leaves it nearly mono.

# Rowan: the electric bass

Rowan (`com.suppleaudio.rowan`) is Steppe's electric bass: a vintage
dual-pickup neck-through bass (four strings E1–G2, a 33.25-inch scale, a
single-coil pickup at the neck and one near the bridge) synthesized from
physics, with no samples, 16 voices. Each note is a plucked string read by
the two pickups where they sit, so each pickup's tone follows every fret;
the bridge pickup's magnet snarls on hard plucks. A tube preamp, a three-band
amp and a cabinet follow. The exact keys, units and ranges are in
`plugin_describe` / `fx_describe`; this guide says what they do.

## Playing it

Write bass parts where a bass plays them: E1 (MIDI 28) to about G3, with
the top of the G string reaching G4. Each note takes the string with the
lowest fret that reaches it, so an open E1, A1, D2 or G2 rings as an open
string. Velocity is the pluck's strength: soft notes are round and short of
clank, hard ones (`vel 100`+) bite, start a little sharp and settle, and
make the bridge pickup growl. Vary velocity through a line (`vel 70` to
`vel 115`) rather than one level. Note lengths matter: releasing a key
damps the string with the fretting hand, so staccato notes thump and held
ones sing.

Play Mode: Poly lets notes on different strings ring together; Mono plucks
every note on one string (each new note chokes the last); Legato slides
the string to the next held note as a hammer-on or pull-off, over Glide.
A glide keeps the level of wherever the string sounds, so a jump from high
up the neck to a low note strikes as loud as the low note does. A very
wide, very fast glide (two octaves in a few ms) arrives a little late, as
a real slide would.

## Factory patches

| Patch | What it is |
|---|---|
| Classic Dual | The defaults: both pickups, finger pluck, the vintage cap, direct |
| Split Stereo | Neck pickup left, bridge pickup right |
| Warm Thumb | A round thumb pluck (Pluck / Thumb 100 %) |
| Deep Neck Sub | Neck pickup, mostly thumb, tone down, 1x15, bass +4.5 dB |
| Palm Muted | Mute 80 %, mostly thumb, neck tone down, 1x15: the dead thump |
| Gnarly Clank | Clank and Growl up, a little drive, mids and treble up, 4x10 |
| Prog Lead | Both pickups, drive 48 %, growl and clank up, mid and treble +4, 4x10 |
| Overdrive Grind | Bridge pickup, cap off, drive 85 %, growl 180 %, 4x10 |
| Psych Fuzz | Both pickups, drive 72 %, a light mute, darker neck, 1x15 |
| Smooth Legato | Legato with 45 ms glide, half thumb, soft clank, 1x15 |

## Parameters

```json
{"params": {"pickup": "bridge", "style": 30, "growl": 140, "drive": 35, "cabinet": "cab_4x10"}}
```

**Pickups**

- **Pickup** (`pickup`: `neck`, `both`, `bridge`): the 3-way selector. The
  neck pickup is warm and full, the bridge pickup bright, nasal and
  growly; both together is the classic sound.
- **Neck Vol**, **Bridge Vol** (`neck_vol`, `bridge_vol`, %): each
  pickup's level; blending them with Pickup on `both` moves between the
  two characters.
- **Neck Tone**, **Bridge Tone** (`neck_tone`, `bridge_tone`, %): passive
  tone controls; 100 % is open, lower rolls the top off (the neck's to a
  dark 600 Hz, the bridge's resonance down and softer).
- **Vintage Cap** (`vintage_cap`, on by default): the bridge pickup's
  bass-cut capacitor, as measured; off gives the bridge pickup its full
  low end.
- **Output** (`output_mode`: `mono`, `stereo`): Split Stereo puts the neck
  pickup left and the bridge pickup right, as a dual output jack does.

**Playing**

- **Pluck / Thumb** (`style`, %): from a finger pluck (0 %) to a warm,
  round thumb (100 %), continuously.
- **Clank** (`clank`, %, 0–200, 100 the measured instrument): the frets'
  clank and a hard pluck's bite.
- **Growl** (`growl`, %, 0–200): the bridge pickup's magnetic snarl on hard
  plucks; 0 % is linear.
- **Mute** (`mute`, %): a palm on the strings at the bridge; 100 % is a
  dead thump gone in about 75 ms.
- **Sustain** (`decay`, %, 40–200): how long the strings ring.
- **Play Mode** (`play_mode`: `poly`, `mono`, `legato`) and **Glide**
  (`glide`, ms, 0–250; Mono and Legato only).

**Amp**

- **Drive** (`drive`, %): a tube preamp, level-matched: 0 % clean, 30–50 %
  a warm crunch, above 70 % heavy distortion with upper-mid grit.
- **Cabinet** (`cabinet`: `di`, `cab_4x10`, `cab_1x15`): direct, a tight
  punchy 4x10, or a deep warm 1x15.
- **Bass** (`bass`, dB, ±12, 80 Hz shelf), **Mid** (`mid`, dB, ±12,
  700 Hz), **Treble** (`treble`, dB, ±12, 2.5 kHz shelf).
- **Volume** (`volume`, dB, −48 to +12; off at the minimum).
- **Oversampling** (`oversampling`: `off`, `x2`; default `off`): runs the
  strings, pickups and preamp at twice the session's rate, for less
  aliasing on bright, driven sounds. It doubles the bass's CPU and adds one
  sample of latency (0 at Off); changing it restarts the plugin. It is
  never switched on by itself: leave it Off for live playing at small
  buffers, and try 2x for heavy Drive at 44.1 or 48 kHz.

## Recipes

- **Vintage soul thump:** `style` 85, `mute` 60, `neck_tone` 50, `cabinet`
  `cab_1x15`; play short, `vel 75`–`95`.
- **Pick-like punk drive:** `pickup` `bridge`, `clank` 150, `drive` 55,
  `mid` 4, `cabinet` `cab_4x10`; play eighths hard.
- **Melodic lead up the neck:** start from Prog Lead; `play_mode` `legato`,
  `glide` 30 for slides.
- **Sits under a dense mix:** `pickup` `both`, `bass` −2, `mid` 2,
  `drive` 15 (adds harmonics that survive small speakers).

## The editor

The editor is the bass itself, laid across a dark studio backdrop: the
sunburst body in cream binding, the chrome tailpiece, bridge and wide
bridge pickup, the white pickguard with the slotted neck pickup, the four
pickup knobs (Neck Vol, Bridge Vol, Neck Tone, Bridge Tone) and the 3-way
toggle (click BRIDGE, BOTH or NECK), the Vintage Cap and Output plates on
the lower bout (click to switch), the bound fretboard with its pearl
sharkfin inlays, and the headstock. An engaged pickup glows. Below, the
console holds Playing (Pluck / Thumb, Clank, Growl, Mute, Sustain, Play
Mode, Glide) and Bass Amp (Drive with its tube jewel, Cabinet, Bass, Mid,
Treble, Volume, and the OS pair, OFF and 2×, on its title rule).

The strings play: click a string over a fret to play that note (over the
body or past the nut, the open string), drag along the neck to move from
fret to fret, release to stop. Ringing strings blur and a pearl dot marks
where each is stopped. Knobs drag up and down (Shift finely), turn with
the wheel and reset on a double click; the readout at the top left shows
the value, string and note under the pointer, or both pickups' levels.

## Measuring it

Render a line at two velocities and `analyze`: `centroid_hz` shows what
Pickup, the tone controls, Growl and Drive did to brightness, and the
low-band share what Vintage Cap and Cabinet did to the bottom. Split
Stereo shows in `width` and `correlation` (the two pickups are similar
but not the same signal).

## Troubleshooting

- Thin or quiet low end: Pickup is on `bridge` with Vintage Cap on (the
  cap cuts the bridge pickup's lows by design). Use `both`, turn the cap
  off, or raise `bass`.
- Notes cut each other off: Play Mode is `mono` or `legato` (one string
  for every note); use `poly` for notes that ring together.
- Too much click on fast lines: lower `clank`, or move `style` towards
  the thumb.
- A note rings on when it should stop: raise `mute`, or shorten the note
  (a released key is damped).
- Dropouts when playing live: keep `oversampling` `off` (2x costs twice as
  much), and use fewer simultaneous notes in Poly at very small buffers.

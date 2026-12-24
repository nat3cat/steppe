# Flint

Flint is a stereo percussion instrument with six desks. Each note owns the motion of a struck
object. The next stroke of a roll meets a surface that is still moving. The instrument needs
no recordings, measured spectra or impulse responses at run time.

## What the score addresses

The pitch on a bar and in the host's note name is the **sounding** pitch. MIDI 60 is C4.
Pitch changes the keys that reach a bar on the two transposing desks. A written part and its
concert transposition excite the same body, down to the radiation pattern and the noise seed.

| Desk | Written keys | Sounding range | Special keys |
|---|---|---|---|
| Marimba | 36–96 | C2–C7 | |
| Xylophone | 55–96 | G4–C8 | Concert takes 67–108 |
| Glockenspiel | 55–84 | G5–C8 | Concert takes 79–108 |
| Tubular bells | 60–77 | C4–F5 | |
| Timpani | 36–60 | C2–C4 | 72–96 roll the same 25 notes |
| Section | 36 named pads | Unpitched | 39, 41, 48 and 55 roll |

These are the ranges the editor draws and the host can name. The pitched models extrapolate
outside them. Unassigned Section keys are silent. The names, pad order and key map live together
in [`plugins/flint/script/section.h`](../../plugins/flint/script/section.h). The two snare rolls
play with and without wires. The other two hold a suspended cymbal roll and a tambourine roll.

A muted bass drum or triangle stops the corresponding open stroke. Key 50 catches a sounding
clash or suspended cymbal, including a roll. Played alone it gives a short clash caught against
the body. A plate can still have waves in its delay lines after it has fallen silent. The catch
therefore checks recent output across both microphones before suppressing a new stroke.

The five kettles each have five pitch keys. Playing one sets the pitch for the next click on
that head. Shift plays its roll. This fingering belongs to the editor. The saved performance
uses ordinary note numbers. On each playing surface, a stroke lower down is stronger.

## Contact and release

The desk, transposition and choice of stroke belong to the note that started them. Changing
desk leaves ringing notes alone. Every new impact samples strength, hardness, position and
ring again. Pressure adds force and note brightness hardens the tip. A swell raises the force
of successive impacts. Fine tuning and pitch expression turn the poles of notes already in
flight. Damping acts when the host releases the voice, including after the sustain pedal lifts.

Roll Rate counts both hands together. The hands alternate sides, with a slowly varying
arm movement and smaller independent changes of aim, timing and force. A strong rebound
speeds up a loud timpani roll and brings the first two snare strokes closer together.
Set Variation to zero to keep the exact hand rate and make repeated strikes reproducible
in isolation. With Variation up, the seed also depends on note order. Neither the hands
nor the retuning ticks restart at host block boundaries.

### The snare

On the Section desk, hold D♯2 (39) and slide **Press** up from zero. At zero only the
two hands strike. As the grip tightens, each tip returns to the skin sooner and can rebound
several times before the next stroke. The *Silk and wire* preset puts this on the mod wheel.
Try F2 (41) to hear the rebounds without the wires. The two sticks move separately under
the pressure of the wrists. The gap to the moving skin decides when a tip lands. A hand
already in contact can stop a second tip from striking.

**Wire tension** applies to D2 (38) and its roll. The first pressure pulse lifts eight pairs
of wires free of the lower skin. The skin can move as a whole and tilt across the bed.
Each pair swings back at its own rate, catches the surface and gives it a small kick.
Only these contacts excite the fast coil vibrations. Tightening the bed brings them in
earlier and shortens the rattle. See [the wire model](../../plugins/flint/script/wires.h).

C♯2 (37) catches the hoop with the tip and then the shoulder of the stick. The short
high notes come from the hoop. The wooden shaft and the membranes keep ringing underneath.
The head and wires sit closer to the microphones than the rim does. Turn up Hall to pull
the whole desk back into the room.

### The sounding body

[`plugins/flint/script/mechanics.h`](../../plugins/flint/script/mechanics.h) integrates a
damped rotation for each bending or membrane mode. A strike puts momentum into the rotation
over the contact time, taking a little back from a moving surface. A delayed cup on a bell
tree has its own contact time. Each arriving blow also excites the scrape of the lip. Keep
the mode numbers stable while another strike is due. Only after the last one can the bank
discard quiet modes and move their neighbours into the gaps.

Each voice has space for 72 modes and six bands of unresolved impacts. Noise power accounts
for the bandwidth of the filter at the host rate. A plate or kettle can also scatter waves
among four dispersive paths. An empty path reads zero until the first trip round, avoiding
a buffer clear at note onset. A stolen voice plays a short mirrored fade. The 24 voices
share early reflections and an eight-line late field. Width at zero folds both down to mono.
The microphones reject steady pressure with an 11 Hz high-pass. If overlapping rolls push
the sum above full scale, a short gain envelope brings both channels down together. A soft
ceiling catches the first transients. Processing runs at the host rate with zero latency.
A freely ringing bell, gong or bass note can outlast the sandbox's five-second release probe.

## What the recordings constrain

The source is
[VS Chamber Orchestra: Community Edition](http://vis.versilstudios.net/vsco-community.html)
1.1.0, recorded by Sam Gossner and Simon Dalzell, cut by Elan Hickler / Soundemote and released
under CC0 1.0 Universal. The fit uses the percussion set and the open bass drum in the bundled
VSCO 1 set. See [Fitting an instrument to recordings](fitting.md) for the source rules.

- **Wood.** The second bending mode sits near four times the note on a low marimba bar
  and three times on xylophone. The ratios fall as the undercut gets shallower. The centre
  is a node of this mode. Two partly opposing responses let the pipe fill after the knock,
  particularly on the low bars.
- **Steel.** The upper modes of the glockenspiel move off the harmonic series. Two close
  polarisations beat in the tail. A harder tip excites shorter bending waves.
- **Tubes.** The fourth bending mode sounds an octave above the perceived pitch. For mode
  number `n`, set `u = n + 0.5`. Frequency follows `u² / sqrt(1 + d u²)`, scaled at the fourth
  mode. The fitted shear terms at C4, G4, C5 and F5 are 0.00243, 0.00364, 0.00513 and 0.00652.
  Median residuals over six or seven modes per tube are 0.6–2.7 cents. The continuous model
  uses `d = 0.0000094 f` for a note of `f` Hz.
- **Heads.** Air loading brings the diametral modes of the kettle close to a harmonic
  series starting on its second harmonic. The first diametral mode gives the played note.
  Higher modes speak more strongly near the rim. A hard blow briefly raises tension. The
  high-frequency envelope of the recorded rolls gives median hand rates of 12.6 strokes/s
  at the moderate layer and 13.9 at the loud layer. The former sets the default. The same
  measurement across five kettles in Flint gives 12.5 and 13.7 strokes/s.
- **Snare.** In the loud rim taps the stick flexes near 970 Hz under a cluster around
  4.2 kHz. The open head rings near 220 Hz. With the wires on, the upper energy dips after
  the tip leaves and builds again about 25–45 ms into the stroke. Across seven snare,
  rim and field drum conditions, median T20 is 120 ms in the takes and 113 ms in Flint.
  The model leaves out the noise floor audible under some of the very soft hits.
- **Plates.** With two soft mallets the long waves can build before the short ones escape.
  The recorded short crescendo starts near a 330 Hz power centroid and passes 3 kHz a
  second later. A stick brings out those short waves immediately.

## Checking the fit

[`plugins/flint/fit/measure.py`](../../plugins/flint/fit/measure.py) needs NumPy, SciPy and
SoundFile. Point `VSCO` at the folder containing `Percussion`, `SANDBOX` at the sandbox
executable, `FLINT` at the built CLAP and `WORK` at a scratch folder.

```sh
OPENBLAS_NUM_THREADS=1 python3 -B plugins/flint/fit/measure.py "$VSCO" \
  --sandbox "$SANDBOX" --plugin "$FLINT" --work "$WORK"
```

With just the library argument it measures the takes alone. Add `--modes` to inspect the
peaks in individual takes before comparing the loss curves. With `x` in kHz, robust fits
to the effective loss in dB/s give `11.05 + 41.56 x²` for marimba, `7.20 + 43.11 x` for
xylophone and `7.51 + 1.72 x²` for glockenspiel. They constrain the whole recorded sound,
including the room and any damping. The poles have separate losses.

The comparison covers 176 takes in 118 combinations of key, gesture and strength. Each
row below gives medians for **recordings / Flint**, taking the median of repeats first.
Both pass through a 24 Hz high-pass and align to the onset. Each microphone contributes
power independently. Attack and body are power centroids over 0–48 and 100–280 ms.
T20 is the time for the remaining integrated energy to fall 20 dB in a four-second window.
Long bells approach the window limit. Single strikes use a 120 ms key press at 48 kHz.

| Single strokes | Attack, Hz | Body, Hz | T20, s |
|---|---:|---:|---:|
| Marimba | 1350 / 1300 | 461 / 481 | 0.904 / 0.883 |
| Xylophone | 2910 / 2770 | 1360 / 1370 | 0.302 / 0.324 |
| Glockenspiel | 5730 / 5290 | 3150 / 3060 | 1.39 / 1.27 |
| Tubular bells | 1910 / 2090 | 1600 / 1550 | 3.29 / 3.08 |
| Timpani | 160 / 181 | 198 / 186 | 1.01 / 1.01 |
| Section | 1240 / 1410 | 1390 / 1370 | 0.239 / 0.295 |

Use `--phrases` to compare the ten parts in
[`plugins/flint/fit/phrases.py`](../../plugins/flint/fit/phrases.py). With `--audition timpani`
the tool streams a stereo WAV to standard output, recordings first and Flint second.
The nearest recorded layer supplies each stroke. The tool normalises the takes by peak,
applies the velocity curve and matches the two phrases by RMS for listening. This separates
the timing and tone comparison from differences in recording gain.

In the paired runs the low marimba notes swell under the attack and the xylophone clears
between notes. The glockenspiel keeps a cleaner ring and the bells lose some shimmer.
The four tuned mallet parts have 40 ms RMS envelope correlations of 0.92–0.95. Timpani
give 0.74, with a steadier roll and less drift in pitch. The recorded xylophone and
glockenspiel run roughly 8–24 cents sharp. Flint centres the notes on A440. The compact
banks also simplify the fine hiss of a cymbal and the irregular clashes of the bell tree.
The room and microphone positions are independent of the recording sessions.

[`plugins/stock/response/flint.py`](../../plugins/stock/response/flint.py) checks the
instrument's playing and tuning contracts without needing access to the recordings.

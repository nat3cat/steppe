# Rime

[Rime](../../plugins/rime/script/rime.cpp) lets a player bow, rub, scrape or strike a
suspended cymbal, a gong, a drum head or a steel ring. Each note has its own moving
surface, tool and pair of microphones. The ten voices share a room. The instrument
uses no recorded sound.

## Playing the surface

The plate plays the last key touched on the piano, starting at C4. Click or drag to
move the contact left or right and change pressure vertically. Alt leaves the hand
where it is and plays the note. The two rulers move one coordinate at a time. Scroll
over the plate for pressure, Alt-scroll for position or scroll over the piano to
choose a key. Shift makes fine adjustments. A corner of the two-dimensional control
falls on a diagonal at the rim, so the player can reach both extremes at once.

After clicking in the editor, use 1–4 to choose the tool and Shift with those keys
for the surface. The arrows move the contact. Home restores both coordinates.
R turns Return on or off for a moving tool. Escape releases an audition. The white
grains draw nodal lines from a pair of standing waves. The most active voice
supplies the mode and the balance between waves. The frequency readout follows
its strongest resonance, which can change during a single stroke.

The surface, tool and pitch mode belong to the note that started them.

| Pitch | What changes between keys |
| --- | --- |
| Tuned | The first mode follows the key. During a bow or rub a phase tracker compensates for slow detuning from grip. Higher modes can still sound more strongly. |
| Natural | MIDI 60 leaves the size alone. Other keys transpose the whole object from there. |
| Fixed | All keys play the original size. The player can overlap blows on different keys. |

Pitch bend and fine tuning reach held notes in every mode. Note pressure adds load,
expression adds speed and brightness changes the angle of the tool. A mallet takes
its force on the first contact. Try **Bow · Mixed metal** for both channel pressure
and a wheel that changes load and colour together. The patches named after surfaces
start in Natural. **Gong · Felt mallet** covers the whole velocity range with one
setting. **Skin · Rising call** needs a long stroke to reach the higher note.

## Where the sound comes from

Each [mode](../../plugins/rime/script/modes.h) stores velocity and displacement scaled
by angular frequency. Half the squared length of that pair is its energy per unit mass.
Damped rotations move the surface. Short waves fade out before reaching Nyquist.
Motion of a suspended body changes the distance to the microphones and the part
of each radiation pattern facing them.

Two edges of the tool see different combinations of the same modes. The
[contact](../../plugins/rime/script/grip.h) can stick if the available load arrests
relative motion. Otherwise a falling friction law and the recoil at the midpoint of
the impulse give one positive root for slip speed. The second edge already feels
the impulse of the first. With the tool at rest neither edge can supply energy.

The [hand](../../plugins/rime/script/hand.h) moves on the note's clock. Forces and
pickup weights interpolate between positions. A rubber tip sinks into the membrane
and rolls as the head pushes back. The scraper encounters ridges in order of distance
along its path. Reversing it keeps the first pass intact. A mallet compresses and
leaves. The steel ring loses its loaded modes in the first part of the note. A hard
gong strike bends the bowl and feeds a growing wash of short waves.

Flex turns pairs of modes into one another at a rate set by a third wave. This
rotation preserves energy even on a large excursion. Release takes the load off
the tool and Catch damps what remains. The sustain pedal postpones that release.
Stealing a voice leaves a short taper of its most recent vibration. Microphone
Width applies to the direct sound and the room together.

## Checking the fit

The [recordings](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)
come from VS Chamber Orchestra 2 Community Edition, recorded by Sam Gossner and
Simon Dalzell and cut by Elan Hickler, CC0 1.0. They include four different bows
and four rubs, four strengths of gong strike, three bell strikes, two strengths of
gong scrape and two alternate takes each of steel ring and cymbal scrape.

The [measurement tool](../../plugins/rime/fit/measure.py) follows the turn of a
partial between overlapping windows in both channels. A steady turn and a straight
decay give a pitch and a time to fall 60 dB. Side gain includes phase. The locations
of the contacts, friction law and transfers between modes are modelling choices.
The [calibration tool](../../plugins/rime/fit/calibrate.py) plays a single setting
across all strengths and takes of each gesture. It compares energy, spectral shape,
brightness and stereo spread in overlapping 192 ms windows. A search prints its
best candidate. It leaves the instrument untouched.

With `BANKS` set as in [Fitting](fitting.md#repeating-a-listening-test), use

```sh
python3 plugins/rime/fit/measure.py "$BANKS/VSCO-2-CE-1.1.0" --group ring
python3 plugins/rime/fit/calibrate.py "$BANKS" --group 'rub-*' --search 24 \
  --sandbox build/dev/host/sandbox/steppe-sandbox
```

These are power centres in Hz for the recording and the model. The
[pair renderer](../../plugins/common/fit/pairs.py) uses `rime --count 0 --seconds 7.3`
at C4, with the original hold times. The values measure the calibration takes.

| Gesture | Recording | Rime |
| --- | ---: | ---: |
| Gong, soft to hard | 157, 267, 414, 738 | 161, 226, 444, 751 |
| Bell, soft to hard | 2955, 3753, 4357 | 2831, 3309, 3591 |
| Bows, in key order | 664, 563, 1348, 1332 | 666, 548, 1443, 1133 |
| Rubs, in key order | 96, 130, 105, 120 | 90, 134, 113, 132 |

Listen to the transition as well as the average. The model's long drum rub has a
smoother growl. The bow can change mode at a different time, and the loudest bell
strike lacks some of the recorded brilliance. The [response checks](../../plugins/stock/response/rime.py)
exercise tuning, expression, controls and release without the bank.

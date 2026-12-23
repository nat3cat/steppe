# Zephyr

Zephyr plays five orchestral woodwinds at concert pitch. Middle C is MIDI 60
on every pipe, including the clarinet and piccolo. The range marked above
the keys is the intended sounding compass. Beyond it, Zephyr keeps the
nearest fingering's geometry and lets the pitch continue. The picture itself
plays that compass from left to right. A lower press gives a stronger stroke.

## One breath

Poly gives each note its own player, up to eight. Legato gives overlapping
notes to one player and returns to a held key when the newer key lifts.
Starting the next note **before** releasing the last is what makes a slur.
A slur carries the player's air, oscillation energy and vibrato phase across
a change of pipe length. Changing Instrument affects new notes. A change to
a different instrument starts a new breath.

A fingering has its own tuned delay line. The old wave keeps travelling as
the new one starts. Connection bounds this overlap. A fast trill shortens
it to let each new fingering speak. A third column lets a second change
interrupt the first. Under still faster changes the player reuses the
column with the least remaining energy. This also keeps a stolen voice
from ending on a step.

Short stops the breath even under a held key or sustain pedal. Releasing
early can shorten a stroke. Length sets the scale on flute. The other
pipes have their own proportions and the tongue cuts the air at a different
point in each stroke. In the other modes Release gives the unsupported
wave's approximate time to fall 20 dB, before the room.

Velocity works through Touch and Pressure. At zero Touch the player can
still articulate a note with the tongue while a controller supplies its
air. Pitch bend spans two semitones each way. Per-note pressure and
expression add support, brightness changes Focus and vibrato adds to the
player's pulse. Each note also accepts tuning, volume and pan.

The [factory patches](../../plugins/zephyr/script/patches.h) carry editable
routes for the wheel (CC1), breath, expression and channel pressure. In
**Wind controller - CC2 breath**, a held key stays silent until the player
blows. **Orchestral swell - CC11 expression** starts quietly and lets the
pedal carry a line. Changing Instrument keeps these routes.

## From the opening to the listener

The [bore](../../plugins/zephyr/script/bore.h) solves the repeating part
of the flow in harmonics of the playing period. Loss depends on mode number,
frequency and register. Pressure changes the shape of a jet pulse or the
opening of a reed, redistributing energy even on a held note. Aperture motion
changes both the balance and relative phases of the modes. A smooth taper
removes modes approaching Nyquist. The whole instrument runs at the host
rate with no oversampling or added latency.

The [column](../../plugins/zephyr/script/column.h) sends this flow and
turbulence through a fractional delay and a lossy reflection. The delay
accounts for the wall filter's phase and the sample already in flight.
The single reed has a negative return after half a period, or one and a
half periods above the break. This favours the odd modes. The other pipes
return with the same sign after one or more periods.

When a pipe overblows, the wave at its lower resonance can briefly move
the aperture too. This puts faint partials between the harmonics, most
audible at the start of an upper bassoon note. C4 gives the spacing of
half the played frequency, C5 a third. As the new register takes hold,
the lower pulse dies away. It starts much weaker under a slur.

The source must replace only what the return loses. For a mode with
complex return `H`, multiply the desired amplitude by `|1 − H|` before
feeding the loop. Applying the fitted spectrum at full strength there
would count the bore resonance twice. The coherent source and noise
share the same returning pressure. The energy in the line acts back on
the growth of oscillation at the opening. The [player](../../plugins/zephyr/script/player.h)
integrates that growth with a finite equilibrium, updates the slower motion
about 1,200 times per second and ramps between updates. Nothing advances
by host blocks.

The energy left at the aperture as the tongue comes away depends on
the register, length of tube and whether the reed was already vibrating.
It sets the delay before a steady wave builds. The sustained clarinet
emerges from below pitch. On F4 with a normal tongue stroke its main
tone takes about 140 ms to reach half amplitude. Short notes need
the tongue to supply an initial impulse. Slurs keep the oscillation.

Each new stroke draws a repeatable variation in the attack. Slower changes
of air support and faster changes at the lip continue through the phrase.
Vibrato affects pressure and colour as well as pitch. The moving pad makes
a separate impact on contact and lifting. The off-axis radiation enters
the stereo difference so the direct centre survives folding to mono. Room
adds that width, twelve early paths and an eight-line damped chamber.
The microphone angle opens before the pair pulls back from the player.
At zero Room a centred note is mono.

## Fit and limits

The reference is [VS Chamber Orchestra: Community Edition](http://vis.versilstudios.net/vsco-community.html)
1.1.0, recorded by Sam Gossner and Simon Dalzell, with sample cutting by
Elan Hickler, under [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).
The [fit tools](../../plugins/zephyr/fit/README.md) measure 100 ordinary
holds, 214 distinct short takes, 52 holds with vibrato and 14 expressive
flute takes. The ordinary piccolo holds already have vibrato. The fit uses
smooth changes across the keyboard. No recording, impulse response or
measured spectrum ships with the instrument.

The error below is the median absolute relative difference in the
power-weighted harmonic centroid between each ordinary hold and a native
render at the same key and strength. Short duration runs between the two
crossings 20 dB below the stroke's peak. The last column gives the medians
in milliseconds, reference first, with Length at 200 ms.

| Pipe | Compass | Character of the fit | Centroid error | Short, ms |
| --- | --- | --- | ---: | ---: |
| Flute | C4–C7 | A low jet opens into its octave under pressure. The upper tube favours the first mode. | 3.1% | 196 / 210 |
| Piccolo | D5–C8 | A shorter jet, stronger third mode and higher breath band | 0.5% | 154 / 172 |
| Clarinet | D3–Bb6 | Dark throat, weak low even modes and an audible change at the register vent | 6.5% | 176 / 177 |
| Oboe | Bb3–F6 | The cane emphasises a band near 1.3 kHz as successive modes pass through it. | 5.5% | 330 / 330 |
| Bassoon | Bb1–Eb5 | A long folded cone, with a weak bottom fundamental and a broad 500 Hz formant | 3.0% | 352 / 350 |

The centroid measures only one aspect of timbre. To check the movement of
a held pitch, compare **Flute - Concert vibrato** with the 13 flute vibrato
takes. The median pulse is 5.05 Hz with a peak depth of 7.04 cents in the
recordings and 4.96 Hz with a depth of 6.65 cents in the patch.

The piccolo has only five ordinary held pitches in the library, all at one
strength. The pressure response there is an extrapolation. The model keeps
a closer, more central image than the microphone pairs and a more regular
pulse than a player shaping a whole phrase. The oboe has a shorter rise to
full level and the short low reeds are cleaner. A slur models the change
between fingerings, without simulating the order in which individual fingers
lift.

The [response checks](../../plugins/stock/response/zephyr.py) hold the
sounding pitch and register changes, the distinction between interrupted
slurs and independent notes, and controller response on a held key.

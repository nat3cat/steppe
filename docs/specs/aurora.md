# Aurora

[Aurora](../../plugins/aurora/script/aurora.cpp) plays trumpet, horn, tenor
trombone and tuba at concert pitch. On trombone choose **Concert** for a
broad bell or **Bandstand** for a smaller, closer one. Drag the bell while
playing to change the opening. The gold line marks the measured compass.
Other keys extrapolate the curves.
The sound starts with air, a vibrating lip and an air column. There are no
samples, stored spectra, impulse responses or tuning tables.

## Pressure and pitch

The lip and the standing wave each have an amplitude and a phase. Work in a
frame turning at the requested pitch, the selected bore resonance. The lip
has its own preferred frequency. The standing wave pulls the lip towards
the resonance and follows its motion. A passive exchange alternates with
the exact radial solution for a self-excited oscillator whose limiting
amplitude is the blowing pressure. Read the change of phase from the
**air**. The bell can keep sounding as the lip lets go.

The pressure front steepens as the player blows harder. The derivative of
`−log(1 − 2q cos θ + q²)` has harmonics in geometric progression. Their ratio
`q = exp(−fundamental / width)` lets one pressure curve control the edge over
an entire register. Apply the bell's low frequency roll-off, two resonant
bands with phase rotation, direct lip motion, short internal reflections and
high frequency loss. Normalise the resulting modes before applying the
pressure envelope. Buzz can then sharpen a note without a jump in loudness.

A partial reaches the bell by two paths. The direct sound follows the lip.
The returning wave has its own complex amplitude, stored between ticks.
In the frame of harmonic `n`, its rotation in radians per second is
`2π n (lip frequency − bore frequency)`. Its loss per second rises with
frequency. A backward Euler step follows the change of drive and detuning
together. This lets the previous pitch ring briefly through a bend. A rolled
tongue damps the returning path on each interruption. Taper that path
before the upper frequency guard so a sharp bend cannot uncover a loud
partial at the edge of the band.

On the tuba a low note takes a burst of air to get going, then settles
back. A sustained push can bring the upper partials out after the attack.
A second, broader resonance favours the third harmonic in the middle
register. Moving the bell and changing the pressure affect their balance.

A straight mute cuts much of the bottom. A wah retains a low resonance
below a deep notch and a bright cavity peak. Stopping a horn shifts both
the resonance and the notch. Dragging the bell moves the hand, as does
Opening. Instrument, tenor, mute and player count belong to the attack.
Changing them leaves a sounding note on its own instrument.

The jet sees a damped round trip and two freely ringing tube modes. A burst of
air reaches them as the tongue lifts or a valve moves. A rolled tongue
interrupts the jet even while the slower supply stays steady. Tighten Buzz
with Flutter up and the roll speeds up, tugging at the pitch as well as the
pressure. At low pitches the lower mode shakes the lip opening even when
the bell hardly radiates it. Small changes in transit time roughen the
upper harmonics more than the fundamental.

## Phrasing

Breath sets the wind. Touch changes how much velocity contributes, around
velocity 0.6. At zero supply the lip closes even on a hard key. The **Breath
Controller** patch starts there and routes CC2 to the supply. The player can
finger a note in silence or take a fresh breath on a held key. Per-note
pressure and expression add force, brightness tightens the closure and
vibrato adds pitch motion.

Only Legato is monophonic. An overlap keeps the oscillation, wind and vibrato
running. Glide sets the travel time on that overlap. A detached note starts
on its own pitch, including in Legato. The change in tube length estimates
which valves move and hence how much pressure escapes. A slide keeps its
seal. Lifting the newest key can return to one still held. The editor sends the new note before releasing the
old one on a drag. Its fingering and slide positions are guides. Players can
use other fingerings for the same pitch.

Marcato accents the attack, then settles. Staccato cuts off its own air even
with the key down. Length scales the next stroke around its natural duration.
An early lift still clips it short. The two tenors play different lengths.
On Bandstand the middle dynamic has a particularly broad stroke. Play
**Bandstand Shorts** softly, then at medium velocity, then hard on the
same key. Riding pressure during a note changes the tone and level while
keeping the length set at the tongue.

**Swell** builds pressure over a chosen time. **Lyrical** gives each
instrument a breath of its own. Try **Trumpet Aria**, **Long Line** and
**Last Call** on the same held note. The trumpet leans on the attack.
The concert slide takes a long breath to crest. The smaller bell speaks
much sooner and lets the sound recede. Swell Time scales the phrase and
Vibrato sets the lip movement. For direct control, start with Sustain and
draw the breath instead.

Fall starts a descending bend at key release. On trombone the slide extends
under sustained wind, then the air cuts off. Release sets the speed. Changing
it while the slide moves keeps the direction of travel.

A pair or section plays two or three separate lips and columns per note.
Each player has an entrance, release, seat, tuning, breath and vibrato of
their own. Repeated attacks differ reproducibly.

Try **Horn by the Lake** with overlapping keys and move the wheel to shape
the phrase. On **Wah on the Wheel** the same gesture opens the hand. Play
**Trombone Growl** harder for a faster flutter. For **Slide Fall**, hold
a Bb2 for a quarter of a second, then lift.

## Timing

There are twelve note slots. A stolen note leaves a short, reversed and
faded copy of its recent output so the new attack can begin at once. The dry
solo is centred. The chamber adds twelve early paths and eight damped feedback
lines. Two extra pairs of reflections carry the difference in arrival times
at the ears. A backward-facing horn sends more sound to these paths than
a forward-facing trumpet. This difference disappears in mono. Turning
Hall up brings in the early paths first, then the diffuse tail. The output
has a soft ceiling and no latency.

Keep the control tick tied to each note's elapsed frames across host block
boundaries. At about 1.45 ms per tick, interpolate frequency, complex
amplitudes, delay and noise gains between ticks. Evaluate up to 56 harmonics
at the session rate. Fade them out by 45% of the sample rate and limit an
upward frequency step to 1.105 times its old value. This leaves room for the
old modes to die away on a bend. There is no oversampling.
The [response check](../../plugins/stock/response/aurora.py) looks for folded
modes from a bright top C at 22.05 kHz.

## Fit

The [fit tool](../../plugins/aurora/fit/README.md) measures 814 recordings from
[VS Chamber Orchestra: Community Edition](http://vis.versilstudios.net/vsco-community.html)
1.1.0, recorded by Sam Gossner and Simon Dalzell, cut by Elan Hickler
(Soundemote), CC0 1.0 Universal. The [fitting rules](fitting.md) apply.
The four principal instruments account for 426 recordings. Each of their 290
combinations of instrument, playing style, key and layer has one vote after
taking the median of repetitions. The second tenor has a separate comparison.

Each pair below gives the recording first and Aurora second. The centre is
the mean frequency of the resolved partials weighted by power. Rise is the
time from 10% to 90% of the steady level. Short duration is time above 10% of
the short note's peak. Values are medians over the relevant keys and layers.

| Open bell | Measured keys | Soft centre, Hz | Loud centre, Hz | Loud rise, ms | Loud short duration, ms |
|---|---|---|---|---|---|
| Trumpet | 53–84 | 611 / 638 | 1171 / 1217 | 94 / 101 | 333 / 318 |
| Horn | 33–77 | 430 / 402 | 499 / 495 | 138 / 153 | 310 / 301 |
| Concert tenor | 34–65 | 403 / 405 | 711 / 709 | 181 / 187 | 208 / 214 |
| Tuba | 29–62 | 202 / 198 | 365 / 360 | 241 / 237 | 308 / 316 |

For each instrument and dynamic band, the median tuning of Aurora's open
sustained notes falls within 1.6 cents of concert pitch. The first waves can
be well below pitch. In the loud low trumpet, 30 ms after the first air,
the median offset is −67 / −53 cents. At 80 ms it is −24 / −24.

At the loud end the straight trumpet mute gives 2560 / 2608 Hz, the wah
3223 / 3386 Hz and the stopped horn 651 / 714 Hz. Other mute and instrument
pairings scale these loads by family. The ensemble combines model players.
There are no ensemble takes in the fit.

The second tenor accounts for 388 takes at 173 combinations of key, layer
and gesture. **Bandstand Tenor** has a brighter edge and a closer perspective.
The loud sustained centre is 955 / 931 Hz. On **Bandstand Shorts** the
loud strokes last 289 / 288 ms with a centre of 1250 / 1212 Hz. The middle
layer lasts 512 / 508 ms. On the concert tenor it lasts 223 / 218 ms.
Both use Staccato with Length at 100%.

On a held note with vibrato, compare Lyrical at the same Swell Time across
the three players. Rise varies by more than an order of magnitude.

| Lyrical | Rise, ms | Centre, Hz |
| --- | --- | --- |
| Trumpet | 31 / 38 | 1105 / 1068 |
| Concert tenor | 681 / 704 | 554 / 563 |
| Bandstand tenor | 113 / 122 | 579 / 581 |

With **Trombone Growl** the measured pulse is 39 / 39 Hz in the lower
layer and 43 / 43 Hz in the upper. With **Slide Fall** the slide has
lowered the pitch by 1.29 / 1.26 semitones when the level drops by 6 dB.
By 18 dB the drop is 2.18 / 2.40 semitones.

The loud concert tenor shorts are brighter than the takes at 917 / 1074 Hz.
Some high horn strokes ring longer and the tuba has a steadier tone through
the breath. The room and levels serve the whole family. In particular the
recorded tuba microphones often oppose one another at low frequencies.
The fit combines their powers and leaves the dry solo compatible with mono.

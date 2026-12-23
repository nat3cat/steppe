# Cavern

[Cavern](../../plugins/cavern/script/cavern.cpp) builds a stereo space from
travel times, scattering and loss. It runs at the project rate, with no
oversampling or reported latency. The model and drawing are original. No
recording or impulse response supplies the sound or the fitted constants.
The [stock plug-in contract](stock-plugins.md#what-all-of-them-promise) applies.

## The first arrivals

A short reflection tells the ear how near a wall is. How long sound survives
in the room tells it something different about the surfaces. Keep these two
decisions independent. Dragging the light across the [editor](../../plugins/cavern/script/editor.h)
sets the decay time. Raising it increases the span. A large room can have
absorbent walls and a small one can ring for seconds.

The [paths](../../plugins/cavern/script/field.h) start at two emitters. Each
feeds four rays, some crossing to the far side. A ray reaches the nearer
ear first. Its lateral position sets the delay to the other ear, up to
0.58 ms. The head casts a stronger shadow at high frequencies. Low notes
wrap around it. Share each band's power between the ears so that changing
the shadow preserves the total power of the ray. On the nearest path the
far ear is about 5 dB down at 8 kHz and less than 1 dB down at 250 Hz.
Each channel reaches both ears even if the other input is silent. Summing
the inputs before making the rays would lose the positions of the players.

Size is a scale in metres for an irregular space. At a sound speed of
0.343 m/ms the shortest excess path takes
`0.43 + 0.077 × Size / 0.343` ms. Pre-delay shifts the whole front. First
arrival reports the nearest path including that shift, rounded to a frame.
Type a time into First arrival to place a reflection on a beat. This
adjusts Pre-delay by subtracting the travel time and keeps the room the
same size. The earliest possible arrival is the travel time alone.
The arrow keys move it a millisecond at a time. With Shift they move it
by one frame.
The readout still describes the geometry when Late removes the early sound.

Four layers each split eight incoming waves eight ways, then let the waves
travel different distances. The early return blends the eight rays with the
64 and 512 possible routes after the first two layers. Diffusion shifts
power towards the later groups and evens out each split. This softens a
snare without rounding its dry attack. The other two layers spread up to
32,768 routes into the galleries. Rise lengthens these routes by different
amounts. The swell can open slowly behind the note while the first wall
stays in place.

## The galleries

Three banks of eight flights share pressure. Within each bank an orthogonal
mix splits every wave equally, with changes of sign and order. Each set of
three corresponding exits then rotates around the common pressure axis
`(1, 1, 1)`. The three banks exchange energy on every pass. These operations
preserve the sum of squares.

Flight times span about 0.45 to 1.60 times `9.1 + 5.35 × sqrt(Size)` ms.
The square root keeps the last part of a large hall dense and a small
room's paths long enough to avoid a pitched flutter. This is a model of
scale, with no claim to reconstruct a particular building.

Listen partway along each flight. At the junction the scattered copies of
one wave can all underline the same round trip. Spacing the pickups breaks
those coincidences without changing any feedback path. The offline
[pickup study](../../plugins/cavern/fit/pickups.py) solves the stationary
network for a centred source, before the common send filters. Moving one
pickup then costs just a phase shift at each frequency.

The study uses Python and NumPy. Its `--search` option varies one position at
a time across 39 rooms, sampling four octaves on and between piano keys.
It scores stereo balance, correlation, colour over bands and isolated peaks.
The fit uses the directional delays and gains alone. A check on 56 further
rooms includes the frequency dependence of the head shadow. The fourth
candidate keeps the channels close in level and has the smallest peak
on that set. In those rooms the largest tuned peak is about
9 dB above its room mean, against 11 dB at the junctions. Individual notes
still excite modes. The study measures a still room, with no motion or
detector and no limit on how long the note sounds.

## Decay and colour

For a flight of duration `d` and a requested midrange decay `T`, the
returning amplitude is multiplied by `g = exp(−ln(1000) × d / T)`. Use the
actual whole-frame distance. Any sequence of stationary, uncoloured paths
then loses 60 dB in `T`, however often it changes galleries. Scale the
injection by `sqrt(1 − mean(g²))` across the flights. This replaces the
mean power lost on a pass and keeps lengthening Decay from also turning up
the return.

Two complementary low-pass and high-pass pairs set the colour. With Bass
time and Air time expressed as ratios `B` and `A`, the first pair blends
gains `g^(1/B)` and `g`. The second blends unity and `g^(1/A − 1)`. Each
pair's halves are in quadrature, so its steady gain stays between the two
end gains. The graph points set the limiting times and the corners. The
curve shows how the slopes overlap on a typical flight, up to Nyquist.
It includes the expected treble loss of moving paths. It cannot predict
redistribution between bands under rapid pitch changes. For a very short
decay in a very large space the spread of arrivals can dominate the
measurement.

Low cut and High cut are two-pole Butterworth filters on the send. Moving
them after a chord leaves the sound already in the room alone. Changes to
the decay curve reach that sound on its next passes.

## Movement and capture

Two slow currents per junction move the rotation angle. Interpolate the
tangent of the half-angle and form a fresh rotation each frame to preserve
power between control points. Only eight flights also change pitch. Their
reads move by at most `4.1 × Motion²` ms, with Motion as a fraction.
The squared depth leaves fine control near stillness. The oscillators run
on a 32-frame grid that carries across host blocks.

Each fractional read fits a quintic through two pressures and their slopes
and curvatures, estimated from six samples. It crosses whole frames smoothly.
Its power loss starts at the sixth power of frequency near DC. That matters
because the loop applies it repeatedly. With neutral colour, 70% Motion
and 3.2 s of Decay, the measured 8 kHz band still lasts about 3.15 s.
For small movements the graph averages this loss over both oscillators'
phases. For excursions of many frames it assumes uniformly distributed
fractions.

Changing Size, Pre-delay or Rise crossfades stationary taps over 35 ms.
Sliding the taps would bend the note. During a fade only the latest new
geometry waits. Loss, send filters and detector release glide over 36 ms.
All glides start at their targets on a fresh activation.

Hold closes the send and the injection, fades the early return, takes out
loss and returns all flights to whole frames over 21 ms. The rotations
continue. The captured tail can move without repeated interpolation
draining the top. New geometry waits for release. New notes can duck the
return but cannot enter the fully held field. Hold saves the switch only.
After a reset the galleries start empty.

The host gets an endless tail while held. Otherwise allow twice the longer
of the midrange and bass decay times, plus Pre-delay and 1.3 s for travel,
the swell and transitions. The [processor test](../../plugins/cavern/tests/processor_test.cpp)
compares a chord held through several room edits with the same chord edited
only at release. It also compares single-frame and split renders with the
editor watching and with metering off.

## The return

Late and Mix each normalize their two linear weights to unit sum of squares.
Dry is bit-transparent at zero Mix after non-finite samples become zeros.
Width scales just the wet difference. Mono feeds both emitters and takes
the stereo average. The wet field shows mono vertically and the difference
horizontally. Its correlation uses a 250 ms exponential average.

Duck follows mean input power across channels with a 7 ms attack and
adjustable recovery. At −28 dBFS of detected power it applies half the
requested reduction. Trim and ducking act before Mix. A wide return,
boosted Trim or correlated peaks can exceed full scale. Leave headroom.

Click Dry or Wet for either endpoint. The scales beside the light adjust
one axis at a time. Drag a value for a single control or focus it and type.
The entry shows the unit, including seconds for Decay and Hz for corners.
Only a committed value reaches automation. Hover over the level meters for
numerical readings.

The [response measurement](../../plugins/stock/response/cavern.py) checks
the tail alone with Motion off and both time ratios at unity. For 1.8 s
of Decay it measures about 1.80 s from the backward energy integral. After
removing that slope, about 31.7% of samples exceed one RMS in magnitude,
as in dense Gaussian noise. At 48 kHz neither channel has a normalized
autocorrelation peak above 0.05 anywhere from 45 to 3,900 frames of lag.
This catches repeating echoes that a good decay slope alone can hide.

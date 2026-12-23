# Whorl

[Whorl](../../plugins/whorl/script/whorl.cpp) moves two loudspeakers
around an axle. A pickup on each side hears the horn, its opposite mouth
and a drum opening. Each path has a different travel time and colour.
The [stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Play the motors

Start with a held chord. Click inside the editor and tap **Space** to
switch both belts from Slow to Fast. Listen to the horn come up to
speed first. **S**, **F** and **P** select Slow, Fast and Park. On each
clutch, **Follow** takes the main switch and the other three positions
hold that motor in one gear. Try parking the drum under a fast horn.

Each gearbox has two rates in turns per second. The number above each
rotor reports its present speed in revolutions per minute. Clockwise
is positive. **R** cycles through the four pairs of directions. Even
a reversal takes time. Ramp sets the approximate time to cover 90% of
a change of speed. Coasting down takes longer. Belt play models a pulley
that runs slightly off centre.

Drag inside a rotor to set the radius of its arm and the angle at
which it starts and parks. The triangle marks that angle. Alt-drag
applies its brake and moves just the mark. The brake lets the wheel
coast, then guides it the shortest way home. Drag a microphone to set
the radius and angle of the pair. Either view changes both. Hold Ctrl
to lock a dimension or Shift to make fine moves. Double-click to reset.

## Get the sound

- **T** solos treble, **D** solos the drum and **B** restores both.
  Solo affects the wet side of Mix. Set the crossover by ear. Each
  driver gets half the signal at that frequency. Balance tilts the
  levels either side of the crossover. Drive feeds both bands from the
  same [valve](../../plugins/common/script/valve.h) per channel.
- **Twin** opens the other end of the horn. At full level both mouths
  sound alike and a steady gear with no belt play gives two pulses per
  turn. **Port** sends low frequencies through a stationary vent. Raise
  it to hold the bottom still while the rest turns.
- **Beam** makes the radiators more directional at high frequencies.
  Short arms and distant mics give a gentler pitch and level change.
  The meter over each wheel shows the right arrival time minus the left
  in ms for the direct path. At zero angle both mics are coincident.
- **Input width** at zero feeds both pickups a mono sum. At full width
  each picks up its own input channel. Either setting gives stereo motion
  on a centred sound when the pickups are apart. Reflection brings back
  a darker image in the wall behind the cabinet. Move Wall to change
  the delay of that reflection.
- **Mix** adds dry sound at the time it would arrive from the axle.
  Set Mix to zero and Output to 0 dB for the unchanged input with the
  reported delay. Leave headroom for a close pickup when the horn faces
  it. At high speed a single mic can pulse more than the stereo sum.

Drag or scroll a control, or click the value to type. Enter commits,
Escape cancels, Tab and Shift-Tab step between values, the arrows nudge,
Delete restores the default and **H** shows the guide. Type distances
in cm in the drawing. Patches and host controls use metres.

## How a path is calculated

The [crossover](../../plugins/common/script/divide.h) uses the difference of
two symmetric triangular filters, one twice as wide as the other. Their
weights cancel the quadratic term at DC, so the high branch has four
zeros there. Two lengths bracket the requested frequency. Interpolating
their responses places the half-amplitude point there. Subtracting the
result from the delayed input gives the high branch. Both add to the
input even as the crossover moves. Second differences of local running
integrals make the cost independent of the length.

The [motor and path model](../../plugins/common/script/travel.h) stores
positions at about 6000 steps per second. For each path it finds the
position at emission by iterating the travel time back into that history.
The image path uses a receiver mirrored in the rear wall. Air speed is
343 m/s. The [cabinet](../../plugins/common/script/rotary.h) interpolates
the delays and gains at project rate. It reads the fractional delays
with cubic interpolation. The pressure falls with distance, with a
finite aperture to bound the near field. Directivity is a two-band
approximation. There is no oversampling.

For a project rate `s` in Hz the fixed latency in samples is
`2 × (ceil(0.59 × s / 320) + 2) + ceil(0.325 × s / 343) + 4`.
This covers the centre of the crossover, the valve and the maximum
advance for a nearby moving mouth. The host compensates the fixed
delay. Differences between paths remain audible.

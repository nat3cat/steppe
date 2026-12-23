# Cairn

[Cairn](../../plugins/cairn/script/cairn.cpp) is a playable acoustic drum
kit. A note describes what the player does to a piece. The piece owns the
vibration. Two beaters hit the same bass drum, a bell stroke lands on a
moving ride, and a closing foot takes energy out of an open hat.

## Keys and hands

The factory map covers the acoustic kit on the GM drum keys, with three
extra keys for familiar parts and the remaining techniques below the kick.
The numbers here also identify techniques internally. Remapping changes
which key reaches a technique, without changing its identity.

| Piece | Factory MIDI keys |
|---|---|
| Kick | 35 round beater, 36 hard beater |
| Snare 1 | 38 centre, 19 rimshot, 25 ghost, 27 wires off, 37 cross-stick |
| Snare 2 | 40 centre, 20 rimshot, 28 ghost, 29 wires off |
| Toms | 41 floor, 45 low, 47 mid, 50 high |
| Hat | 42 closed, 46 open, 26 on pedal, 54 tip, 44 chick, 24 foot splash |
| Rides | 51 bright, 53 bright bell, 59 dark, 30 dark bell, 31 dark edge, 21 choke |
| Crashes | 49, 57 and 32 in order, 55 splash, 34 accent bell, 22 choke |
| Colour | 52 and 33 chinas, 23 choke chinas, 56 cowbell |
| Extra keys | 39 also plays 27, 43 also plays 41, 48 also plays 47 |

The 37 assignments accept keys 0 through 127 or −1 to disable a technique.
The earliest assignment in factory key order wins a collision. An extra
key works only while its target keeps its factory assignment and no
explicit assignment takes the key. The host's note names, the editor's
play buttons and the sound all obey that order. The note map marks the
losing rows. It lets the player audition a row, drag or type a number, tab
between rows, delete an assignment and restore a factory key with Home.

The kit picture uses the same outlines and overlap order for drawing and
playing. A lower point on the same surface hits harder. A drag across the
kit strikes each new technique. The snare hoop gives a rimshot and the
stick laid across the drum plays the cross-stick. Shift gives the ghost,
Alt or Control the bare head. On the hat, centre to edge plays tip, closed
and open. Shift selects the pedal stroke, Alt the chick and Shift and Alt
together the foot splash. On the other cymbals, Alt catches the family.
The detail pads reach every technique, including the backs of partly
covered cymbals.

A note-off releases the hand. The sound rings on. Only the newest held
strike on a plate can catch it with a host choke or rising note pressure
above 0.18. A choke key catches the whole family, even after the keys
have been released. A gentle choke damps the short waves first. Some of
the moving plate's energy passes to eight pairs of modes with a node
under the fingers. A grip on the two largest crashes, either china
or the dark ride leaves four more, quieter pairs. As the fingers
settle, they scatter part of the motion back across the bow. The
shortest waves die first. This leaves a low haze around the clearer
notes. A hard grip and a very light touch scatter less than a loose hold.
Squeezing harder adds damping without striking the plate again. A firm
grip stops it in a few tens of milliseconds. The tip on key 54
excites the top plate separately and leaves the pedal and pressure owner
alone. The test `the_tip_leaves_the_open_hat_under_the_original_fingers_control`
in [`plugins/cairn/test/processor.cpp`](../../plugins/cairn/test/processor.cpp)
checks that distinction.

## Energy between strokes

[Motion](../../plugins/cairn/script/motion.h) stores each mode as two
quadratures. At a strike the incoming impulse and the motion it displaces
enter both the mode and a short-lived travelling component. Subtracting
the latter gives a continuous start at the pickup. A quiet tap can take
away only a little of a loud stroke. The old and new energies weight
the change of pitch and decay in each mode. The same principle keeps
a light touch from restarting a kick's pitch slide or changing the
swing of a whole cymbal. Moving the foot still changes both hat plates.
Changing tension rotates a pole without lengthening it.

Dynamics sets the level law. Even at zero, velocity still affects contact
area, tension and the balance of tip and body. A ghost key always applies
a lighter, quieter stroke. Variation moves the stick, force, tuning and
sustain around that gesture. Each piece has its own seeded streams and
control clocks. An edit to a hat pattern cannot reroll the ride. Even at
zero variation, pressure left in the heads, rebounds of the wires and
the phase of a plate matter.

### Heads and wires

The pitch of a [head](../../plugins/cairn/script/head.h) relaxes in two
stages. The first pressure lobe of a kick depends on the relative phases
of the two faces. The lower head of a large tom rings on as the extra
loss at wide excursions falls away. The two intermediate toms interpolate
between the measured floor and rack toms, with geometric spacing in pitch.
The snare heads share controls but keep their own tuning, hoops and wires.

The bottom head loads the strainer in two stages. A soft stroke takes
longer to pick up the slack unless the wires are already moving.
Three bundles return waves at different times. Tightening the strainer
makes those waves travel faster and shortens the rattle from the next
stroke. As the bottom head tilts, it presses one outer bundle into the
bed and lets the other go. A light stroke excites mostly the long coils.
At higher forces the short bends at the ends of the wires start hitting
the head. The collisions thin out as the wires lose contact.

The two overheads hear the first pressure wave from a snare nearly
together. Reflections from the shell widen the sound. The shallow drum
also sends its low modes to the opposite overhead about 28 ms later.

The kick and toms can also excite the first strainer. This sympathetic
rattle belongs to the Snare pair, so it can be heard there in solo.
Explicitly muting the source prevents fresh excitation. Setting Wires
to zero lifts both beds during a stroke. A bare-head key lifts just
its own. Striking with the wires off gives the lower head more travel.
That changes the phase of the first pressure lobe and lets the
fundamental ring longer.

### Bronze

[Plate motion](../../plugins/cairn/script/bronze.h) starts with the
[pressure from the stick](../../plugins/cairn/script/contact.h) and,
on the large edges, a dispersing packet of
bending waves. A tip on the ride leaves a brief note in the wood.
Underneath it the metal flexes, most strongly on the bell. The two
overheads hear that first pressure lobe at different times. On each
china the upturned edge recoils about 1.5 ms into the stroke. The right
overhead hears it first on key 52 and the left on key 33. Tuning the
plate leaves the pitch of the stick alone.

Uneven thickness splits the two orientations of each prominent mode.
There are 42 pairs on each ride, 38 on each crash or china and 44 on
the two halves of the hat together. Hitting the dome of the bright ride excites
short rings near 7.5 and 11.2 kHz. Striking further out favours a
longer ring near 9.1 kHz. On the dark ride the two overheads hear a
narrower stereo image of the 2.3 kHz dome mode. Two lower notes near
620 and 642 Hz carry from one bow stroke into the next. A further
[96 weaker modes](../../plugins/cairn/script/spokes.h) per plate have
irregular spacings and different losses. Four scattering paths with
passive dispersive junctions supply the dense upper wash. Rocking changes
both the projected level and the speed towards the pickups. The lobes of
a mode can move in opposite directions.

The rim of a large crash first bends under the stick. A sharp wave
runs along the edge before the low flex crosses the plate. The whole
sheet then tilts on the mount. A light touch leaves the middle ring
clear, near 2.55 kHz on the first crash and 1.65 kHz on the second.
At larger excursions the lower modes feed more of their energy into
the high wash and die away sooner.

The small bell has two overlapping returns near 1.8 kHz. One radiates
quickly and the other rings on as the pitch settles near 1792 Hz.
Much slower motion remains in the turned edges of the chinas after
the hiss has faded.

The endpoints of Pedal on key 26 reach the fixed closed and open strokes.
The controller keeps acting during the ring. A light touch on an open
hat brings out a ring near 626 Hz. A harder stroke flexes the whole rim
near 450 Hz. Short waves near the clutch move through a smaller arc.
Their more stable pitch is most audible under the tip of the stick.
Closing the foot loads both rims onto the stand. A narrow gap brings
them together as the rocking subsides. At wider openings a glancing
touch throws a short spray of high waves over the ring. The stroke
angle changes how long the upper plate can keep reaching the lower one.
Closing the gap can spend some of the remaining energy in a slap.
Moving a silent pedal alone is silent.

The chick and foot splash start with pedal travel. After the splash
the lower plate answers as the foot lifts. Uneven contact bends it
more strongly and a low note near 398 Hz carries on for several seconds.
The chick closes the edge, leaving a few high modes ringing where the
contact falls near a node.

## Microphones and outputs

The main stereo output and eight stereo pairs run at the host rate, with
zero latency and no oversampling. In order, the pairs are Kick, Snare,
Toms, Hat, Rides, Crashes, Colour and Room. All start on the main mix.
The mixer switches a strip between the mix, both destinations and just
its own pair. Shift-click applies that choice to all eight strips.

1. The close pickup and the overheads share a centre signal. The spaced
   pair also hears a short path past each shell. Negative Width reverses
   the perspective. Zero folds the pickups to mono before strip balance.
   Width acts once on each pair. The source positions exciting the room
   stay fixed when the listener changes sides.
2. The fader, stereo balance and monitor gate precede the room send.
   Solo keeps the selected sources and their sends. Soloing Room cuts
   the dry returns while the selected sources still excite the room.
   A direct-only strip can still feed the main mix through Room.
3. Four early paths lead into an eight-path [room](../../plugins/cairn/script/room.h).
   Each path loses the same energy per unit of travel. Changing Room Decay
   leaves the first reflections in place. Room Air sets the high-frequency
   loss. The return has its own balance, level, monitor and output.
4. Only the main pair passes through the parallel compressor, Output
   and a soft peak limit. With Glue at zero and Output at unity, the
   stem sum reconstructs the main signal below the protection knee.
   The strip meters read before routing. The two peak meters read the
   final mix.

Tuning, sustain and playing controls take effect on the next stroke,
apart from the live pedal and strainer release. Mixer changes ramp.
The control intervals belong to the vibrating pieces. Rendering a busy
bar in blocks of 1, 61 or 4096 frames gives identical samples on all
nine pairs. The processor test exercises those splits and the direct
outputs. [`plugins/stock/response/cairn.py`](../../plugins/stock/response/cairn.py)
checks pitch, transient timing, pedal travel, choke depth, wire release,
dynamics, stereo, routing and the editor through the built plug-in.

## Reference and limits

The reference is **The Salamander Drumkit v1** by Alexander Holm,
[CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/). Its
overheads capture a birch stave kit with an 18-inch kick, 12-inch rack
tom, 14-inch floor tom, and two 14-inch snares, 5 and 6 inches deep.
The [fit tools](../../plugins/cairn/fit/README.md) measure the recordings
locally. The instrument ships equations and fitted parameters. It needs
no recordings, sampled responses or stored spectra.

The median low pitch in hard recorded strokes moves as follows. Time
starts just before the attack. The points are centres of short analysis
windows. The resting pitch is the asymptote used by the model.

| Stroke | Early pitch | Later pitch | Rest |
|---|---:|---:|---:|
| Hard kick | 64.0 Hz at 13 ms | 40.8 Hz at 330 ms | 40.6 Hz |
| Round kick | 69.0 Hz at 13 ms | 40.9 Hz at 330 ms | 40.6 Hz |
| Floor tom | 83.7 Hz at 15 ms | 60.5 Hz at 950 ms | 60.3 Hz |
| High tom | 161.0 Hz at 8 ms | 134.1 Hz at 950 ms | 134.0 Hz |

A quiet floor tom starts near 69 Hz and reaches the same 60.5 Hz.
A hard strike on the first crash brings the low edge wave to its left
overhead around 11 ms. The second crash favours the right around 13 ms.
The two rides instead have high, short contact peaks before the wash.
Those differences survive a change of level.

The source has many takes at a few strengths, each peak-normalised.
Velocity between layers, the relative playing levels and the space
between the microphones are interpretations. The comparison performances
use the same note events with rotating recorded takes and with Cairn.
The backbeat and swung passages agree within 0.2 dB in overall RMS and
3 dB in each of nine broad bands at the factory settings. That agreement
does not extend to every isolated hit. The recorded ride tips vary more,
the wire tails flutter less regularly, and the wash of a real crash has
more independent motion. In the recorded catches the drummer often
swells into the grip, even before the hand lands. Cairn starts with a
regular stroke and responds when the hand arrives. The room uses
estimated reflection times and losses. Two overhead channels leave the
original geometry uncertain.

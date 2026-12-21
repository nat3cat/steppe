# Modules

The modules of Steppe's modular racks (ADR-0062, `docs/specs/rack.md`). A
module is one C++ file in the DSP script language, a struct deriving from
`Module`: its ports, its knobs and its `process()`. Steppe compiles a module
the moment it is saved; stock modules are also compiled into the app.
Sharing a module is sharing its file. The language: `skill/guides/modules.md`.
The rules for this folder: `AGENTS.md`.

```cpp
#include <supple/script.h>

struct Fold : Module {
    static constexpr ModuleInfo info = {.name = "Fold", .id = "com.example.fold",
                                        .tags = {"waveshaper"}};
    Input in = audioIn("In").help("What it folds.");
    Param folds = percent("Folds", 30).help("How far past the edge the wave folds.");
    Output out = audioOut("Out").help("The folded wave.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i)
                out[c][i] = sin(in[c][i] * (1 + 8 * folds.at(i, c)));
    }
};
```

## Stock modules

Start with the question you want to ask the patch. The 15 sections below
match the rack browser. Each links to the complete source of its modules.
Use the short keys in `rack.patch` or type one in the browser. Their full
IDs start with `com.suppleaudio.rack.`.

- [From a pulse to a score](../docs/guides/rack-recipes.md) builds a pedal,
  makes a self-playing band and prints four tracks of editable notes.
- [The generated reference](../skill/generated/rack-modules.md) lists every
  port, knob, unit and preset. [The rack manual](../docs/guides/manual.md#racks)
  covers patching and performance.
- The host supplies **In**, **Out**, **Notes**, **Note Out**, **Mod Out**,
  **Transport** and **Plugin**. Their [connections](../docs/specs/rack.md)
  lead out of the rack into the rest of the session.

### First cables

A pitch of zero plays C4. Add one for an octave or 1/12 for a semitone.
Patch pitch, gate and velocity together to preserve phrasing. A short
trigger starts a pluck. A long gate can also sustain an envelope. Mono
signals play across a chord. A cable carries up to 16 channels. Multiple
cables into a jack add, and Out sums the voices. Leave room for the loudest
chord. A cable back around a loop is dashed and introduces one sample of
memory. Bring its gain up slowly.

### Where to start

- [Clocks & rhythm](#clocks--rhythm) (14)
- [Composition](#composition) (14)
- [Pitch & harmony](#pitch--harmony) (14)
- [Motion & chance](#motion--chance) (12)
- [Performance](#performance) (5)
- [Oscillators & sources](#oscillators--sources) (11)
- [Physical models](#physical-models) (5)
- [Circuit parts](#circuit-parts) (16)
- [Filters & shaping](#filters--shaping) (16)
- [Gain & dynamics](#gain--dynamics) (4)
- [Delay & space](#delay--space) (8)
- [Sampling & spectrum](#sampling--spectrum) (6)
- [Math & logic](#math--logic) (12)
- [Routing & voices](#routing--voices) (12)
- [Analysis](#analysis) (4)

### Clocks & rhythm

How do two players affect one another? Send two divisions of Ratios to
Flam Window. Play a low drum on a pair and a different rim on each
miss. Widen the window as the piece opens up. Try **Counterweights**.

| Source | Short key | Use |
|---|---|---|
| [Accent Pair](stock/accent.cpp) | `accent` | Shape two rhythms by the strength each player regains between strikes. |
| [Beat Bridges](stock/breakbeat.cpp) | `breakbeat` | Move hits between two editable rhythms, splitting and merging on the way. |
| [Clock Tree](stock/divider.cpp) | `divider` | Divide a clock in parallel or in stages, with a pickup before the slow pulse. |
| [Echo Sieve](stock/sieve.cpp) | `sieve` | Grow a rhythm from echoes and play the hits each generation gains or loses. |
| [Flam Window](stock/coincidence.cpp) | `coincidence` | Pair nearby strikes, catch the misses and measure who played ahead. |
| [Gate Delay](stock/gatehold.cpp) | `gatehold` | Delay gates with their velocity and keep, replace or extend their duration. |
| [Kit Writer](stock/kit.cpp) | `kit` | Turn six rhythms into one drum part to capture, play or send to an instrument. |
| [Meter Wheel](stock/wheel.cpp) | `wheel` | Build an uneven meter from four groups and rotate their order on each bar. |
| [Necklace](stock/necklace.cpp) | `necklace` | Gather an even rhythm into clusters and turn it a little further each lap. |
| [Pulse Bank](stock/pulsebank.cpp) | `pulsebank` | Conduct a clock from the song, a tapped tempo or an external beat. |
| [Pulse Density](stock/density.cpp) | `density` | Turn a changing level into a measured share of ticks, singly or in groups. |
| [Ratchet Roll](stock/burst.cpp) | `burst` | Fit a swelling or accelerating roll into a fixed time or a measured beat. |
| [Ratios](stock/ratios.cpp) | `ratios` | Run two polyrhythms over different beat spans and catch their phase crossings. |
| [Shuffle](stock/shuffle.cpp) | `shuffle` | Push or drag three subdivisions inside a beat by moving the timing marks. |

### Composition

Can a phrase conduct the band? Send Motif Book's pitch and gate to Phrase
Watch. Its Found, Mirror and Back outputs can cue three different players
in any key. Try **Bellwether**. For larger sections, use Cue Sheet to
change who plays and which gestures Scenes recalls in **Paper Theatre**.

To teach the rack a tune, open **Second Nature** and play C D C E C G.
After You has heard three ways out of C. Increase Order from one to two.
Now D C leads to E and E C leads to G. Use Fork to signal the moments
where it has a choice.

| Source | Short key | Use |
|---|---|---|
| [After You](stock/afteryou.cpp) | `afteryou` | Learn which notes follow one another and improvise a reply on a second clock. |
| [Cell Garden](stock/garden.cpp) | `garden` | Grow a drum score and a sliding melody from a row of cells and a local rule. |
| [Cue Sheet](stock/cue.cpp) | `cue` | Arrange eight timed cues, queue live jumps and preview the next scene before it arrives. |
| [CV Loom](stock/loom.cpp) | `loom` | Play a grid of CV with two clocks and slide between neighbouring cells. |
| [CV Tapehead](stock/tapehead.cpp) | `tapehead` | Overdub a ring of CV samples and scrub two read heads across it at any speed. |
| [Event Album](stock/memory.cpp) | `memory` | Reorder the last 32 played notes, keeping their velocities and a CV with each one. |
| [Guided Walk](stock/walk.cpp) | `walk` | Improvise between two notes, steering each step while landing exactly on the chosen goal. |
| [Motif Book](stock/motifs.cpp) | `motifs` | Write four notes and arrange eight playable variations into a miniature score. |
| [Mutation](stock/mutation.cpp) | `mutation` | Cut, reverse or trade pieces of a recorded theme and bring back the original on cue. |
| [Painted Paths](stock/paths.cpp) | `paths` | Paint notes, velocity and an independent CV loop, then play them from any step. |
| [Phrase Watch](stock/phrasewatch.cpp) | `phrasewatch` | Cue a new part when a melody returns, turns upside down or plays backwards. |
| [Route Book](stock/routebook.cpp) | `routebook` | Choose paths between four scenes, then retrace every turn to play the journey backwards. |
| [Seedbed](stock/seedbed.cpp) | `seedbed` | Grow melodies between four fixed notes and let a cycle of variations return home. |
| [Turnstile Maze](stock/maze.cpp) | `maze` | Follow arrows through a melody and let each tile turn as you leave it. |

### Pitch & harmony

Give the melody and accompaniment one Key Ring. Send its scale to Degree
Stack, keep the chord changes small with Voice Lead, then pass the parts
between players with Hocket. For a chord outside equal temperament, open
**Three Bridges** and drag the point on Ratio Lattice.

| Source | Short key | Use |
|---|---|---|
| [Arpeggio](stock/arpeggio.cpp) | `arpeggio` | Pick a path through a chord and hear a second line trace it from the other end. |
| [Chord Pull](stock/chordtones.cpp) | `chordtones` | Draw a melody into a chord, or let each suspension resolve on a later beat. |
| [Contrary](stock/contrary.cpp) | `contrary` | Reflect a melody in scale steps and let its answer enter on a different rhythm. |
| [Degree Stack](stock/degrees.cpp) | `degrees` | Harmonize a line in any scale, with the player on top, inside or in the bass. |
| [Equal Divisions](stock/tuning.cpp) | `tuning` | Divide any period into equal steps and play it by pitch or one key per step. |
| [Hocket](stock/hocket.cpp) | `hocket` | Pass notes between two players, from alternating a melody to trading chord parts. |
| [Key Ring](stock/keyring.cpp) | `keyring` | Build a scale, rotate its modes and share every degree on one pitch cable. |
| [Memory Chord](stock/round.cpp) | `round` | Gather a chord from the notes of a melody and replay its intervals under a new root. |
| [Pure Intervals](stock/interval.cpp) | `interval` | Tune each note to a small frequency ratio above a bass line or the lowest held key. |
| [Ratio Lattice](stock/lattice.cpp) | `lattice` | Play three neighbouring points on a grid of pure ratios and temper them by ear. |
| [Strum](stock/strum.cpp) | `strum` | Brush through a chord on a beat or drag a pick across individual strings with CV. |
| [Transpose](stock/transpose.cpp) | `transpose` | Transpose by semitones or an exact ratio and follow the motion of a second line. |
| [Triad Moves](stock/pivot.cpp) | `pivot` | Change one note of a triad at a time and see where each move would take it. |
| [Voice Lead](stock/voicing.cpp) | `voicing` | Find smooth inversions by keeping common tones and moving the other parts together. |

### Motion & chance

Let the motion have a memory. Compare the mean of Flock with one of its
voices. As the voices lock together, use Unity to open a filter. For a
random decision with a definite end, deal a Ticket Bag until it empties.

| Source | Short key | Use |
|---|---|---|
| [ADSR](stock/adsr.cpp) | `adsr` | A curved envelope generator for held notes, single hits and repeating contours. |
| [Chaos Field](stock/chaosfield.cpp) | `chaosfield` | Clock two linked rotors from repeating figures into chaotic motion. |
| [Flock](stock/flock.cpp) | `flock` | Let a group of LFOs drift, pull into unison or settle into a travelling wave. |
| [Follower](stock/follower.cpp) | `follower` | Follow audio level to open a gate, duck another sound or catch each attack. |
| [Gate Branches](stock/branches.cpp) | `branches` | Split gates three ways by weight, encourage streaks or cap how long a run can last. |
| [Glide](stock/glide.cpp) | `glide` | Slew a melody or CV, with a separate bend signal and a pulse on arrival. |
| [LFO](stock/lfo.cpp) | `lfo` | Spread seven moving shapes across voices, free, in song time or driven by phase. |
| [Loop Envelope](stock/segments.cpp) | `segments` | Draw a five-part envelope and let the middle two points rock back and forth. |
| [Pendulum](stock/pendulum.cpp) | `pendulum` | Pull and release two linked pendulums to trade motion between a pair of controls. |
| [Sample Window](stock/sample.cpp) | `sample` | Sample and hold a step, track a gate or catch the mean and extremes inside it. |
| [Ticket Bag](stock/dice.cpp) | `dice` | Draw one of six values without replacement and decide how often each one can appear. |
| [Wander](stock/wander.cpp) | `wander` | Explore a smooth random curve with finer ripples, a slope output and seamless loops. |

### Performance

Separate the score from the controls you want to play. Send the four
outputs of Scenes to different destinations. Use one Macro knob to set
how quickly the next scene arrives. A wired Macro is also playable from
the channel's FX chain.

| Source | Short key | Use |
|---|---|---|
| [Cast](stock/cast.cpp) | `cast` | Paint who plays in each scene and let held notes finish across a scene change. |
| [Gesture Tape](stock/gesture.cpp) | `gesture` | Record two CV gestures together, then loop, reverse or scrub them by phase. |
| [Macro](stock/macro.cpp) | `macro` | Eight performance knobs you can play together by drawing across the strip. |
| [Scenes](stock/scenes.cpp) | `scenes` | Recall four banks of CV and let the lanes arrive together or chase one another. |
| [Vector Pad](stock/vectorpad.cpp) | `vectorpad` | Play two controls with one touch and crossfade four voices at the corners. |

### Oscillators & sources

Choose the clock of a waveform separately from its shape. Send Phase
Rotor to the phase inputs of two Wave Sketches, one straight and one bent.
Use a single short Strike to excite a bank of pitched resonators.

| Source | Short key | Use |
|---|---|---|
| [FM Operator](stock/fm.cpp) | `fm` | Shape one sine with another and chain operators into your own FM algorithms. |
| [Impact](stock/impact.cpp) | `impact` | Bend a drum tone up or down and send the same pitch sweep to another oscillator. |
| [Partials](stock/partials.cpp) | `partials` | Mix sixteen harmonics, sweep a band through them and take odd or even tones apart. |
| [Particle Rain](stock/particle.cpp) | `particle` | Scatter ringing drops in stereo and patch each drop's note into another voice. |
| [Phase Rotor](stock/rotor.cpp) | `rotor` | Multiply, divide or reverse a cycle and send its phase to other oscillators. |
| [Pitch Prism](stock/prism.cpp) | `prism` | Move eight tones past a steady pitch, from beating unison to endless octave glides. |
| [Pulsar](stock/pulsar.cpp) | `pulsar` | Repeat a short packet of sound at one pitch while its center sings at another. |
| [Static](stock/static.cpp) | `static` | Blend five noise colors, link the stereo channels or replay a texture on each gate. |
| [Strike](stock/strike.cpp) | `strike` | Hit a surface with a solid pulse and a brush of noise, then let the mallet bounce. |
| [VCO](stock/vco.cpp) | `vco` | Five band-limited waves share hard sync, pulse width and through-zero FM. |
| [Wave Sketch](stock/table.cpp) | `table` | Draw two repeating waves and move between them with a knob or cable. |

### Physical models

What changes when a sound drives another sound? Patch audio into Wire
or Resonant Plate and play the pitch from Notes. Compare the bridge and
pickup, or the near and far sides of the plate. Put Voice Pool before
the model if the next note should leave the previous one ringing.

| Source | Short key | Use |
|---|---|---|
| [Friction Bow](stock/bow.cpp) | `bow` | Bow a string and send the changing friction force into another resonator. |
| [Reed Pipe](stock/reeds.cpp) | `reeds` | Blow a pressure-sensitive reed or feed another sound through the tuned air column. |
| [Resonant Plate](stock/plates.cpp) | `plates` | Strike a rectangular surface or play its sixteen resonances with incoming audio. |
| [Twin Heads](stock/membrane.cpp) | `membrane` | Play two drumheads coupled by air, with rattling wires against the lower skin. |
| [Wire](stock/wire.cpp) | `wire` | Pluck a tuned string or drive it with audio and move the pickup along its length. |

### Circuit parts

In **Copper & Pine**, follow Plate from one Triode through a Capacitor,
then follow Draw back to the supply. These blocks model particular
connections. Changing a load means setting its resistance or patching a
return signal. A downstream jack alone cannot load an upstream one.
Use Pickup before the first stage for an electric string model, or
replace the preamp with a Transistor Pair.

| Source | Short key | Use |
|---|---|---|
| [Bucket Brigade](stock/bucket.cpp) | `bucket` | Clock a charge delay from audio rates down to one event at a time. |
| [Capacitor](stock/capacitor.cpp) | `capacitor` | Couple amp stages, smooth a control or discharge a capacitor on a beat. |
| [Diode Pair](stock/diode.cpp) | `diode` | Clip each polarity with a different diode and patch out the conduction. |
| [Inductor](stock/inductor.cpp) | `inductor` | Ring a series RLC network and listen across any of its three parts. |
| [JFET Shunt](stock/jfet.cpp) | `jfet` | Pull a signal to ground with a JFET. Feed a follower into CV for compression. |
| [Op Amp](stock/opamp.cpp) | `opamp` | Amplify a difference with finite slew, bandwidth and supply rails. |
| [Optocoupler](stock/photocell.cpp) | `photocell` | Light a slow photocell for a low-pass gate, a pluck or a lingering control. |
| [Pickup](stock/pickup.cpp) | `pickup` | Load a guitar pickup with a cable and a volume pot before the first amp stage. |
| [Power Supply](stock/supply.cpp) | `supply` | Let several gain stages draw from one sagging rail and share its recovery. |
| [Rectifier](stock/rectifier.cpp) | `rectifier` | Separate the two halves of a wave for octave fuzz or independent processing. |
| [Resistor Pair](stock/resistors.cpp) | `resistors` | Mix two voltages through resistors, or leave B unpatched for a voltage divider. |
| [Speaker Cone](stock/speaker.cpp) | `speaker` | Move a virtual mic across a cone and patch the speaker motion back into the amp. |
| [Tone Stack](stock/tonestack.cpp) | `tonestack` | Tune a passive guitar amp network from the three pots down to the capacitors. |
| [Transformer](stock/transformer.cpp) | `transformer` | Saturate low notes in a magnetic core and take opposite secondary windings. |
| [Transistor Pair](stock/transistor.cpp) | `transistor` | Steer current between two BJTs for fuzz, phase splitting or a multiplying VCA. |
| [Triode](stock/tube.cpp) | `tube` | Drive a tube into cutoff, starve the plate or let a loud hit shift the grid bias. |

### Filters & shaping

Start with a response you can draw, or enter coefficients directly.
In Biquad the triangle shows the stable denominator region. Compare
the all-pass tap against the filtered signal. For parallel distortion,
try the three bands in **Split Rail**. **Second Nature** sends only the
Peaks from Rail Clipper into the reverb, so light notes stay close and a
harder pluck lights up the room.

| Source | Short key | Use |
|---|---|---|
| [Band Scanner](stock/bandbank.cpp) | `bandbank` | Scan a row of 16 tuned filters and patch each band on a polyphonic cable. |
| [Biquad](stock/biquad.cpp) | `biquad` | Set five coefficients, move the feedback pair inside its triangle and tap an all-pass. |
| [Bit Sampler](stock/bits.cpp) | `bits` | Crush samples to a clock and listen to the discarded detail on its own. |
| [Crossover](stock/crossover.cpp) | `crossover` | Split three bands with a flat sum and match a parallel path to their phase. |
| [Draw Curve](stock/curve.cpp) | `curve` | Draw a transfer curve for audio or CV and take its local slope as a signal. |
| [Filter](stock/filter.cpp) | `filter` | Sweep from low-pass through band-pass and high-pass to notch, or play a sine at cutoff. |
| [FIR Taps](stock/fir.cpp) | `fir` | Build a five-tap filter, delay by a sample or isolate the change since a tap. |
| [Peak EQ](stock/peak.cpp) | `peak` | Boost or cut a moving band and split it out for separate processing. |
| [Phase Ladder](stock/phasestage.cpp) | `phasestage` | Tap an all-pass chain or scan a moving pattern of one to four notches. |
| [Pole & Zero](stock/poles.cpp) | `poles` | Place a dip beside a resonance and take two versions with different phase. |
| [Rail Clipper](stock/clipper.cpp) | `clipper` | Set hard or soft clipping for each polarity and process just the discarded peaks. |
| [Sideband](stock/sideband.cpp) | `sideband` | Shift each partial by the same number of hertz and take both sidebands. |
| [Tilt EQ](stock/tilt.cpp) | `tilt` | Tip the bass and treble in opposite directions around a fixed pivot. |
| [Tuned Comb](stock/combline.cpp) | `combline` | Tune a comb to a note, split its teeth from the gaps and patch the loop. |
| [Vowel Plane](stock/vowelbank.cpp) | `vowelbank` | Move through vowel sounds with two controls and three tunable formants. |
| [Wave Folder](stock/folder.cpp) | `folder` | Fold a wave into rounded peaks and patch its odd and even parts separately. |

### Gain & dynamics

Build a compressor by sending Follower to Gain Map, its target through
Gain Timing and the resulting gain to a linear VCA. Share one detector
between both channels to link the stereo image. Try **Pressure Test**.

| Source | Short key | Use |
|---|---|---|
| [Gain Map](stock/dynamics.cpp) | `dynamics` | Turn a follower envelope into compressor and expander gains for a linear VCA. |
| [Gain Timing](stock/gaincell.cpp) | `gaincell` | Add attack, hold and release to a gain signal and link channels for stereo. |
| [Loop Guard](stock/feedback.cpp) | `feedback` | Build a feedback path with a DC blocker, a linked stereo limiter and a kill gate. |
| [VCA](stock/vca.cpp) | `vca` | Open one path as another closes, or reverse polarity with a bipolar signal. |

### Delay & space

Put a different processor on each return. In **Fire Escape** swap two
cables so echoes cross sides. In **Map Room** move the source before
lengthening the tail. Loop Guard in Gain & dynamics can protect a return
while you experiment.

| Source | Short key | Use |
|---|---|---|
| [Chamber](stock/chamber.cpp) | `chamber` | Grow a stereo reverb from eight circulating paths and hold its tail with a gate. |
| [Diffuser](stock/diffuser.cpp) | `diffuser` | Scatter attacks through four all-pass sections and tap the cascade as it grows. |
| [Fine Delay](stock/head.cpp) | `head` | Delay audio by fractional samples or tune a feedback loop to a note. |
| [Pitch Pair](stock/transposefx.cpp) | `transposefx` | Shift a signal up and down together, matching the splice to an optional root pitch. |
| [Scatter](stock/scatter.cpp) | `scatter` | Rotate four signals without changing total energy, even inside a reverb tank. |
| [Slip Deck](stock/timewarp.cpp) | `timewarp` | Pull stereo audio into reverse and catch up to the live signal right on cue. |
| [Turn Echo](stock/echo.cpp) | `echo` | Bounce stereo repeats across the room and patch effects into each return. |
| [Wall Taps](stock/taps.cpp) | `taps` | Drag a source around a room and patch the first reflection off each wall. |

### Sampling & spectrum

Feed a rhythm to **Cut Paper**. Compare the original rhythm with the
order of its slices. Feed a held sound to **First Snow** and listen for
the chord in the grains. Both examples take their source from an In.

In **Borrowed Body**, each new attack strikes a plate. Two Imprints
record the pickups and use their sound to filter the next hit. Replace
one pickup with a second In to use a cabinet impulse from another track.
Feed that impulse on playback. Disconnect Grab to learn the first sound
once, or patch a gate to decide exactly when to record. Each Imprint
holds up to 40 ms and clears on a restart. Its Dry jack matches the
filter delay of 128 samples at 48 kHz.

| Source | Short key | Use |
|---|---|---|
| [Grain Field](stock/grain.cpp) | `grain` | Scatter tiny cuts of live audio across stereo or play each one with a trigger. |
| [Imprint](stock/imprint.cpp) | `imprint` | Record a short impulse response and convolve another sound with it. |
| [Reel](stock/reel.cpp) | `reel` | Sample a live phrase, drag a loop on its waveform and play it with many heads. |
| [Slice](stock/slice.cpp) | `slice` | Slice a loop into beats, reverse or stutter the cuts and drive one or more Reels. |
| [Spectral Cut](stock/spectral.cpp) | `spectral` | Split audio into frequencies shared with a second sound and everything left over. |
| [Spectral Trail](stock/blur.cpp) | `blur` | Turn a chord into a cascade by delaying each band of frequencies separately. |

### Math & logic

Subtract two envelopes and watch the sign change. Compare that
difference with a threshold or use it as a pitch bend. A gate is a signal
too. Accumulate pulses, route the carry back or use it as a slower clock.

| Source | Short key | Use |
|---|---|---|
| [4x Return](stock/downsample.cpp) | `downsample` | Filter and unpack a 4x Send bus, with an aligned dry blend. |
| [4x Send](stock/upsample.cpp) | `upsample` | Oversample up to four voices for a memoryless shaper chain into 4x Return. |
| [Accumulator](stock/accumulator.cpp) | `accumulator` | Integrate a signal or add a step on each tick and fire at the boundary. |
| [Arithmetic](stock/algebra.cpp) | `algebra` | Calculate with any two signals, from ring modulation to envelopes in parallel. |
| [Bit Exchange](stock/binary.cpp) | `binary` | Turn CV into eight gates, replace individual bits and play the result as CV. |
| [Flip Flop](stock/latch.cpp) | `latch` | Store a gate, alternate on every hit or hold a decision until reset. |
| [Polar](stock/polar.cpp) | `polar` | Rotate two signals and convert between a pair of coordinates and phase. |
| [Powers & Logs](stock/powers.cpp) | `powers` | Curve an envelope, turn pitch into a ratio or translate between gain and dB. |
| [Range Map](stock/bounds.cpp) | `bounds` | Remap a voltage, then clip, wrap or reflect at the ends of the range. |
| [Scale & Offset](stock/affine.cpp) | `affine` | Attenuvert two signals, add constants and take their sum or difference. |
| [Truth Table](stock/boolean.cpp) | `boolean` | Patch AND, OR, XOR and NOT together or paint a custom rule for three gates. |
| [Window](stock/compare.cpp) | `compare` | Compare two moving voltages and catch entry into a narrow band. |

### Routing & voices

Keep the channels of a chord separate for as long as possible. Put a
different effect on each voice with Unpack and Pack. Use a pin on Pin
Matrix to send an inverted copy of one modulator to a second destination.

| Source | Short key | Use |
|---|---|---|
| [Crossfade](stock/blend.cpp) | `blend` | Blend two stereo paths and use the same fade weights elsewhere. |
| [Drum Map](stock/keysplit.cpp) | `keysplit` | Split keyboard notes into six velocity-sensitive triggers and a spare melody. |
| [Four Faders](stock/desk.cpp) | `desk` | Mix four parts with a separate effects send and a pan position per voice. |
| [Gather](stock/reduce.cpp) | `reduce` | Extract peaks, sums or one selected voice from a polyphonic cable. |
| [Mid & Side](stock/stereo.cpp) | `stereo` | Split stereo into centre and sides, insert a processor on either and rebuild. |
| [Pack](stock/pack.cpp) | `pack` | Join eight separate signals as voices, with room for a second bank. |
| [Panorama](stock/panorama.cpp) | `panorama` | Place each voice in stereo or move it among four speakers or delay lines. |
| [Pin Matrix](stock/crosspoint.cpp) | `crosspoint` | Mix four rows into four columns with signed gains at every intersection. |
| [Switchboard](stock/router.cpp) | `router` | Select one of four sources and send a second signal to the matching jack. |
| [Unpack](stock/unpack.cpp) | `unpack` | Separate the first eight voices and pass the rest to another Unpack. |
| [Voice Fan](stock/fan.cpp) | `fan` | Make a unison stack or give each voice a different place in a modulation cycle. |
| [Voice Pool](stock/allocator.cpp) | `allocator` | Turn one line into overlapping notes and give each decay its own voice. |

### Analysis

Follow a signal without breaking a patch. Branch a cable before and
after a circuit stage into Trace Scope, then compare its harmonics with
Spectrum Tap. Pitch Tracker turns a solo voice back into control signals
as in **Wire Choir**.

| Source | Short key | Use |
|---|---|---|
| [Pitch Tracker](stock/tracker.cpp) | `tracker` | Tune a guitar or play a synth with a single sung or plucked note. |
| [Poly Meter](stock/voltmeter.cpp) | `voltmeter` | See every voice and measure DC, RMS and peak level between two beats. |
| [Spectrum Tap](stock/analyzer.cpp) | `analyzer` | Drag across the spectrum to extract a control signal from a band of sound. |
| [Trace Scope](stock/monitor.cpp) | `monitor` | Compare two waveforms, plot a transfer curve or sync a sweep to a gate. |

### Working at 4x

Everything starts at the project's sample rate, including every factory
preset. FM Operator, Triode and Diode Pair each offer a 4x switch. For
a chain like Draw Curve into JFET Shunt, connect **4x Send** Bus through
the chain to **4x Return** Bus. Wire Dry directly between the two. Set
both switches to 4x. Dry keeps the blend aligned and lets the return
detect mismatched settings.

Each group of four channels now represents four moments of a single
voice. Use up to four voices. Use only operations that act independently
on each sample. Keep feedback, phase accumulators, smoothing of signal
history, filters, delays, channel mixing and other stateful processes
outside this pair.

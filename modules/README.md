# Modules

The modules of Steppe's modular racks ([ADR-0062](../docs/decisions/0062-modular-racks.md), `docs/specs/rack.md`). A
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
match the rack browser. Every module has a short key for `rack.patch` and
the browser's search: `vca` is the VCA, its source `stock/vca.cpp` and its
full ID `com.suppleaudio.rack.vca`.

- [From a pulse to a score](../docs/guides/rack-recipes.md) builds a pedal,
  makes a self-playing band and prints four tracks of editable notes.
- [The generated reference](../skill/generated/rack-modules.md) lists every
  module by its key, with its ports, knobs, units and presets.
  [The rack manual](../docs/guides/manual.md#racks) covers patching and
  performance.
- The host supplies **In**, **Out**, **Notes**, **Note Out**, **Mod Out**,
  **Transport**, **Align** and **Plugin**. Their [connections](../docs/specs/rack.md)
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

- [Clocks & rhythm](#clocks--rhythm)
- [Composition](#composition)
- [Pitch & harmony](#pitch--harmony)
- [Motion & chance](#motion--chance)
- [Performance](#performance)
- [Oscillators & sources](#oscillators--sources)
- [Physical models](#physical-models)
- [Circuit parts](#circuit-parts)
- [Filters & shaping](#filters--shaping)
- [Gain & dynamics](#gain--dynamics)
- [Delay & space](#delay--space)
- [Sampling & spectrum](#sampling--spectrum)
- [Math & logic](#math--logic)
- [Routing & voices](#routing--voices)
- [Analysis](#analysis)

### Clocks & rhythm

How do two players affect one another? Send two divisions of Ratios to
Flam Window. Play a low drum on a pair and a different rim on each
miss. Widen the window as the piece opens up. Try **Counterweights**.

### Composition

Can a phrase conduct the band? Send Motif Book's pitch and gate to Phrase
Watch. Its Found, Mirror and Back outputs can cue three different players
in any key. Try **Bellwether**. For larger sections, use Cue Sheet to
change who plays and which gestures Scenes recalls in **Paper Theatre**.

To teach the rack a tune, open **Second Nature** and play C D C E C G.
After You has heard three ways out of C. Increase Order from one to two.
Now D C leads to E and E C leads to G. Use Fork to signal the moments
where it has a choice.

### Pitch & harmony

Give the melody and accompaniment one Key Ring. Send its scale to Degree
Stack, keep the chord changes small with Voice Lead, then pass the parts
between players with Hocket. For a chord outside equal temperament, open
**Three Bridges** and drag the point on Ratio Lattice.

### Motion & chance

Let the motion have a memory. Compare the mean of Flock with one of its
voices. As the voices lock together, use Unity to open a filter. For a
random decision with a definite end, deal a Ticket Bag until it empties.

### Performance

Separate the score from the controls you want to play. Send the four
outputs of Scenes to different destinations. Use one Macro knob to set
how quickly the next scene arrives. A wired Macro is also playable from
the channel's FX chain.

### Oscillators & sources

Choose the clock of a waveform separately from its shape. Send Phase
Rotor to the phase inputs of two Wave Sketches, one straight and one bent.
Use a single short Strike to excite a bank of pitched resonators.

### Physical models

What changes when a sound drives another sound? Patch audio into Wire
or Resonant Plate and play the pitch from Notes. Compare the bridge and
pickup, or the near and far sides of the plate. Put Voice Pool before
the model if the next note should leave the previous one ringing.

### Circuit parts

In **Copper & Pine**, follow Plate from one Triode through a Capacitor,
then follow Draw back to the supply. These blocks model particular
connections. Changing a load means setting its resistance or patching a
return signal. A downstream jack alone cannot load an upstream one.
Use Pickup before the first stage for an electric string model, or
replace the preamp with a Transistor Pair.

### Filters & shaping

Start with a response you can draw, or enter coefficients directly.
In Biquad the triangle shows the stable denominator region. Compare
the all-pass tap against the filtered signal. For parallel distortion,
try the three bands in **Split Rail**. **Second Nature** sends only the
Peaks from Rail Clipper into the reverb, so light notes stay close and a
harder pluck lights up the room.

### Gain & dynamics

Build a compressor by sending Follower to Gain Map, its target through
Gain Timing and the resulting gain to a linear VCA. Share one detector
between both channels to link the stereo image. Try **Pressure Test**.

### Delay & space

Put a different processor on each return. In **Fire Escape** swap two
cables so echoes cross sides. In **Map Room** move the source before
lengthening the tail. Loop Guard in Gain & dynamics can protect a return
while you experiment.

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

### Math & logic

Subtract two envelopes and watch the sign change. Compare that
difference with a threshold or use it as a pitch bend. A gate is a signal
too. Accumulate pulses, route the carry back or use it as a slower clock.

### Routing & voices

Keep the channels of a chord separate for as long as possible. Put a
different effect on each voice with Unpack and Pack. Use a pin on Pin
Matrix to send an inverted copy of one modulator to a second destination.

### Analysis

Follow a signal without breaking a patch. Branch a cable before and
after a circuit stage into Trace Scope, then compare its harmonics with
Spectrum Tap. Pitch Tracker turns a solo voice back into control signals
as in **Wire Choir**.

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

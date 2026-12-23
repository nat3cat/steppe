# Fitting the instruments in saved sessions

[Rowan](rowan.md), [Larch](larch.md), [Spruce](spruce.md) and [Drumlin](drumlin.md)
are [session readers](session-readers.md). These are the methods and listening
checks for maintaining their sound. See [fitting](fitting.md) for the stock
instruments.

## Rules

- **No recording enters the repository**, nor anything taken from one: no sample, impulse response,
  wavetable or spectrum. Recordings stay in a folder outside. What goes into the script is
  equations, constants and a few anchors along the keyboard.
- **Original work.** Write from the physics and your own measurements, never from another product's
  code. The script is MIT.
- **Read the licence before measuring**, and take only recordings whose licence allows commercial use.
  Drumlin's first sounds and a finished electric piano were dropped for their sources' terms.
- **Credit the source.** Title, author and licence go into the instrument's spec,
  [THIRD_PARTY.md](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to) and
  `plugins/stock/NOTICES.txt`, which ships beside every stock plug-in.
- **No maker's name** in a parameter, a patch or the editor, and in a document only in a source's
  title: "an old saloon upright".
- **A person decides.** Measurements catch most faults and miss some that matter. Nothing ships
  before somebody has compared it with the recording by ear.

## Three ways to fit

**Curves of one mechanism**, for a pitched instrument. One mechanism plays every note, so measure how
it changes over keys and strengths, choose equations that behave that way, and fit a handful of
smooth curves. Never fit a note alone: the curves must also play the keys that were not recorded.

| Measure | It gives |
|---|---|
| each key's pitch, the stretch, the glide after a hard attack | tuning |
| partials against `f(k) = k·f₀·√(1 + B·k²)` | stiffness `B` per key or string |
| beating of the low partials | how far a key's strings are apart |
| levels of partials 1 to 16 by strength | tilt, the place and width of the contact |
| harmonics that grow with level, a lopsided peak | pickup or body |
| each partial's decay, in two stages | loss, prompt share and aftersound, dampers |
| what is left after taking the partials away | knock, clank, thump |
| level, time and likeness between channels, at the attack and later | microphones and pan |
| early reflections, decay by band | the room |

**Search**, for percussion whose pieces share nothing. The engine itself is in the loop: set what can be
set from the recordings directly, then let CMA-ES refine a few parameters at a time against all takes
of a layer together, so that the result lies among them and does not copy one. It needs a **ring
penalty** beside the usual scores. Errors averaged over bands do not see one invented whistling
partial, and an ear hears nothing else.

**Direct measurement**, where the engine's parameters can be read off a recording, as for Drumlin's
cymbals. It is faster and closer than a search. Use one take and never an average, which smears
narrow partials.

[The fit tool's README](../../plugins/legacy/drumlin/fit/README.md) describes the last two in full.

## The engine

| Way | Used by | Good at | Costs |
|---|---|---|---|
| bank of phasors | Larch, Spruce, Drumlin | exact partials, strings and decays | grows with partials × voices: drop quiet ones |
| delay loops | Rowan | any number of partials, pickups, slides | hard to keep stable while they move |
| overlapping frames | Drumlin's cymbals | a thousand partials and noise | slow to start: needs a bridge |

**The budget is one block**: 128 frames at 96 kHz are 1.33 ms, in a debug build. The worst block should
stay under 0.5 ms when a chord is struck and under 0.8 ms for sixteen keys under the pedal.
`clap-worstblock` measures it, `clap-bench` the average. When this was last measured, the worst
block for a chord was between 0.4 and 0.5 ms.

The worst block is nearly always the one with the note-ons in it, so a note may not cost more for
being low or rich:

- do in `prepare()` what depends only on the sample rate;
- never fill a string's whole delay at the start; read from the shape until it is written;
- spread frames over the voices that need them, and control over ticks of 16 or 32 frames, ramped in
  between;
- keep rooms in rings whose length is a power of two.

**Oversampling** is a parameter, off by default, that restarts the plug-in. It is only there where a
curve aliases audibly, and is never chosen from the sample rate, or a session would sound and be
delayed differently at each. Pass `LATENCY "Oversampling"` to `stock_plugin(...)`, so that the smoke
test exercises the restart.

## What goes wrong

- **Clicks.** A pickup that senses speed turns every step in a string into one. Ramp chokes, limit
  how fast a loop's gain and length move, and let a stolen voice play out a few milliseconds,
  mirrored and faded. Never hold its last sample.
- **Blocks.** Whatever voices share (LFOs, the pedal, control ticks) moves by frames. No voice reads
  another's state from the middle of a block: go through a bus.
- **Chance** is seeded by key, strength or the count of strokes.
- **Filters that move** must be ones that stay passive while they do; a plain all-pass does not.

What single notes at equal peak do not show, and a listener hears at once: brightness in played
music, knock and clank in chords, how the velocities feel under the hand, narrow rings, and the
headroom of dense passages. So render a progression, a run and a groove, and listen to them beside
the recording.

## The order of work

1. **Measure**, in a folder outside the repository. One Python module measures the recordings now and
   the plug-in's renders later, so that both are measured alike. Write down the curves, the model and
   why it was chosen.
2. **Build the engine** as a stock script ([changing one](../../plugins/README.md#changing-one)). Make
   the measured instrument the middle or the 100 % of every control.
3. **Close the loop.** Render the built plug-in at the recorded keys and strengths, measure, and
   compare by register: pitch, stiffness, level, spectrum, envelope, stereo, transients. Correct the
   curves, not single notes.
4. **Hold the character** in `plugins/stock/response/<name>.py`: tuning, balance, range, the order of
   decays, what each control does.
5. **Draw the editor** after the sound is settled, from pictures of the kind of instrument, without
   touching the DSP.
6. **Listen**, then write the spec: what is modelled and why, and how close it came.

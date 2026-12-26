# Fitting an instrument to recordings

A recording tells us how an instrument responds to one particular gesture.
A player also needs the notes between the recorded keys, the effect of a second
stroke on a moving surface, the sound of a released damper and a way to change
the instrument. Those are good tests of what the fit explains.

The [stock instruments](stock-plugins.md#keys-strings-and-drums) below generate
sound from motion, excitation, loss and radiation. Their scripts contain
equations and fitted constants. They need no recordings, impulse responses,
waveform cycles or sampled spectra. The measurements and comparison renders
stay local. [Session readers](legacy-fitting.md) have their own fitting notes.

## Sources

Read the terms in the bank before measuring. Use sources that permit
commercial use. Give the title, author and licence in the instrument spec,
[the credits](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)
and [the notices](../../plugins/stock/NOTICES.txt) that ship with the modules.
Keep maker names out of controls and patches. The instruments, drawings and
fit programs are original MIT work.

| Instrument | What the recordings help identify | What to listen for |
| --- | --- | --- |
| [Linden](linden.md) · [fit](../../plugins/linden/fit/README.md) | Stiffness, hammer contact and string pairs on the three frames | An outline of wood behind the note, two slopes of decay, pedal changes in a chord |
| [Firefly](firefly.md) · [fit](../../plugins/firefly/fit/README.md) | Reed travel across a pickup and the electric grand's wire scale | The change in bite as a hard note dies away |
| [Grove](grove.md) · [fit](../../plugins/grove/fit/fit.py) | Pipe families and division balances at two registrations | The start of a reed and the pitch heard below the pedal note |
| [Strata](strata.md) · [fit](../../plugins/strata/fit/README.md) | String dispersion and the two pickup positions | The first few sharp cycles of a hard pluck and the release into a shift |
| [Cairn](cairn.md) · [fit](../../plugins/cairn/fit/README.md) | Drumhead tension, wire contact, metal and overheads | A soft hit after a loud one, a bell hit during a wash and the closing foot |
| [Canopy](canopy.md) · [fit](../../plugins/canopy/fit/README.md) | Body modes and the movement of individual and section partials | Changes of bow, the beginning of vibrato and the difference between unison and chorus |
| [Dew](dew.md) · [fit](../../plugins/dew/fit/fit.py) | Loss in two directions, contact and coupling through the bridge | The sound left when the hand stops a group of strings |
| [Zephyr](zephyr.md) · [fit](../../plugins/zephyr/fit/README.md) | Attack, radiation and motion across the compass of each pipe | Whether air and pitch arrive together, a slur across a register change |
| [Aurora](aurora.md) · [fit](../../plugins/aurora/fit/README.md) | Bell and mute loads and how the balance of harmonics changes with pressure | The transition between lip noise and a centred pitch, a quiet high entry |
| [Flint](flint.md) · [fit](flint.md#checking-the-fit) | Impact, mode shape, damping and radiation of each desk | Bar pitch after the mallet leaves, the changing surface under a roll |
| [Rime](rime.md) · [fit](rime.md#checking-the-fit) | Suspended metal, membrane modes and moving friction contacts | Which resonance takes over as a bow turns, how a hard gong strike blooms |

## Estimating the mechanism

**Identify the performance first.** Check the sounding pitch against the map,
including transposing instruments and filename conventions. Put alternate
takes of a note at the same strength in one group. Where the microphone files
are peak normalized, the layer order can carry more information about force
than the file levels. Keep the onset, the room and any key-up in separate
measurement windows. Preserve both microphone signals. Summing before a
pitch measurement can erase the fundamental.

**Separate motion from what reaches the microphone.** A dip that moves as
the player changes fret suggests a plucking or pickup position. A peak
that stays put may belong to the body or the room. A partial that dies
away in one channel while growing in the other can be beating. Test the
explanation on more than one string, register and force. Measure the
residual after the periodic sound has been accounted for. The instant
of a pick leaving a string and a long breath need different sources of
irregular motion.

**Fit families of gestures together.** Infer a string scale, a set of
losses or a pickup law with enough freedom to follow the data. Listen to
the interpolation by playing between anchors. A new extrapolation such as
a mute, pedal linkage or individual pipe rank inferred from a mixed stop
combination is a design choice. The individual specs distinguish these
choices from measured properties. A take used to choose a constant is a
calibration case. Replaying it measures agreement on that case. It cannot
establish accuracy on an unseen instrument.

## Repeating a listening test

[The pair renderer](../../plugins/common/fit/pairs.py) uses the instrument's
own [map reader](../../plugins/common/fit/banks.py) and runs the built CLAP in
a private sandbox. It needs Python 3.10 or later, NumPy, SciPy and SoundFile.
Set `BANKS` to the directory containing the unpacked banks and choose a new
private output folder for each pass. With a Linux development build, try

```sh
pairs=plugins/common/fit/pairs.py
sandbox=build/dev/host/sandbox/steppe-sandbox
python3 "$pairs" "$BANKS" zephyr --list
python3 "$pairs" "$BANKS" zephyr --group 'oboe-*' --count 3 --blind 501 \
  --sandbox "$sandbox" --out build/oboe-listen
```

Each WAV plays the same condition twice with a short pause. Without
`--blind` the recording comes first. With it, write down which start,
body or release you prefer before reading `answers.csv` in the output folder.
The seed controls the order. A separate `--seed` chooses alternate takes.
`--count 0` visits every key and strength in each selected group.
`--params '{"vibrato": 0}'` changes only the model. Hold the performance
seed fixed for that comparison. To compare a change in expression, also
play a scale or a phrase with one fixed gain for the whole performance.

The listener hears matched stereo RMS with a shared peak limit, equal
durations and a common end fade. The two sides of a pair keep their own
envelopes. The table measures both signals **before** the end fade.
The start is the first millisecond within 40 dB of the strongest millisecond,
with 10 ms of lead. Rise measures the first 5 ms frame to reach 60% of peak
frame amplitude. Attack and tail are the first 90 ms and last quarter
relative to the whole. Centre is the power-weighted frequency, treble the
share above 4.2 kHz and side the power of half the channel difference relative
to mean channel power. Use the figures to locate differences. The sharpest
audible error can be a short whistle that barely moves any of them.

## From one note to a playable part

Check the initial contact, steady sound and release separately. Then play
repeated notes, a velocity ramp, rapid changes of fingering and the busiest
passage the instrument supports. Compare the feel of the attacks and the
balance of a whole phrase. A matched pair hides a wrong velocity curve.
Try adjacent unrecorded keys, chords through a shared body and changes of
control while energy is stored. Listen in mono as well as stereo.

A fit that works only in an offline notebook is incomplete. Keep the time
of a control change in frames, bound the cost of starting a voice and let
a stolen voice shed its stored energy without a step. Use the
[profilers](../../plugins/README.md) on the block containing the attack and
under a held pedal. The [stock contract](stock-plugins.md#what-all-of-them-promise)
applies at the project rate. Put tests of the playable result in
[the response suite](../../plugins/stock/response). A build and its tests
must work on a machine without the banks or the fitting tools.

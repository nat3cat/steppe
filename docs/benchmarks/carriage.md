# Carriage · a composition and handoff study

Use this when judging a change to the Music editor, the command
interface or the language. An impressive first render is only the first
half. Someone else has to be able to change the song.

This is a listening study run by hand. The [evaluation harness](../specs/eval-harness.md)
covers different questions, including whether an agent can reproduce
a particular patch and follow notation.

## 1 · The brief

Give every composer the same words.

> An empty train carriage learns to sing. Start with one sound that could
> be the wheels striking a seam. Let that very sound turn into a memorable
> three-part tune. Keep a trace of the original attack in the highest line.
> Teach us a rhythm and withhold one expected arrival. End so we hear the
> beat continuing in our heads.
>
> Write 16 bars of 4/4 at 112 BPM, then at most two seconds of tail.
> Choose your own harmony, palette and structure. Give the melody a
> meaningful tone control and make the last four bars easy to change.
> Aim for a clear mix with a true peak below −1 dBTP.

Start four fresh musicians with twenty minutes each. Give each a
different way to work.

| Studio | What the composer has |
|---|---|
| Stock | Steppe's instruments, effects, MIDI, notation and automation |
| DSP | The same studio plus a new principal instrument written in the C++ subset for Script Player |
| Numerical | NumPy and SciPy for the score and sound, separate WAVs for the parts, Steppe for arrangement, levels and rendering |
| Music | Lua music scores, at least one invented instrument, the ordinary mixer, stock effects, arrangement and automation |

Use the same model and settings. Randomise assignment. Keep one private
working directory, project, home and plug-in library per musician.
Use a fresh engine in each one over MCP. All four can orchestrate public
commands with Python and measure their output. Give them the same access
to audio feedback and note what that access was. No outside recordings,
network, other sessions, examples of this task or other musicians' notes.
Keep the start and cutoff times. Keep incomplete attempts.

Start at 48 kHz with a linear mixer. Make the end explicit at beat 64
plus a two-second tail. Ask for a saved song, the stereo floating-point
mix, editable sources, reproduction steps and a short note for the next
player. The note should say how to change **both the tune and its tone**.
Record when the musician first has something to play. Time-stamp requests
and log failures including failed inspection calls. Count host calls and
model turns separately. Preserve the original output untouched.

## 2 · The first listen

A person or script outside the listening group assigns A–D in random
order. Keep the key apart from the files. Match integrated loudness by
applying one constant gain to each song. In the first run −18 LUFS left
headroom on all four. Lower the common target if necessary. Keep the
channels, silent space, dynamics and tails intact. Strip identifying
metadata. Verify loudness and peaks again.

Give listeners the brief and the recordings. Vary the order between
listeners. Listen to each whole piece, then revisit particular moments.

- Which would you put back on?
- At what moment did the mechanical sound turn into a tune?
- Can you sing one line back? Follow two others?
- Did you know which beat was missing before it failed to arrive?
- What one change would you make if you opened the session tomorrow?

Collect the answers before sharing the key, measurements or source.
Keep disagreements, including the moments listeners single out.

## 3 · A second musician

Make a second copy of each studio. Add a cue and change the project
title **after** the composer has finished. Close, open in another folder
and verify the mix. Record what you had to move, install or relink.
Start a fresh arranger on each saved song. Give them the composer's note,
the original tools, ten minutes, and this request.

> Give the high melody a different, intimate last answer in bars 13–16.
> The singer is almost out of breath. Keep the gap and the unanswered
> ending. Change at least three pitches and use the composer's tone
> control to make the answer darker. Keep a trace of the wheel attack.
> Leave the title, cue, master, other parts and the sound of bars 1–12
> alone. Save the project and mix. Leave a way to undo the change.

Work inside the inherited project through public commands. Keep the
earlier files intact. An arranger regenerating a stem should add a new
file. Save history where practical. Document any fader moves, collateral
changes, failed calls and isolation slips.

Render in a fresh process. At 48 kHz compare both channels through the
first `round(48 × 60 × 48000 / 112)` frames. Check the title, markers,
tempo, routing and true peak. Where undo is available after reopening,
undo once and compare the **whole** mix with the composer's version.
Keep the results of these checks separate from the listening notes.

Apply the original gain to the revised mix. Include a little lead-in
from before the edit. Starting at 24 seconds puts the first downbeat of
bar 13 about 1.71 seconds into the excerpt. Change between recordings
at the same playhead position. Does the high line handing a note to
the middle one feel intimate, or did the tune just disappear?

## What the first run taught us

Four isolated Opus 5.5 runs composed the songs. Four fresh runs revised
them. They had access to measurements. A single Codex listener heard
the four matched originals blind and the changes with the key known.
The composers reported first mixes after roughly three to five minutes.
All four arrangers finished within six minutes and kept the first
twelve bars sample-identical. Two left a single project Undo that also
worked after reopening. The other two left separate routes back.

A printed performance with clearly named stems and a good map was quick
to change. A new voice made with a score was easy to recover and play on
its own. Two of the four sessions needed scripts from the composer's
studio to sound right elsewhere. That last check belongs in the test
even when the bounced mix is excellent.

One arranger compared copies of the common helper across two studios.
One composer used scratch space outside the assigned folder. Record
both departures from isolation. One song per condition and one blind
listener give us specific problems to work on. Repeat with new briefs,
more musicians and independent human listeners before trying to rank
the tools.

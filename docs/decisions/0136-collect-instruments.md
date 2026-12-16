# ADR-0136. Take the band to another studio

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0128](0128-portable-instruments.md),
[ADR-0129](0129-instrument-revisions.md) and
[ADR-0130](0130-revise-a-playing-voice.md).

[ADR-0137](0137-recordings-in-another-studio.md) supersedes the path
change on receipt. Installation now serves every branch without editing
the song.

## The musical problem

In the [Carriage trial](../benchmarks/carriage.md) a second musician
changed the end of a song without touching the sound of the first
twelve bars. In one version the player needed a voice invented for
that song. The notes, the wheel and the changes of vowel were in
the project. The instrument that could sing them was on the first
musician's computer.

Exporting the player's current sound is useful for a new song. It
usually gives the knobs new defaults, which changes the generated
plug-in ID. The original project still asks for the old ID. Two tracks
might even use the same instrument with different settings, different
recordings or both.

## Decision

Let the composer explicitly collect the original instruments in the
project's media folder. Let the receiving musician explicitly install
them in the receiving library. Opening a project never evaluates these
files or installs a player. Each operation begins with a check. The
musician can see the selection, any conflicts, and how much recorded
audio would leave the studio before anything is written.

Use the existing `.instrument` format. The pair of generated script ID
and recording digest identifies each file. Rebuild the instrument from
its independent Lua voice and seed. Require the exact original script
on collection and the requested identity on installation. The receiver
generates the code locally. The project keeps each instance's settings,
internal routes, automation, note turns and effects.

Collect the heads of all branches, including inactive takes. Leave out
voices reachable only through undo history. On receipt change recording
paths on the current branch in one undo step. A branch merge replays
only those path changes. Undo leaves the studio's library alone.
A synth-only installation can make a running song play with no project
edit at all.

## Consequences

Save As already copies the media folder. A transfer includes full bound
recordings, even if the part plays a fraction of a second. Previously
collected files stay in the folder after the last track using them is
deleted. Report other files and ask the sender to inspect the folder.
An installation can outlive the song that supplied it.

An incompatible future generator, a changed local script, a missing
independent voice or a file over 64 MiB can prevent a transfer. Give the
musician a reason for each blocked row and let them choose other rows.
A frozen or rendered track is still a useful way of carrying the audio.
Ordinary DSP scripts and third-party plug-ins retain their own
installation requirements.

[Command and replay rules](../specs/music-code.md#taking-a-project-to-another-studio).

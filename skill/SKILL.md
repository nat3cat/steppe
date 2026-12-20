---
name: steppe
description: Creative possibilities and language guides for the Steppe DAW and plugin sandbox. Use when working in Steppe through MCP, including Music Code, MIDI notation, modular racks and custom DSP.
---

# Steppe

A musical idea can live in Steppe as a performance, a program, a playable instrument
or a patch that keeps evolving. These forms can feed one another. Steppe can
synthesize an entire piece from scratch, including its instruments and ambience.

## Places to start

- **A performance.** MIDI notation describes notes, chords, rhythm and expression.
  Tracks can host instruments and effects. Items hold takes, and automation can
  shape a performance over time.
- **A sound that changes with the score.** Music Code brings composition and
  synthesis together in Lua. A program can produce stereo audio, editable MIDI
  or an automation curve. The source stays with the result. `music.examples`
  contains complete scores and `music.list` finds scores in the project.
- **A system that plays itself.** A modular rack can generate notes, control
  signals and audio for as long as the transport runs. Even an empty timeline
  can have a full ensemble playing through a rack. `rack.get` shows the wiring
  and `rack.probe` measures signals at individual ports.
- **A new building block.** DSP scripts define instruments, effects and rack
  modules in a shared C++ subset. `module.get` reveals the source of built-in
  and library modules. The standalone plugin sandbox can test a sound in
  isolation or compare it with a reference.

## Ways to connect them

A bell invented for one bar of a score could become a keyboard instrument.
`music.instrument` turns a compatible named voice into a playable instrument
on a track or in a rack. A rack sequencer could play its notes while a slow
control signal changes the mallet hardness.

An improvised passage could become the seed of a written arrangement.
`rack.capture` can record pitch and gates as MIDI or a control signal as audio.
Music Code can answer a MIDI part, follow the dynamics of a recording or
build a new timbre from its partials.

For a different take on a phrase, `music.preview` can audition a score before
writing it. `render.audition` can play a passage in context, solo selected
tracks or compare versions. Audio analysis can help explain a difference
in loudness, spectrum or stereo image.

## Finding details

The connected MCP server knows the available commands, arguments and examples.
Names here use registry spelling (`rack.patch`). Dedicated tools use underscores
(`rack_patch`). `describe` can look up either a command group or a specific
registry name.

The guides cover the languages behind those commands.

- [Music Code](guides/music-code.md) includes examples, units and a guide index
  for voices, recordings, instruments, racks and other topics.
- [MIDI notation](guides/notation.md) covers writing performances.
- [DSP scripts](guides/dsp-language.md) covers the C++ subset, DSP objects and plugin editors.
- [Rack modules](guides/modules.md) covers ports, polyphony, timing and panels.

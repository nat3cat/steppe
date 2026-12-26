# ADR-0019: Channels, busses and masters, with an analogue-style sum built in

## Decision

- **A strip has a type.** A channel has items and inputs, a buss sums, a master feeds the outputs. There
  are no tracks that do everything, and a folder is a buss.
- **Every sum is encoded and decoded.** A channel's fader ends in an encoder; a buss or master begins with
  the matching decoder. Nothing can sit between them except summing and delay, and no plug-in can be put
  there, because the chain has no such place. A send has an encoder of its own. A plug-in's key gets a
  plain signal.
- **The console is chosen for the project:** none, Airwindows' Console 9 or one of six others, the encoder
  and the decoder separately. All are scaled so that a quiet signal passes at its own level; any pair
  compares fairly, and a signal crosses any number of busses without a loss. `none` is linear.
- **Fader and pan come before the encoder.** Pan laws are 0 (the default), -2.5, -3, -4.5 and -6 dB, for the
  project or a strip; pan modes are balance, dual and width.
- **A project from before pan laws keeps its balance and not its level.** It opens with the -3 dB law it was
  mixed with. The 3.5 dB that every sum used to lose are not put back, because that would rewrite what the
  faders and their envelopes say; a warning names them.
- **Dither noise comes from the project's seed**, so renders repeat. The ports are compared bit for bit with
  Airwindows' code; the engine's own scaling may use faster arithmetic within a stated error.
- A stem is the strip through its own decoder. Stems therefore do not add up to the mix exactly.

## Why

The encoding only works if every signal is encoded once and decoded once. Types and fixed positions make
that a property of the structure and not of the user's care. Airwindows' own scaling lost 6.5 dB at every
buss.

## Alternatives

- **Consoles as plug-ins:** one forgotten or doubled encoder is wrong and hard to hear.
- **A console for each strip:** everything that meets in a sum needs the same encoding.
- **One setting for matched pairs:** forbids mixing them, which costs nothing.
- **Airwindows' scaling:** changing the console would change the level.

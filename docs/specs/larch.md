# Larch

The stock upright piano: 88 keys of an old, tired saloon instrument, in one script,
`plugins/legacy/larch/script/larch.cpp`, with no samples. What every stock plug-in promises is in
[session readers](session-readers.md#what-all-of-them-promise). [Spruce](spruce.md) is the concert
grand.

A note is a bank of decaying partials at a stiff string's frequencies. The lowest six sound once
for each of the key's strings, a few cents apart, and beat as a neglected upright does. Around them
are the hammer's knock, the harp's sympathy and the room. The curves were fitted to Old Piano FB,
an antique upright recorded by Piotr Barcz and published by FreePats (CC0, [credited in
THIRD_PARTY.md](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)): 78 keys, one
velocity, a coincident pair of microphones. Only equations and compact tables are in the script
([fitting](legacy-fitting.md)). *Hammer* at 50 %, and 100 % of
*Honky-Tonk* and *Age*, are the measured piano.

## A voice

Each partial is a phasor that turns and shrinks, one complex multiply per sample. Partials above
0.45 of the rate are never made.

- **Tuning** is the measured stretch and each key's own drift. *Age* blends that with a mild modern
  stretch.
- **Strings**: one in the lowest keys, two from C1, three from C3. Their measured offsets are centred
  on their weights, so *Honky-Tonk* spreads them without moving the note's pitch.
- **Two decays**: a prompt share dies fast and the aftersound slowly, as coupled strings do. Both
  come from the measured decay of the first eight partials, and above them from a law of loss
  against frequency.
- **Velocity** was measured at one strike only. The rest is a design: louder by a power law, and
  brighter by a tilt. The knock grows faster than the string, so soft playing stays clean.
- **The knock** goes through the body's resonances, the strings do not: their levels already hold
  the body.
- **Two microphones in one place** hear no difference in time, only in level. The two channels are
  made alike or unlike by turning half of the partials in phase.
- **Dampers** act after the key is up, or after the pedal is; the runtime keeps a pedalled note from
  being released. Above F♯6 there are none.
- **Jangle**: between A♯5 and A♯6 a contact buzzes, and locks some partials to one string.

## Load

Partials that fall 100 dB down are dropped. When many voices ring, the limit rises, and a new note
brings fewer weak partials, so that sixteen notes under the pedal stay within one block. The limits
depend on what sounds and never on where a block ends.

## The stage

The harp opens only while two or more notes ring undamped, and rests after it. *Saloon* and
*Parlor* are early reflections and an eight-line network. The parlor also narrows the pair, tilts it
and shortens the bass, as the drier of the two recorded treatments. A soft knee holds rare pile-ups
under full scale. There is no latency.

## Fit

Rendered in the saloon and measured by the same script as the recording: pitch within 3 cents RMS
per key, partials 1 to 16 within 3 to 5 dB RMS up to B5, and level, width and knock within 1 to 4 dB
in most registers. The aftersound differs most in the sixth octave, where the recording's own decays
scatter from key to key.

`plugin.larch.response` holds the character: pitch at both ends of *Age*, beating that grows with
*Honky-Tonk*, brightness with *Hammer* and *Tone*, rooms in the right order, and keys without
dampers that ring on.

# Steppe notation

Steppe notation is plain text that compiles to MIDI. Numbered bars must add up
exactly to the meter; the compiler reports any mismatch with the voice, bar,
and beat count. [Full tables and compiled examples](../generated/notation-reference.md)

## Document structure

```text
notation 1
meter 4/4

voice bass ch 1 vel 100
1: C2:e r:e C2:e r:e Eb2:e r:e G1:e Bb1:e
2: C2:e r:e C2:e r:e F2:e r:e Eb2:q
3-4 = 1-2
```

- `voice NAME` starts an independent line (`ch` 1–16, `vel` 1–127, optional `octave N`). Several voices can share a channel; a single unnamed voice can be omitted (`1: C4:q ...`).
- `N:` starts bar N. `|` starts the next bar on the same line (`1: C4:w | D4:w` or `1: C4:w | 2: D4:w`).
- `5-8 = 1-4` copies bars; `9-16 = 1-4` repeats them.
- `#` starts a comment; `;` can separate statements on one line.

## Notes, rests, and durations

`PITCH:DURATION` — `C4` is middle C (MIDI 60); sharps `#`, flats `b` (`F#3`, `Bb2`); `n60` addresses MIDI note 60 directly.

- Base lengths: `w` (whole), `h` (half), `q` (quarter), `e` (eighth), `s` (sixteenth), `t` (thirty-second), `x` (sixty-fourth).
- Modifiers: dots (`q.`, `q..`), tuplets (`e3`, `q3`, `s5`, `s6`, `s7`, `e9`), sums (`h+e`), exact ticks at PPQ 960 (`700t`).
- Rests: `r:q`, `r:h`, or `r:*` to fill the remainder of the current bar.

## Chords, dynamics, ties, and overlaps

- Explicit chord: `[C4 E4 G4]:h`.
- Chord symbol: `{Cm7}:h`, `{F#m7b5}:q`, `{C/E}:h` (voiced around octave 3 unless `voice ... octave N` changes it).
- Velocity & dynamics: per-note `C4:q:110` (or `:110/64` with note-off velocity), or inline dynamics `ppp pp p mp mf f ff fff`.
- Articulations: `>` accent (+20 velocity), `'` staccato (half length).
- Ties across bar lines: `G4:w~` followed by `G4:h` in the next bar (notes cannot cross a bar line without `~`).
- Layered/held notes: `&` adds a note without advancing the bar cursor (`C2:w& E4:q G4:q E4:q G4:q`).

## Drum grids

```text
voice drums ch 10 grid s
1: kick  x... x... x... x...
1: snare .... x... .... x...
1: hat   x.x. x.x. x.x. x.x.
2-4 = 1
```

- `grid s` is one symbol per sixteenth (16 per 4/4 bar; `grid e3` = 12, `grid e` = 8). Spaces are ignored.
- Hit symbols: `x` hit, `X` accent, `o` ghost, `.` or `-` rest, `1`–`9` velocity steps.
- Drum names (`kick`, `snare`, `hat`, `ohat`, `ride`, `crash`, `tom_high`, ...) are listed in `generated/notation-reference.md`; `nNN` works for any MIDI key.

## Controller and pitch-bend lanes

```text
lane cc cutoff ch 1
1.1 20
3.1 110 lin
4.3 40 fast
```

- Positions are `bar.beat` (optionally `+NNt` ticks).
- Ramp shapes: `lin`, `slow`, `fast` interpolate from the previous point; omitting a shape jumps.
- Named CCs (`mod`, `sustain`, `expression`, `cutoff`, `resonance`, ...) or raw CC numbers (`lane cc 74`); `lane bend` takes semitone offsets such as `+2st`.
- Plugin parameters (non-MIDI CC) are automated via `env.*` envelopes rather than CC lanes.

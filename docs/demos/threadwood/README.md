# Threadwood

A plucked string with three open strings ringing beside it, and a short
duet written for it. Pluck a D or an A and a faint halo stays in the air
after the note: the open strings, tuned to D2, A2 and D3, have caught
it. Pluck a C♯ and the halo hardly answers. No reverb tail or envelope
draws that difference. It comes from which harmonics the plucked string
shares with the open ones.

[threadwood.lua](threadwood.lua) holds the whole piece: one component
written in C++ inside the score, one playable instrument with three
knobs and four words, and a duet for that one instrument.

- **Tempo:** 72 BPM, 4/4, D major.
- **Length:** 32 beats (8 bars), 26.7 s, plus about half a second of
  release and room.
- **Voices:** 12; the duet overlaps at most five notes (the last bar).

> **Status.** Written against the per-call delay lanes with the optional
> fourth `feedback` argument, which is being integrated now. The
> component has not yet been checked or rendered by Steppe. The tuning,
> stability and level figures below come from an offline simulation of
> the component's arithmetic using the delay contract in
> `libs/music/src/delay_pool.h` (read before push, linear interpolation,
> one-sample minimum), not from `music.preview`.

## Hear it

Set the project to 72 BPM in 4/4. Paste `threadwood.lua` into a
**32-beat** music draft and press **Preview**. Or send it to
`music.check`, then `music.preview` with `"length":32`.

Listen for:

1. **Bars 1–4.** The high voice (panned right) sings A–F♯–A–D, then
   steps down through the Bm and G bars to a C♯ over A. The low voice
   (left) answers in the gaps. The opening low D is a `bloom`: its halo
   is still there when the high A4 lands on the same beat.
2. **Bar 5.** The voices swap. The low voice takes the tune, and the
   high one comments with a bright `glint` and three `muted` notes that
   stop almost at once.
3. **Bar 8.** Home on D: a low D2 with A3 and D4 above it under a held
   F♯5. All three open strings are tuned to this chord, so the ending
   keeps glowing after the plucks have faded.

To strike single keys:

```jsonl
{"command":"music.preview","args":{"source":"<threadwood.lua>","length":32,"key":50,"velocity":0.7,"hold":3}}
{"command":"music.preview","args":{"source":"<threadwood.lua>","length":32,"key":49,"velocity":0.7,"hold":3}}
{"command":"music.preview","args":{"source":"<threadwood.lua>","length":32,"key":69,"velocity":0.6,"hold":2,"word":"muted"}}
```

The first two are D3 and C♯3: compare what is left after the pluck.

## Play it

Make it playable with **Make playable…** (or `music.instrument` with
`target:"track"`). The range is **A1 to C7** (keys 33–96). Lower keys
sound at A1, higher keys at C7 (or a fifth of the sample rate, if that
is lower).

| Knob | Range | What it does |
|---|---|---|
| **Ring** | 0.3–12 s | Time to fall 60 dB around A3. Low keys get up to 1.5× longer, high keys down to 0.5×. Short rings are also darker, like a damped string |
| **Halo** | 0–1 | How much the open strings answer |
| **Tone** | 0–1 | How bright the pluck is. Touch opens it further |

Velocity sets both the size and the brightness of the pluck
(`dynamics = "articulation"`): velocity^1.3, about 18 dB from 0.2 to 1.
Releasing a key damps everything over 0.35 s, so hold a note to let it
ring.

| Word | Turns | Sound |
|---|---|---|
| `muted` | Ring −3, Tone −0.3 | Palm on the string: short and dark |
| `bloom` | Ring +3, Halo +0.4 | Let it ring; the open strings swell |
| `glint` | Tone +0.45 | Nail near the bridge: bright |
| `thumb` | Tone −0.35 | Flesh of the thumb: round and soft |

## How the string works

The pluck is 1.5 ms of low-passed noise. Inside the component, five
delay lanes (0.0535 s of maxima in all, well under the 0.32 s budget per
mono voice) do the rest:

| Lane | Max | Job |
|---|---|---|
| 0 | 0.004 s | Pluck position: subtracting the pluck 1/7 of a period later notches the 7th harmonic, as plucking a seventh of the way along does |
| 1 | 0.019 s | The string: one period, down to 55 Hz |
| 2–4 | 0.014, 0.0095, 0.007 s | Open strings D2, A2, D3, each a comb using `delay`'s `feedback` argument (0.965, 0.975, 0.982: about 2.5 s to fall 60 dB) |

**Tuning.** Every `delay` reads before it pushes, so the string's loop
is the one sample held in the field `s`, plus the read, plus the loss
filter's delay of `loss` samples. The read is therefore
`period − 1 − loss` samples, and the loop is one period long. In the
simulation every key from A1 to C7 came out within 2.5 cents at 44.1,
48 and 96 kHz (all but C7 within 1 cent; the measurement's resolution is
about 1 cent at the bottom). The shortest read is about 20 samples
at C7, far from the one-sample floor.

**Damping that cannot blow up.** Each trip round the loop goes through
`(1 − loss)·d + loss·h`, a two-tap average with gain exactly 1 at DC
and never above 1 elsewhere (`loss` is held between 0.04 and 0.5),
times `g = exp(−6.9 / (ring · f))`, which is always below 1. Linear
interpolation never overshoots either. So the loop always loses energy,
whatever Ring and the key do. The open strings' feedback amounts are
constants below 1, and their drive is small (at most 0.03 of the
string), so even a note exactly on D2 stays at about half the string's
peak or less. The output goes through `tanh`.

**What the simulation showed** (48 kHz unless noted, default knobs, Halo 0.6):

- Every sample finite, including Ring 12 with `bloom` (20 s, clamped),
  Halo 1, Tone 1 and full velocity on keys 33, 60 and 96. The largest
  peak there was 0.99 on C7, where `tanh` is near its ceiling.
- Halo level for a velocity-0.6 pluck: about 0.022 after D2, A2, D3, A3
  or D4; about 0.005 after C♯3 or C♯4 (12–14 dB less); 0.011 after G3,
  which shares a harmonic with D.
- By a hand count, about 75 of the 128 instructions and 3 of the 16
  fields are used. `music.check` gives the exact count.

## Revise it

Edit the C++ between `component [[` and `]]`. It must stay straight-line
code: `const double` locals, assignments to fields, one `return`. Use
`min`, `max` and `clamp` to choose. At most 8 `delay` calls, each with a
literal maximum of at most 0.25 s, and keep the sum of those maxima
under 0.32 s.

- **Retune the open strings.** Change the three `delay(drive, ...)`
  times to `1 / Hz` of the strings you want, and raise the matching
  maximum if a string goes lower than D2. For a piece in G try G2
  (0.010204), D3 (0.0068105) and G3 (0.0051020).
- **Pluck somewhere else.** Change `0.142857` (1/7) to `0.5` for a
  hollow pluck at the middle, or `0.08` for a thin one near the bridge.
- **A longer halo.** Raise the feedback amounts towards 0.99. Keep them
  below 1.
- **A darker string.** Raise `0.5` in the `loss` line; the clamp keeps
  it at most 0.5, where the filter removes the top completely.
- **Another duet.** Each line of `high` and `low` is
  `{beat, key, beats, touch, word}`. Change the notes, add a third
  table and a `part(...)` call for a trio, or change the pan in
  `part(high, 0.3)`.

If an idea makes the arithmetic blow up, the component's guard silences
that sample and resets its fields instead of making noise. A dropout
means the maths needs fixing.

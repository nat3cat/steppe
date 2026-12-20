# Rainbell

A small bell that rain plays. Hit a key softly and it rings in tune. Hit
it hard and it starts a little sharp, then sinks into tune as it rings
out. No envelope draws that glide. It comes from the energy stored in
the bell, which is a resonator written in C++ inside the score with
`component [[...]]`.

[rainbell.lua](rainbell.lua) has the voice and an 18-beat phrase in
D lydian (D E F♯ G♯ A B C♯): a few drops at the window, a short tune, a
hard low toll that settles under the melody, and a held note that the
rain keeps ringing. The toll on beat 8 is the one note outside the mode.
It is a G natural, not lydian's raised fourth G♯, so for that bar the
harmony leans towards plain D major. It is still ringing when the G♯5
`glass` note enters on beat 9.5, and the two rub a semitone apart,
three octaves up.

> **Status.** The figures below were measured in Steppe with
> `music.preview` (float WAV, seed 1) on the engine built from this
> tree. At 92 BPM and 48 kHz the 18-beat phrase renders 563,478 frames
> (11.74 s) with 23 notes and a peak of 0.232. `music.instrument` puts
> it on a track as an editable Script Player. Key previews use one noise
> seed, so another drop can land a few dB higher or lower.

## Hear it

Set the project to 92 BPM in 4/4. Paste `rainbell.lua` into an
**18-beat** music draft and press **Preview**. Or send the source to
`music.check`, then `music.preview`, as shown in
[Music Code](../../../skill/guides/music-code.md#checking-hearing-and-writing).

Listen for three things.

1. **Beat 8, the low G (G2).** It is the hardest strike in the phrase
   (velocity 0.9 with `toll`). In the phrase render it starts about
   45 cents sharp, is still about 30 cents sharp 0.25–0.5 s in under
   the high B, and is within 10 cents after one second and about 4
   cents by its release.
2. **Beats 10 and 13.5.** The `drizzle` notes keep ringing because of
   the patter of rain while the key is down. They do not get a second
   attack.
3. **The last two drops** reach A6 and E7. They are quiet and short:
   `plink` brings their ring down to about half a second, and the upper
   mode lasts under a fifth of a second. That upper mode is still
   present at these keys (about 33 dB below the fundamental on A6 and
   19 dB below on E7 in the first 0.3 s). The fade towards Nyquist only acts
   on far higher keys, from about key 116 at 48 kHz.

To strike a single key on the instrument before installing it, give
`music.preview` a `key`, a `velocity` and optionally a `word`.

```jsonl
{"command":"music.preview","args":{"source":"<rainbell.lua>","length":18,"key":43,"velocity":1,"hold":1.5}}
{"command":"music.preview","args":{"source":"<rainbell.lua>","length":18,"key":43,"velocity":0.3,"hold":1.5}}
{"command":"music.preview","args":{"source":"<rainbell.lua>","length":18,"key":81,"velocity":0.6,"hold":1.5,"word":"drizzle"}}
```

Replace `<rainbell.lua>` with the file's text. Keep `"length":18`
since the phrase is longer than the default 4-beat item. Compare the
first two. The loud G sinks, the quiet one doesn't.

| Strike | Peak | 0–50 ms | 50–150 ms | 0.25–0.5 s | 0.5–1 s |
|---|---|---|---|---|---|
| G2, velocity 1 | 0.175 | +25 ¢ | +20 ¢ | +6 ¢ | +1 ¢ |
| G2, velocity 0.3 | 0.027 | +4 ¢ | +3 ¢ | 0 ¢ | 0 ¢ |
| A5, velocity 0.6, `drizzle` | 0.110 | +12 ¢ | +4 ¢ | 0 ¢ | +4 ¢ |

The `drizzle` strike doesn't fade: its level 1 s in is slightly above
its level at 0.1 s, while a plain A5 falls about 31 dB over that time.
**Make playable…** (or `music.instrument` with `target:"track"`) puts
the voice on Script Player keys with its knobs and words.

## Play it

| Knob | Range | What it does |
|---|---|---|
| **Ring** | 0.2–8 s | Time to fall 60 dB at A4. Low keys ring up to 1.6× longer, high keys down to 0.3× |
| **Bend** | −0.03–0.08 | How far stored energy lifts the pitch. Negative values make a hard strike start flat and rise into tune |
| **Rain** | 0–1 | Patter that keeps a held key ringing |
| **Bright** | 0–1 | How sharp the drop is. Velocity opens it further |

Velocity sets both the size of the drop and its brightness. The
instrument uses `dynamics="articulation"`, so on the keyboard touch
goes only into the voice, which already scales the drop by
`velocity^1.5`, which is 21 dB between velocity 0.2 and 1. Measured key
previews gave 19–25 dB across the keyboard and 20 dB on A4.

| Word | Turns | Sound |
|---|---|---|
| `plink` | Ring −1.4, Bend +0.04, Bright +0.3 | Short, bright, sinks quickly |
| `toll` | Ring +3, Bend +0.03 | Long, slow to settle |
| `glass` | Bend −0.04, Bright +0.4 | Rises into tune |
| `drizzle` | Rain +0.7 | Rain keeps it ringing while held |

Measured on A4 at velocity 1 with the default knobs, a plain strike
starts 28 cents sharp. `plink` starts 69 cents sharp and is 57 dB down
after a second. `toll` starts 68 cents sharp, is still about 24 cents
sharp 0.5–1 s in, and loses only 10 dB in its first second. `glass`
gives a net Bend of −0.015, so it starts about 15 cents flat and rises
into tune within half a second.

Releasing a key damps the bell over 1.5 s (`adsr(0.001, 0, 1, 1.5)`).
Hold a note for the full ring.

## How the bell works

The component holds two modes. Each is a pair of numbers (`u, v` and
`p, q`) that turns through one sample's worth of phase every step and
shrinks by a factor that falls 60 dB in `ring` seconds:

```
u' = r·(cos w·u − sin w·v) + drop
v' = r·(sin w·u + cos w·v)
```

Turning a pair keeps its size, and `r < 1` always shrinks it, so the
bell can't build up on its own whatever the pitch is doing. Because
of this, changing `w` every sample is safe. The glide reads the stored
energy `e = u² + v² + p² + q²` and raises the pitch by
`bend · e / (0.2 + e)`. That is half of `bend` at an amplitude of about
0.45, and never more than `bend`. The output is `tanh` of the
fundamental plus half the upper mode, so it can't exceed ±1.

Protection on the low and high keys:

- The pitch is held between 20 Hz and 45% of the sample rate. Keys 0–15
  all sound at 20 Hz and are quiet, because the drop's lowpass sits
  only a few times above the written pitch.
- The upper mode (2.76× the fundamental, between a perfect and
  an augmented eleventh above it, ringing for 0.3× as long) fades out over
  the 8% of the sample rate below that limit. At 48 kHz that fade
  covers keys 116–119; every lower key keeps the full upper mode.
- Ring time follows the key between 0.3× and 1.6× of **Ring**.
- The drop is high-passed at half the note's frequency, so low keys
  get no extra boost from the noise burst's low end.

### What the renders showed

Measured from `music.preview` key auditions (float WAV). Peaks include
the instrument's `gain` of 0.3. Pitch is the median instantaneous
frequency of the fundamental over each window.

- **Levels.** With the default knobs at velocity 1, the peak was
  0.12–0.25 on keys 21–127 (0.25 on C4, 0.19 on A4, 0.13 on key 127).
  Key 0 peaked at 0.029. At velocity 0.2 the same keys gave
  0.0075–0.028.
- **Ring.** Decay from 0.1 s to 1 s matched the key scaling: about
  15 dB on G2 (at the 1.6× limit), 20 dB on C4, 24 dB on A4 and 53 dB
  on C8.
- **Extremes.** Ring 8, Bend 0.08, Rain 1 and Bright 1, plain and
  with each of `plink`, `toll` and `glass`, held 8 s on keys 0, 21,
  60, 108 and 127 at 44.1, 48 and 96 kHz. Every sample stayed finite.
  The largest peak was 0.299 on key 0 at 96 kHz, where `tanh` is close
  to its ceiling. Ring 0.2 with Bend −0.03, plain and with `glass`, on
  the same keys and rates stayed finite with a largest peak of 0.253.
- **Glide on A4, velocity 1.** Default Bend: +28 cents in the first
  50 ms, +22 to 150 ms, +7 at 0.25–0.5 s, +1 at 0.5–1 s, in tune
  after one second. Bend 0.08: about +100 cents at first and +4 cents
  at 0.5–1 s. Bend −0.03: about 30 cents flat at first, within 2 cents
  after half a second. At velocity 0.3 the drift stays within about
  2 cents.
- **Rain and Bend together.** The patter keeps adding energy, so a
  held key never fully settles. With Ring 8, Bend 0.08 and Rain 1, a
  held C4 was still 25–55 cents sharp throughout its 8-second hold.

## Change the algorithm

Edit the text between `component [[` and `]]`. The component must stay
straight-line code. It takes one to four `double` inputs to `process`,
`double` fields that start from a number, and `const double` locals.
Use arithmetic and calls such as `sin`, `cos`, `exp`, `tanh`, `abs`,
`min`, `max` and `clamp`, plus `rate`. Use `min`, `max` and `clamp` to
choose, since `if` and loops are not allowed. The parser reports the line
and column with a hint when something is not accepted. It allows at most
16 fields and 128 operations, counting constants. Rainbell uses about
80.

Things to try:

- **Another bell.** Change `2.76` to `2.0` for an octave, which is
  rounder, or to `3.9` for a tinnier bell.
- **Longer shimmer.** Raise `0.3` in `r2` so the upper mode rings
  as long as the fundamental.
- **Glide that responds sooner.** Lower the `0.2` in `e / (0.2 + e)`.
  Quieter strikes will then bend almost as much as loud ones.
- **Only the upper mode glides.** Use `hz` in place of `f1` when
  computing `w1`. The fundamental then stays in tune while the overtone
  sinks, so the beating changes as the bell rings out.
- **A third mode.** Add `double a = 0; double b = 0;` and a third block
  modeled on the `p, q` lines, with its own ratio and its own `fade`.
  Add it to the return value at a lower level.

If a new idea can blow up, the guard turns the voice silent rather
than noisy. When the output or a field stops being finite, the output
for that sample is 0 and every field goes back to its starting value.
Hearing a dropout means the maths needs fixing. Each strike starts the
bell from those starting values again, so one note can't leak into the
next.

Inside the score, each strike gets its own copy of the bell. The
other inputs (`pitch`, ring time, and `bend`) are ordinary signals.
You can drive them from `knob`, `velocity`, `t` or `drift` just like
any other expression.

# Rainbell

A small bell that rain plays. Hit a key softly and it rings in tune. Hit
it hard and it starts a little sharp, then sinks into tune as it rings
out. No envelope draws that glide. It comes from the energy stored in
the bell, which is a resonator written in C++ inside the score with
`component [[...]]`.

[rainbell.lua](rainbell.lua) has the voice and an 18-beat phrase in
D lydian: a few drops at the window, a short tune, a hard low toll that
settles under the melody, and a held note that the rain keeps ringing.

> **Status.** `component` is still being built
> (`libs/music/src/component.h`). This score has not been run yet. The
> resonator's maths was checked in a throwaway Python model of the
> component's step rules, not in Steppe. The level, glide and stability
> figures below come from that model. Check the real peak when you play it.

## Hear it

Set the project to 92 BPM in 4/4. Paste `rainbell.lua` into an
**18-beat** music draft and press **Preview**. Or send the source to
`music.check`, then `music.preview`, as shown in
[the first minute](../../../skill/guides/music-code.md#the-first-minute).

Listen for three things.

1. **Beat 8, the low G.** It is the hardest strike in the phrase.
   Listen to its pitch for the first half-second under the high B.
2. **Beats 10 and 13.5.** The `drizzle` notes keep ringing because of
   the patter of rain while the key is down. They do not get a second
   attack.
3. **The last two drops** reach A6 and E7. They are dry and short, with
   no whistle above them. The upper mode has faded out before it reaches
   Nyquist.

To strike a single key on the instrument before installing it, give
`music.preview` a `key`, a `velocity` and optionally a `word`.

```jsonl
{"command":"music.preview","args":{"source":"<rainbell.lua>","key":43,"velocity":1,"hold":1.5}}
{"command":"music.preview","args":{"source":"<rainbell.lua>","key":43,"velocity":0.3,"hold":1.5}}
{"command":"music.preview","args":{"source":"<rainbell.lua>","key":81,"velocity":0.6,"hold":1.5,"word":"drizzle"}}
```

Replace `<rainbell.lua>` with the file's text. Compare the first two. The loud G sinks, the quiet one doesn't.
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
`velocity^1.5`. In the model this gave about 21 dB between velocity
0.2 and 1.

| Word | Turns | Sound |
|---|---|---|
| `plink` | Ring −1.4, Bend +0.04, Bright +0.3 | Short, bright, sinks quickly |
| `toll` | Ring +3, Bend +0.03 | Long, slow to settle |
| `glass` | Bend −0.04, Bright +0.4 | Rises into tune |
| `drizzle` | Rain +0.7 | Rain keeps it ringing while held |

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

- The pitch is held between 20 Hz and 45% of the sample rate.
- The upper mode (2.76× the fundamental, ringing for 0.3× as long)
  fades out over the 8% of the sample rate below that limit.
- Ring time follows the key between 0.3× and 1.6× of **Ring**.
- The drop is high-passed at half the note's frequency, so low keys
  get no extra boost from the noise burst's low end.

### What the model showed

The Python model followed the component's step rules. Fields update in
statement order, a non-finite result resets every field and values under
1e-30 settle to zero. The Lua filters and `drift` were approximated with
one-pole filters. Expect rough agreement only.

- Peak at velocity 1 across keys 0–127 with the default knobs was
  0.34–0.84. Different noise drops vary by roughly 2:1, and `tanh`
  rounds off the loudest.
- With Ring 8, Bend 0.08, Rain 1, and Bright 1 at 44.1, 48 and 96 kHz on
  keys 21, 60, 108 and 127, every sample stayed finite. The largest
  peak was 0.94. With Ring 0.2 and Bend −0.03, every sample stayed
  finite too.
- On A4 with the default Bend, a velocity 1 strike was about 30 cents
  sharp in its first 50 ms. It was back at 440 Hz after one second.
  With Bend −0.03 the strike started about 45 cents flat.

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

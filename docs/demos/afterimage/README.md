# Afterimage

A one-minute piece for struck glass, made from a single five-note figure:
D F E A C. Each note is rendered once with `buffer.render`, and from then
on the score handles it only as data. It reverses the notes, convolves
them, freezes their spectrum and filters it, then mixes everything with
`buffer.mix`. There is no recording, sample or external file. Every
sound is computed in [afterimage.lua](afterimage.lua).

> **Status.** Not yet rendered in Steppe. The source was checked with
> a stand-in for the `buffer` API, which counted 336 placed strikes and
> confirmed that every buffer's length and rate agree and that no
> placement falls off the end of its section. Its estimates of
> `buffers.work` and of live buffer memory are listed
> [below](#budgets). The real figures will come from `music.preview`.

## Settings

| | |
|---|---|
| Tempo | **96 BPM** (quarter note = 0.625 s), 4/4, constant |
| Length | **96 beats** = 24 bars = **60.0 s** exactly, starting at bar 1 |
| Sample rate | **48 kHz** or 44.1 kHz. Higher rates stop at the first line with a message, so that work and memory stay within the buffer budgets |
| Output | Stereo, 6 events (5 sections and the pad of section C). All played buffers are offline-only |

Bar *n* starts at (*n* − 1) × 2.5 s.

## Hear it

Set the project to 96 BPM in 4/4 at 48 kHz. Paste `afterimage.lua` into
a **96-beat** music draft and press **Preview**. Over MCP, send the
source to `music.check` and then `music.preview` with `"length": 96`:

```jsonl
{"command":"music.check","args":{"source":"<afterimage.lua>","length":96}}
{"command":"music.preview","args":{"source":"<afterimage.lua>","length":96}}
```

Replace `<afterimage.lua>` with the file's text. Use the full 96 beats
or the coda gets cut. The check report includes a `buffers` object
(`work`, `played`, `offline_only`) and a report named **Afterimage**
with the strike count and each section's gain.

## What to listen for

| Time | Bars | Section | Listen for |
|---|---|---|---|
| 0:00 | 1–4 | **A · Strike** | The figure, slow and near the centre, over a low D. In bar 2 (0:02.5) each note's ring is played **backwards** and ends exactly on the next note: the afterimage arrives first. An octave echo answers from the right, 3/4 beat behind. In bar 3 the figure moves up a fourth over B♭, and in bar 4 three notes over A lead into a long reversed D6. |
| 0:10 | 5–10 | **B · Lattice** | Bass moves D–A–G–D–F–A. From bar 6 (0:12.5) the figure runs at half length on the right, as written and then upside down. From bar 7 (0:15) a canon an octave lower follows 3/4 beat behind on the **left**. From bar 8 (0:17.5) ticks alternate hard left and right, with low knocks on the figure's rhythm. Bar 9 (0:20) turns to F minor, the first chromatic step. |
| 0:25 | 11–16 | **C · Smear** | Almost no attacks. The figure is inverted and four times slower (D B C G E), sung by a **frozen spectrum** of one D5 strike. It is moved to each pitch in the frequency domain and heard through a filter that starts dark. Each side has its own random phases, which makes it as wide as the speakers. At 0:32.5 (bar 14) the harmony slips down to E♭ major 9 (F D E♭ B♭ G). The filter closes for the slip, then opens fully. The partials wander further as the section goes on, and the image blurs. Soft glints two octaves up mark each note, far left or far right. |
| 0:40 | 17–22 | **D · Return** | Loudest part. The figure is high and quick, circling slowly from side to side, against its **retrograde** at double length in the low middle. Bars 19–20 use the retrograde inversion. The bass moves D–B♭–G–A–D. The climax is bar 20 (0:47.5) on A. A convolved halo then swells backwards into D at bar 21 (0:50). |
| 0:55 | 23–24 | **Coda** | The figure at half speed and soft. Each note's reversed ring leads into it. The last sound is a D5 halo at 0:58.75, which rings out by 0:60. |

Dynamics are part of the score. Each section is scaled to a set peak in
the dry mix: A 0.50, B 0.72, C 0.36 for the strikes plus 0.42 for the
pad, D 0.78, coda 0.40. Only short overlapping tails can add on top of
these, so the dry mix should stay below about −2 dBFS, and
`room(2.6, 0.2)` adds a little more. Check `peak` in the preview. If it
is close to 1, lower `level` for **Return**.

## How it's built

- **Captures (`buffer.render`).** `glass(key)` renders four struck
  `resonate` modes (ratios 1, 2.756, 5.404, 8.933) and a noise click,
  once per key, and keeps the result. The ring time and brightness are
  Lua numbers per key, which keeps the voice small. The bass, drone,
  tick and knock are each rendered once per key. About 48 renders in all.
- **Component on buffers.** `Smear` is a saturating state-variable
  lowpass written as a `component`. It runs in two places. Inside the
  bass and drone voices it is an ordinary signal, captured by
  `buffer.render`. In section C, `smear(pad, cut, 0.45, 1.6)` runs over
  the pad's buffers. `cut` is a buffer too: a cutoff curve in Hz, one
  value per sample, made with `buffer.interp` in the log domain.
- **Spectral shaping.** `buffer.stft` takes the first 30 ms of the D5
  strike. Its partials are sharpened (`^ 1.5`) and tilted. Each pad note
  reads that spectrum at `f / ratio` (`buffer.interp`), which is a pitch
  shift with no resampling. Frame by frame the score adds the notes'
  envelopes and builds `buffer.polar(magnitude, phase)`. Each bin
  advances π per hop and drifts by a random walk that grows across the
  section. `buffer.istft` turns the frames back into sound. The pad runs
  at half the project rate, which halves the spectral and filter work.
- **Convolution.** `halo(key)` convolves the first 0.3 s of a strike
  with 0.9 s of darkened, decaying noise (`buffer.filter` on
  `buffer.normal`). Halos sound on both statements of C, at bars 20
  and 21, and in the coda. Played backwards, they make the long swells into bars 11,
  21 and the final note.
- **Mix and stereo.** Every placement goes into a left list and a right
  list for `buffer.mix`, with constant-power pan gains. Halos and some
  glints add a 9–17 ms delay on one side. Each section is one
  `buffer.mix` call per side and one `emit` of
  `stereo(left:play(t), right:play(t))`.

### Motif transformations

`shape(at, T, {invert, retro, x, take})` makes every statement of the
figure (`FIGURE`, intervals 0 +3 +2 −5 −2 at beats 0, ½, ¾, 1½, 2½ from
D5). It can transpose by `T` semitones, invert, play in retrograde,
scale time by `x` (½ for diminution, 2 or 4 for augmentation) and keep
only the first `take` notes. These are the statements in each section:

| Section | Statements |
|---|---|
| A | T0, T0 with reversed afterimages and octave echo, T+5, first three notes at T+7 |
| B | T0, then half-length pairs (as written and inverted) at T0, +7, +5, 0, +3, +7, with a canon an octave below |
| C | inversion ×4 at T0, then at T+3 |
| D | high: half-length at T+12, +17, +19, followed by retrograde or inversion. Low: retrograde ×2, retrograde inversion ×2, retrograde ×2 |
| Coda | T0 ×2, every note preceded by its reverse |

### Strikes

The 336 strikes counted by the dry run are 213 glass notes, 5 halos, 2
drones, 27 bass notes, 64 ticks and 25 knocks (A 26, B 146, C 24,
D 133, coda 7). Reversed swells are extra placements and are not counted
as strikes.

## Budgets

These figures come from the stand-in for the `buffer` API, which
follows the cost formulas in [music-buffers.md](../../specs/music-buffers.md)
and [music-capture.md](../../specs/music-capture.md). They are not
engine measurements. Render work assumes about one unit per voice node
per frame, so the engine may report less.

| At 48 kHz | Estimate | Limit |
|---|---|---|
| Buffer work | ≈ 380 M units (istft 124 M, renders ≈ 85 M, convolution 52 M, mix 40 M, `Smear` over the pad 40 M) | 600 M |
| Live buffer memory, reachable at peak | ≈ 80 MB, including ≈ 57 MB of played section buffers | 128 MiB |
| Played buffers | 12 | 64 |

At 44.1 kHz the estimates are about 350 M units and 73 MB. Lua work is
small: about 700 placements and two loops of roughly 420 STFT frames.

## Change it

- **The figure.** Edit `FIGURE`. Everything else is derived from it,
  including the pad's pitches and the low voice. Keep the last onset at
  `SPAN` (2.5).
- **Harmony.** `LATTICE` / `LATTICE_BASS` (section B) and `RETURN_T` /
  `RETURN_BASS` (section D) hold one transposition and one bass key per
  bar. `RETURN_SECOND` and `RETURN_LOW` choose which transformation each
  bar of D uses. Before changing a bass, check that no B♮ meets B♭.
- **The glass.** Change the mode ratios in `glassVoice`. Use 2.0 and
  3.0 for a rounder, nearly harmonic bell, or 2.32 and 4.25 for
  something more like a gong. The C pad follows automatically, because
  it is made from the D5 capture.
- **Blur.** In `padSide`, `0.15 + 1.0 * (k / padFrames) ^ 1.5` is the
  random walk per hop. Try a constant `0.05` for a steady, organ-like
  freeze, or `2.5` for a pad that melts into noise.
- **Filter.** The two `buffer.array` lists in section C are times in
  seconds and log cutoffs. The `0.45, 1.6` in `finishPad` are Smear's
  resonance (0–0.95) and drive.
- **Space.** In `put`, the `pan` argument and the optional `delay` in
  seconds set the stereo image. A section's `send` sets how much reaches
  `room`.
- **Levels.** The fourth argument of `section(...)` and the pad's
  `level` set each section's peak.

Larger edits can raise the buffer work. `music.check` reports `work`
against `work_limit`. The most expensive parts are the pad (its length
and `padHop`), the number of distinct glass keys, and the number of
halos.

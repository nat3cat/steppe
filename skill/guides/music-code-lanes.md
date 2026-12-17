# Draw a gesture on a mixer lane

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide checks, auditions and keeps a drawing on a volume, pan or width lane.

## Draw a gesture

In the editor, right-click a volume, pan or width lane and choose **Draw
with music code…**. **Breathe** makes a single dip. **Pendulum** moves
from side to side. **Make room** follows the level of a recording chosen
in **Material**. Click a point in the preview to see its source line.

Give a sustained chord space to breathe. Choose its channel's volume
envelope from `env.list`. To make a lane at the current fader level,
send `env.add` the track, `param:"volume"` and a point at beat zero with
the fader value in dB. The complete example for an existing lane is in
[Draw on a mixer lane](music-code.md#draw-on-a-mixer-lane).

1. Run `music.check` with `env`, `position`, `length` and that `source`.
   Read `points` and any `blocked` reason. Try `at:1` for the first
   beat after the start. Inspect `at.base` and `at.scaled` to compare
   the original envelope and your drawing.
2. Run `music.preview` with the same target, source and length. Omit `at`.
   Lane previews always play the mix. To dip under a recording instead,
   choose **Make room** from `music.examples` → `gestures`, give its
   item as `input` and align the drawing with that item's start.
3. Give those arguments to `music.automate` to keep the drawing as an
   automation item. If the original curve varies, inspect it first.
   Pass `cover:true` only when you intend to mask it. Deleting the
   automation item brings back the original curve.
4. Use `automation_item` with the returned ID in place of `env`, position
   and length to check, audition or revise the gesture. Give `music.automate`
   the `recipe_hash` from `music.get` as `expect_hash` to protect another
   author's changes since you read the drawing. After you edit the
   points by hand, `music.get` reports `modified:true`. You can borrow
   the code for another gesture or use `music.detach` to keep just the
   points. Pooled items must be unpooled before regeneration.

Use `curve(beat, value [, shape [, tension]])` in increasing beat order,
including the endpoint if you want. The shape leads to the next point.
Choose `linear`, `square` (hold), `slow`, `fast_start`, `fast_end` or
`bezier` with tension from −1 to +1. A drawing can have 1024 points.
`base(beat)` reads the underlying envelope without other automation items.
The chosen lane supplies `target_min`, `target_max` and `target_unit`.
Volume is in dB. Pan, width and left and right pan positions use percent.
A drawing has its own score, separate from any notes.

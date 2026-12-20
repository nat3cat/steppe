# Draw a gesture on a mixer lane

The binding for a new drawing is `env`, `position` and `length`.
`env.list` identifies the target. For an existing drawing the
`automation_item` ID supplies all three. The editor exposes this as
**Draw with music code…** on a compatible lane.

| Operation | Behavior |
|---|---|
| `music.check` | Reports points and any `blocked` reason. `at` reads a beat relative to the drawing start. `at.base` and `at.scaled` compare the underlying and generated values. |
| `music.preview` | Lane previews include the mix. Omit `at`. |
| `music.automate` | Writes the automation item. `cover:true` can mask a varying underlying envelope. Deleting the drawing reveals the original curve. |

`expect_hash` takes the `recipe_hash` from `music.get`. Editing the points
by hand sets `modified:true` and protects them from regeneration.
`music.detach` keeps the points and removes the program. Pooled items
need to be unpooled for regeneration.

[Example with an existing envelope](music-code-examples.md#draw-on-a-mixer-lane)

## Coordinates

Use `curve(beat, value [, shape [, tension]])` in increasing beat order,
including the endpoint if you want. The shape leads to the next point.
Choose `linear`, `square` (hold), `slow`, `fast_start`, `fast_end` or
`bezier` with tension from −1 to +1. A drawing can have 1024 points.
`base(beat)` reads the underlying envelope without other automation items.
The chosen lane supplies `target_min`, `target_max` and `target_unit`.
Volume is in dB. Pan, width and left and right pan positions use percent.
A drawing has its own score, separate from any notes.

# Afterimage

A minute of struck glass from one five-note figure: each note is rendered once
with `buffer.render`, then reversed, convolved, frozen, filtered and placed with
`buffer.mix`. Paste [afterimage.lua](afterimage.lua) into a 96-beat music draft
at bar 1 of a 96 BPM, 4/4 project at 44.1 or 48 kHz. Higher rates stop with a
message.

# Rowan

The stock electric bass: four strings, E1 to G2 open, two pickups, in one script,
`plugins/legacy/rowan/script/rowan.cpp`, with no samples. What every stock plug-in promises is in
[session readers](session-readers.md#what-all-of-them-promise).

Each note is a plucked string, read by two pickups where they sit. A pickup's comb therefore follows
every fret, and the bridge pickup's magnet gives a hard pluck its snarl. The curves were fitted to
RickenbackerBass, recordings of a bass of this kind by Chris Johnson of Airwindows (MIT and CC BY
3.0, [credited in THIRD_PARTY.md](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)):
finger, thumb and palm mute, the pickups apart. Only equations and compact curves are in the script
([fitting](legacy-fitting.md)). 100 % of *Clank* and *Growl* is as
measured.

## Strings and notes

A note takes the string that reaches it at the lowest fret. In *Poly*, if that string is already
holding another key, the next lower string that can reach the note takes it. A new note on a string
ends the one before, which dies in about 30 ms. *Mono* plucks every note on one string. *Legato*
slides that string to the next key with a light tap, as a hammer-on.

## A voice

Two delay loops, one for each direction the string swings in, slightly detuned and coupled. Each
pass goes through loss, damper and dispersion:

- **Loss** is two shelves fitted to how each partial decays, and one gain pinned to the
  fundamental's decay. *Sustain* divides both. The gain never reaches 1.
- **Dispersion**, the stiffness of the string, is up to six equal all-pass sections. They are
  lattices, which neither add nor take energy however their coefficients move. The fits, about 2,400
  small ones, are a table made in `prepare()`, so that a note only reads it.
- **The damper** serves the palm mute, the fretting hand after the key is up, and a string that is
  taken over.

**A pluck starts in its steady state.** The string's shape comes from an inverse transform of its
partials. A loop's reads from before the pluck come from that shape until the loop has written that
far, so nothing is written up front, and a note costs one small transform whatever its pitch. The
filters run ahead over a stretch of the shape, so the first period already sounds right.

The pickups sense speed. **Any step in the string's state is a click**, and most rules here follow
from that:

- length, taps, gain and level are ramped on every sample between control ticks;
- the loop's gain moves by a small share of itself per sample at most: a choke switched on at once
  is a thump;
- a slide changes the length by at most half a sample per sample. A loop that lengthens faster than
  it plays reads itself backwards. The fastest slides arrive a little late instead;
- a stolen or replucked voice plays its last 1.5 ms mirrored and faded, and does not stop dead.

A hard pluck starts sharp and settles, by a fast and a slow part. The clank is noise, a third of
it fed into the string. The bridge pickup's knee acts on one side only, so a hard pluck's wave
becomes lopsided.

The level follows the sounding pitch continuously, so a slide keeps the level of the place it is at.

## The stage

Each pickup has its own equalizer, tone control and volume; *Vintage Cap* is the capacitor in line
with the bridge pickup. Then selector or split output, tube preamp, bands, cabinet and a safety
limit. All of the string and the preamp runs at the voice's rate.

*Oversampling* is off by default and restarts the plug-in. It is never chosen from the sample rate, so
that a session sounds alike and has the same latency at every rate: 0 or 1 sample.

## The editor

The bass itself lies across the window and its strings play: a click takes the fret under the
pointer, and a drag moves along. The engine still chooses the string, so a note clicked on one
string may sound, and show, on another.

## Checks

`plugin.rowan.response`: tuning at every setting, registers within 8 dB, palm mute and sustain, and
the seams. It drags up and down the fretboard in every mode, at both oversampling settings and at 48 and
96 kHz, and slides C6 to E1 in 5 ms, and in each case the peak stays within 2 or 3 dB of the same
notes struck alone.

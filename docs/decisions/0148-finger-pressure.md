# ADR-0148. Play a melody without striking another key

**Status** Accepted for development on 2026-12-17. Extends
[ADR-0127](0127-controller-lanes.md), [ADR-0128](0128-portable-instruments.md)
and [ADR-0133](0133-playing-a-turn.md).

## The musical problem

Strike a chord. Keep every key down. Lean into one note, give it to
another, and let a lower voice answer. The player can bring out a tune
from the middle of the chord without sounding another attack.

Our first try used a voice with a Weight knob. A modulation route from
polyphonic pressure to Weight made it sing. The project carried the
route to another studio. The instrument on its own didn't. Opening the
instrument as editable music code would also have meant silently losing
a connection that belonged to the player.

## Decision

Expose a signal, `pressure`, in the voice. The musician can choose
what leaning into the key does. A double reed can open, split into
two pitches and take a little while to close. A hammered string can
keep ringing as a bow takes over. This relationship is part of the
instrument. The filter time, resting tone and response to an ordinary
keyboard are up to the composer. Existing plug-in routes remain part
of the patch.

A voice reads its current note expression. It starts at zero. The
player also sends MIDI polyphonic key pressure to all active voices
with that port, channel and key. Channel pressure remains available
separately to the player as `aftertouch`. A voice that needs no
pressure keeps its generated script and identity.

Give a dry test key a specified, steady pressure. As with velocity,
keep that value through release. An audio score plays with no finger
on the sensor. A written or recorded performance on a live instrument
can change the pressure over time with its MIDI lanes. The performance
belongs to the song. Copying a voice to another song takes its
response along and leaves the original player's gestures behind.

## Limits

- A MIDI pressure message addresses a key. Overlapping unisons on one
  channel can share it. To specify different attacks on such notes,
  use turns. To play different curves, use separate channels.
- Pressure messages follow their own timeline, like a pedal. Moving a
  note does not move its pressure. Use the sounding key if harmony
  follow changes the pitch. A control point at the same tick as the
  attack reaches earlier voices before the new one starts.
- A dry key is a way to compare steady settings. Hear a gesture on the
  actual track with an in-mix preview, a piano-roll audition or playback.

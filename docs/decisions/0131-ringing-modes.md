# ADR-0131. Let a recording set a tuned body ringing

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md).

## The musical problem

A pair of claps has a rhythm. A set of open strings has a chord. Put
them in the same room and the clap should wake up the strings. The
player can put a finger on a ringing string and bend the pitch while
the stored energy dies away.

The time to lose 60 dB is easy to hear. A filter's Q takes some
arithmetic to give that time at each pitch. A fixed bank of resonances
also makes it hard to listen to one string, move a partial independently,
or reuse a single sound on a keyboard.

## Decision

Add one signal operation, `resonate(excitation, hz, ring_seconds [, strike])`.
Each instance models one mode of vibration. A body can be a sum of modes
with different frequencies, weights, decay times and positions in stereo.
The score can derive those values from a chord, a pitch map or measured
partials. The graph and its normal work estimate include every mode.

The state is a rotating pair. Its length measures stored level. Changing
the frequency turns the pair at a new speed and changing the decay
changes the loss from that point on. Neither adjustment needs to restart
the note or rescale its past.

Use distinct amounts for a sustained drive and a blow at note-on.
Normalize the drive for a sine held on pitch. This makes a single sample
of drive weaker at higher sample rates. Give the initial blow a direct
starting level so the same key will ring equally hard at different rates.
The score decides how long to let it ring. A pedal, an ADSR or a one-shot
can hold a note open.

## Consequences

The offline player and Script Player use the same equations and initial
conditions. The portable instrument contains ordinary music code.
A listener can hear the excitation, the response or the whole note with
that mode bypassed when the excitation carries sound. The trace keeps
the original strike reading while the cursor follows the moving pitch.

Nothing runs between notes. To let several hits excite the same body,
play one long note over that part of the recording. To change the chord
as a song develops, schedule the strings against the project harmony
and choose where the old ones die away. A dense bank of long, overlapping
strings costs real work and is subject to the existing voice and score
limits.

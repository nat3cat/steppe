# ADR-0142. Hear a piano-roll selection on its track

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0141](0141-words-in-the-roll.md).

## Which F?

The last player on *The Kept Seat* made the wheel quieter on the long
F. Try the composer's *ah* on that F. Then try it again, keeping the
quieter strike. The two differ most at the front of the note. We want
the pitch, breath and length the player chose, at that point in the
song. The producer may have put two instruments on the track, with a
curve opening one as the other falls away.

## Decision

Use the offline track renderer on a private copy. Resolve the word as
for an edit, with the same checks against **all** the notes. For example,
changing just one of two unisons could make them identical. Only after
that check, keep the chosen notes and the take's controllers on a private
MIDI source. Leave the rest of the pool alone.

Hear the take through the channel fader. This includes the other layers
on the track, its effects and the inputs the track needs. Other items on
the channel are quiet. The musician can hear the difference without
having to solo, unmute, create a take or interrupt the transport.

A timeline selection has a place. Start the renderer at the item edge
to deliver any earlier controllers, then trim to the first selected
attack. Retain the clock when the master rate moves. Choose one pass
that contains the selection. A launcher clip has no fixed song
position, so launch it once at beat zero.

A device preview uses the existing audition bus. Before playing the
result, check the song, branch, version and audition ticket again. Stop
or a later audition wins even if the earlier job finishes last. A file
is a record of the request at the time it was made.

## Alternatives and limits

- A score can play a note in isolation. That is useful for designing
  the voice. It cannot recreate a player's internal routes or a second
  instrument on the channel.
- A scratch instance of one instrument can play its current patch. It
  still needs a timeline to know what the knobs were doing on that F.
- Hearing the entire mix makes small differences hard to judge. Use a
  mix render after the edit to hear the returns and master as well.
- The preview starts from fresh effect state at the item edge. Earlier
  items, unselected notes, noise from a running device and the state of
  a free-running effect can all change what happens in the song.
  A short tail can end before the room dies away. The command reports
  render warnings. No project objects or undo steps record a preview.

## In the piano roll, 2026-12-16

The player chooses the layer whose words to use and compares the
current selection with a proposed word. The table shows the signed
amounts on the notes. Changing **Keep other turns** replays the
proposal. Apply is a separate edit, so reading and hearing a word
leave no trace in project history.

On the long F in *The Kept Seat*, the player had backed Seam off by
0.30. Choosing *ah* opens Sing and Vowel and returns Seam to its
base. Keeping the other turns leaves the quieter wheel strike under
the vowel. In a fresh studio both trials matched the corresponding
previews after Apply, sample for sample. Undo restored the first F.

## What the selection includes

Keep what shapes the chosen notes, including the fader, VCA gain,
audio inputs and sidechains. Leave incoming MIDI sends out. They may
play entirely different notes through this instrument. Lift the mute
gates on the selected strip, including its take, group and mute
automation. Keep gates on other members of the same group. A pass
hears any sustain or effects left by earlier passes of the chosen
notes. A note held over the start from the preceding cycle can be
the only thing the item plays. Unless the musician asks for that
fragment, prefer the earliest pass from zero containing the whole
selection. That way a brief tail cannot displace the next attack.

Check plug-in load preferences again before starting a device
audition. A musician can disable a layer without editing the song.
Similarly, the last value a gain envelope sent can remain in the
plug-in after the musician has removed that envelope. Use the stored
knob underneath it, or the whole stored state when a plug-in only
offers an opaque block of settings.

## A note that lasts a minute, 2026-12-17

In *Nobody Moves* there are only seven attacks, all on the downbeat.
When the F pushes through the chord in bar nine, playing from that
bar would miss the attack. Striking a new F there would change the
answer. Start at the item edge as usual and let the player mark which
beats to return. A window can start in the middle of an evolving
sound and end before the keys come up.

A cut is the first output frame that reaches its song position. Find
it alongside the render end in the renderer's inverse clock pass.
That gives adjacent windows exactly one common boundary, including
when a moving clock puts that point a fraction beyond a sample. It
also saves keeping a clock trace just to throw a lead-in away. We
still pay for rendering that lead-in, subject to the same frame limit.

# Session structure

## Where the signal goes

A track can be a channel, buss or master. The track tree also describes
mix routing. By default a channel feeds its parent, which can feed another
buss or a master. The `parent_send` setting controls this path.
`tr_0` is the main master. A project can have several masters.

The tree is only part of the signal path. `route.list` includes sends,
sidechains and connections to [racks](racks.md). A channel's input FX,
a take's FX and the track inserts are distinct chains. `plugin.describe`
inspects a plugin type and can try a patch on a temporary instance.
`fx.describe` addresses an instance already in the project.

A channel has one record input. Selecting device audio, hardware MIDI or
a rack Out replaces the previous input, even if the track is unarmed.
MIDI sends can still feed a rack's Notes module.

A launcher clip occupies a channel slot in a scene. An arrangement item
occupies a time span. Both can have several takes. A clip and an item
can share pooled MIDI, so an edit to the shared notes can surface in
both places. A scene launch and a written arrangement are separate states.

## Which layer changes

| Object | What belongs to it |
|---|---|
| Item | Arrangement position, length, fades, looping and the choice of active take |
| Take | Source mapping, gain, pitch, rate, stretch markers and take FX |
| Source | Recorded samples or MIDI data. Several takes can refer to the same source. |
| Envelope | A target parameter and its automation. An automation item can carry its own Music Code source. |

`take.list` exposes alternatives behind the active take. Comping splits
the arrangement at changes of take. The pieces retain their alternatives,
and `take.comp.get` reports the spans and crossfades. Removing the last
take also removes its item or clip.

`midi.get` can return written notes or the sounding pitches of a take
that follows project harmony. `midi.write` replaces the notation and keeps
the existing span. Notes beyond the end are stored but won't play there.
`midi.edit` supports local changes to notes with per-note knob turns.

A take marked **Music Code** retains the program that generated it.
`music.get` addresses an active score by **item** ID or a curve by
`automation_item`. A score can retain copies of earlier audio or MIDI input.
[Saved scores](music-code-songs.md) explains which changes a rewrite keeps.
A linked rack capture is a separate kind of snapshot.

## Where a time value starts

- Project beats count quarter notes from zero, even in compound meter.
  Bars start at one. `time.convert` uses the project's tempo and meter maps.
- An item's `position` and `length` in `item.set` use beats. Fades use seconds.
  The item's timebase determines what a later tempo edit preserves.
  `beats` follows musical position and duration, `time` preserves seconds,
  and `beats_position` follows the start beat with a fixed duration in seconds.
  `track` inherits the track setting.
- The `at` argument of `item.split` is a project beat. Zero-crossing snap looks up to 100 ms
  earlier in the active take before FX, fades and gain. Linked items split
  at the resulting time. With no crossing, the requested beat stands.
- Transient positions are seconds in the original source. Stretch markers pair
  `source_pos` with `item_pos`, both in seconds. A trim, rate change or warp
  can put the same hit at a different place on the timeline.
- `audio.quantize` uses stored hits. Slice mode at zero strength cuts unwarped
  material at the hits without shifting them. Warp mode can process aligned
  channels together. Warp links and ordinary edit groups have different scope.
- Microphones of one recording stay in phase at another speed only if the
  project knows them. `item.import` finds them by their sound, `item.add` does
  not look, and `audio.recording.join` links the files of given items.

## What a measurement includes

| Question | Signal |
|---|---|
| What is in the file? | `analyze.render` accepts a render or an audio file. `item.export` for audio extracts the covered source samples at their original rate and channel count. Playback processing is absent. |
| What leaves a channel? | `analyze.track` renders a beat range offline. Its taps are `pre_fx`, `pre_fader` and the default `post_fader`. |
| What reaches the mix? | A mix render includes downstream routing and master processing. `render.audition` can return a passage as audio. |
| What differs between two signals? | `analyze.compare` accepts files or track outputs. `analyze.masking` examines two tracks over a shared interval. |

A render or measurement that takes longer than 20 seconds answers with
`status: running` and its `job`. `job.wait` then returns the result.

A track's post-fader signal can differ from what reaches the listener through
its parent, parallel sends and master. `render.audition` compares project
versions at their actual levels. The `before` version plays first, then a gap,
then the requested version.

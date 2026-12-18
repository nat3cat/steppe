# Play and record a rack from Music Code

Start with [Ripple Loom](music-code.md#example-files) for a working example.
One wheel plays a reed in real time. A second voice answers the wheel's
notes and moves across the stereo field with its control voltage.

## Play a voice live

1. Choose a rack or create one with `rack.add`. Keep its `rack` and `out` IDs.
2. Give the voice a control, for example `local light = inlet("Light", 0, 1, .45)`.
   Use it in the sound passed to `instrument("Reed", ...)`. The order is
   name, minimum, maximum, default. The corresponding knob is
   `knob("Light", .45, 0, 1)`. Both generate the same instrument.
3. Run `music.instrument` with the source, `instrument:"Reed"`,
   `target:"rack"` and the rack ID in `rack`. The new Plugin module
   starts unwired. Save the returned `fx` and `module` IDs.
4. Use `cable.add` with `from` and `to`. Send the sequencer's pitch,
   gate and velocity outputs to the returned `ports.inputs.pitch`,
   `ports.inputs.gate` and `ports.inputs.velocity`. Send
   `ports.outputs.out_l` and `ports.outputs.out_r` to the Out module's
   `.l` and `.r` inputs. Send a control signal to `knobs.Light` with
   `amount:.45`. Use these returned addresses even if the voice name changes.
5. Check the result with `rack.probe`. For an edit, read
   `music.check {fx, include_source:true}` and supply its `fx_hash`, the
   same `fx`, the new source and `target:"fx"` to `music.instrument`.
   Keep cabled controls or deliberately disconnect them first.

In the editor use **Make playable → Add to rack**. Right-click the Plugin
module and choose **Edit in music code** to return to the voice.

## Send a written part into the rack

Use a [MIDI score](music-code-midi.md) with `music.write`. Put the Notes
module ID in `rack`, or the rack ID when it has just one Notes module.
Omit `item` and `track`. Check `rack.wiring` in the reply. The notes go to
the module's source channel or its home channel when available. Use
`new_track:true` to create a separate channel and MIDI route, leaving the
existing source playing. For later edits use the returned `item` alone.

## Answer a rack performance

Use the same range and start beat for both passes. Substitute the real
module and track IDs. Put the voltage recording on its own **muted** track
before capturing so a control signal stays out of the speakers.

```jsonl
{"command":"rack.capture","args":{"rack":"rk_1","pitch":"mo_3.pitch","gate":"mo_3.gate","velocity":"mo_3.touch","beats":16,"track":"tr_2"}}
{"command":"rack.capture","args":{"rack":"rk_1","port":"mo_3.light","beats":16,"track":"tr_3"}}
```

Use the first returned item as `part` and the second as `input` on
`music.check`, `music.preview` and `music.write`. In the score, iterate
`ipairs(part())` and sample `local light = buffer.input(0)` at
`1 + math.floor(seconds(n.beat) * sample_rate)` for each note `n`.
This reads a recording, so changing a cable during playback leaves the
answer intact.

## Take the song to another studio

Save the project and run `project.collect` with no arguments. Read
`unresolved` and inspect the proposed copies. For outside recordings,
check `project.media.collect`, then approve its own plan with
`dry_run:false` and `expect_hash` set to its `plan_hash`. This relinks
the active branch in one undo step. Inspect `remaining` for other branches
or missing recordings. Save again after any edits.

Run a fresh `project.collect`, inspect it and approve with that command's
own hash. Send the whole folder. At the destination, open the project,
check `music.bring`, then approve its plan to install generated voices.
Resolve any missing plug-ins and compare a render before relying on the copy.

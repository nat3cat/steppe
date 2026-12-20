# Play and record a rack from Music Code

A score can supply a playable voice, write MIDI to a rack or read a
captured performance. [Rack signal flow](racks.md) describes the live
connections. [Ripple Loom](music-code-examples.md#example-files) contains
source files for each direction.

## Play a voice live

`music.instrument` with `target:"rack"`, a `rack` ID and a named
`instrument` creates an unwired Plugin module. The result contains
two IDs and the cable endpoints.

| Result | Meaning |
|---|---|
| `module` | The rack node, including its `per_voice` switch |
| `fx` | The player instance that holds the voice |
| `ports.inputs` | Pitch, gate, velocity and pressure addresses |
| `ports.outputs` | Audio outputs `out_l` and `out_r` |
| `knobs` | Cable targets by control name. `inlet("Light", 0, 1, .45)` and `knob("Light", .45, 0, 1)` produce the same control. |

`music.check` with `fx` and `include_source:true` returns the voice and
`fx_hash`. A revision uses the same `fx` and hash with `target:"fx"`.
Cabled controls must remain compatible while connected.

In the editor use **Make playable → Add to rack**. Right-click the Plugin
module and choose **Edit in music code** to return to the voice.

For independent glides and accents, run `module.set` with the Plugin
module ID and `params:{"per_voice":true}`. A held note now follows its
pitch cable. Wire a unipolar signal to `ports.inputs.pressure` and use
`pressure` in the voice. Two notes on the same key can now have different
pressures and knob modulation. A mono cable reaches every note. Keep the
default off for a patch that samples pitch only at the start of a note.

## Turn a processor into a module

In Ripple Loom the Reed program uses the same wave shaper twice. Inside
the instrument it rounds a sawtooth. In the rack it shapes a slow control.
Declare the export alongside the component in the score.

```lua
local bend = component [[
struct Bend : Processor {
    double process(double x) { return tanh(1.6 * x) * .9; }
};]]
module("Bend", bend, {inputs={x="cv"}, output="cv"})
play(bend(saw(pitch)) * decay(.2) * .2, 0, "D4", 1)
```

The input names match the component's parameters. Each of the 16 channels
has its own state. Use `audio` for a sound processor. The other port kinds
are `cv`, `pitch`, `gate`, `unipolar` and `phase`.

Run `music.module` with the source, `export:"Bend"` and `dry_run:true`.
Inspect the generated source and ID. To install, repeat with `dry_run:false`.
Installing over an existing ID replaces that library module and reloads
patches using it. Choose a fresh `id` to keep both. Use the returned `id`
as `type` in `module.add`, then cable the new module using the keys in
`ports.inputs` and `ports.output`. Checking or playing the score alone
leaves the module library unchanged.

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
{"command":"rack.capture","args":{"rack":"rk_1","pitch":"mo_3.pitch","gate":"mo_3.gate","velocity":"mo_3.touch","beats":16,"link":true,"track":"tr_2"}}
{"command":"rack.capture","args":{"rack":"rk_1","port":"mo_3.light","beats":16,"link":true,"track":"tr_3"}}
```

Use the first returned item as `part` and the second as `input` on
`music.check`, `music.preview` and `music.write`. In the score, iterate
`ipairs(part())` and sample `local light = buffer.input(0)` at
`1 + math.floor(seconds(n.beat) * sample_rate)` for each note `n`.
This reads a recording, so changing a cable during playback leaves the
answer intact.

### Refresh a performance

With `link:true`, keep the printed take until you choose to update it.
Run `rack.capture.links` with the rack ID. For a stale take, review
`changed` and pass its `take` and `state_hash` to `rack.capture.refresh`
as `take` and `expect_hash`. Inspect the result before revising the
answer. If the take is edited, keep it and capture a new performance
separately, or use `rack.capture.detach` to keep it as an independent take.
A link watches the routes into the rack. Changes to audio upstream of those
routes may require a refresh even when the status says current.

Use `music.list` to check the answer's input and part. Regenerate with
`music.revise`, requesting `refresh_part` or `refresh_input` for the
sources you reviewed. Pass their current_hash values as `expect_part_hash`
or `expect_input_hash` on the target. Keep hand edits where supported.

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
For custom DSP scripts, review the collected source under the media
folder's `scripts` directory and install it with `dsp.write`.
Resolve any missing plug-ins and compare a render before relying on the copy.

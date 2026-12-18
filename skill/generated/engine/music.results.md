# `music` result fields

Generated from the command registry. Every field of the results too large to print whole in [`music.md`](music.md), one table per shape: an object's members as `field.member`, a list's items as `field[]` (`field[].member`), a map's values as `field.<key>`. Required is relative to the enclosing object. The exact JSON Schema: `registry.describe {command}` or `registry --markdown`.

## `music.check@1`

Back to [`music.check@1`](music.md#musiccheck1).

Shape 1 of 2: **`music_check`** (object). Synchronous result. With job true the reply is {job}; job.get returns this.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `kind` | string | yes | audio or midi, analysis for a report with no notes, or automation. |
| `position` | number | yes | Start in quarter beats. With mix, the mixed span. |
| `length` | number | yes | Quarter beats including tails. |
| `seed` | integer | yes | Random seed. |
| `sample_rate` | number | yes | Project rate of the render. |
| `frames` | integer | yes | Frames rendered. |
| `seconds` | number | yes | Length in seconds. |
| `events` | integer | yes | Strikes scheduled. |
| `controls` | array of object | yes | Declared controls. |
| `controls[].name` | string | yes | Name declared by control(). |
| `controls[].minimum` | number | yes | Lowest setting. |
| `controls[].maximum` | number | yes | Highest setting. |
| `controls[].initial` | number | yes | Declared default. |
| `controls[].value` | number | yes | Setting used by this run. |
| `controls[].signal` | boolean | yes | The control was read as a signal. |
| `instruments` | array of string | yes | Named voices. |
| `library_hash` | string |  | With library. Pass as library_hash. |
| `recipe_hash` | string |  | With item. Pass as expect_hash. |
| `item_position` | number |  | With item, its start in quarter beats. |
| `item_length` | number |  | With item, its length in quarter beats. |
| `input` | object |  | With input, the selected recording interval. |
| `input.hash` | string | yes | Media hash of the recording. |
| `input.first_frame` | integer | yes | First frame of the interval. |
| `input.frames` | integer | yes | Frames in the interval. |
| `input.range_hash` | string | yes | Pass as expect_input_hash. |
| `input.item` | string |  | The audio item chosen. |
| `input.status` | string |  | The item compared with the saved interval. |
| `input.current_hash` | string |  | range_hash of the item now. |
| `input.notice` | string |  | Timing advice. |
| `input.sample_rate` | number |  | Recording rate. |
| `input.channels` | integer |  | Recording channels. |
| `input.seconds` | number |  | Interval length. |
| `input.selector` | string |  | Pass as input to borrow this sample. |
| `input.wrap` | boolean |  | The interval runs past the end of the media. |
| `input.hits` | integer |  | Hits detected in the interval. |
| `buffers` | object |  | Only for a score that made buffers. |
| `buffers.created` | integer | yes | Buffers created. |
| `buffers.work` | integer | yes | Charged work units. |
| `buffers.work_limit` | integer | yes | Work allowed per run. |
| `buffers.memory_limit` | integer | yes | Bytes of buffer memory allowed. |
| `buffers.play_limit` | integer | yes | Buffer plays allowed. |
| `buffers.played` | array of object | yes | Each buffer a voice plays. |
| `buffers.played[].line` | integer | yes | First line that played it. |
| `buffers.played[].frames` | integer | yes | Length in frames. |
| `buffers.played[].sample_rate` | number or null | yes | Frames per second. |
| `buffers.played[].seconds` | number or null | yes | Length in seconds. |
| `buffers.played[].peak` | number or null | yes | Linear peak. |
| `buffers.played[].rms` | number or null | yes | Linear RMS. |
| `buffers.offline_only` | boolean | yes | A voice plays a buffer, so it cannot go live. |
| `buffers.live` | string |  | Why music.instrument refuses such a voice. |
| `env` | string |  | A drawing's lane. |
| `automation_item` | string |  | The drawing being regenerated. |
| `lane` | object |  | A drawing's lane. |
| `lane.param` | string | yes | Parameter. |
| `lane.object` | string | yes | Owner ID. |
| `lane.minimum` | number | yes | Lowest value. |
| `lane.maximum` | number | yes | Highest value. |
| `lane.unit` | string | yes | Lane units. |
| `lane.covers` | boolean | yes | The lane varies under the drawing. |
| `lane.start` | number | yes | Underlying value at the start. |
| `lane.end` | number | yes | Underlying value at the end. |
| `lane.profile` | array of number |  | With outline, 257 underlying samples. |
| `loop` | boolean |  | A drawing's item loops. |
| `baseline` | number |  | A drawing item's baseline. |
| `amplitude` | number |  | A drawing item's amplitude. |
| `blocked` | object |  | Why a drawing cannot be written. |
| `blocked.code` | string | yes | Error code a write would return. |
| `blocked.message` | string | yes | Why. |
| `blocked.hint` | string | yes | What to change. |
| `blocked.line` | integer |  | Source line, when known. |
| `points` | array of object |  | A drawing's points. |
| `points[].beat` | number | yes | Quarter beats. |
| `points[].scaled` | number or null | yes | After the item's amplitude. |
| `points[].value` | number | yes | Written value. |
| `points[].shape` | string | yes | Point shape. |
| `points[].tension` | number | yes | Shape tension. |
| `points[].line` | integer | yes | Source line. |
| `points[].base` | number | yes | Underlying value at the point. |
| `controls_dropped` | array of object |  | After a patch, saved settings the new score cannot use. |
| `controls_dropped[].name` | string | yes | Saved control name. |
| `controls_dropped[].value` | number | yes | Saved value the new score cannot use. |
| `midi_lanes` | array of object |  | MIDI only. The owner of each controller lane. |
| `midi_lanes[].id` | string | yes | Lane ID, such as ch1:cc64. |
| `midi_lanes[].owner` | string | yes | Who wrote the lane. |
| `midi_lanes[].events` | integer | yes | Events in the result. |
| `midi_lanes[].code_changed` | boolean | yes | The program changed this lane. |
| `midi_lanes[].player_changed` | boolean | yes | The player changed this lane. |
| `midi_lanes[].played_events` | integer | yes | Events the player wrote. |
| `midi_lanes[].code_events` | integer | yes | Events the program wrote. |
| `midi_controls` | integer |  | MIDI only. Controller events. |
| `turns` | object |  | Only when a strike turns a knob. |
| `turns.events` | integer | yes | Strikes with knob turns. |
| `turns.clamped` | integer | yes | Strikes with a turn clamped at a knob limit. |
| `edits` | object |  | With edits=keep, how the player's edits carried. |
| `edits.removed` | integer | yes | Program notes the player removed. |
| `edits.added` | integer | yes | Notes the player added. |
| `edits.absorbed` | integer | yes | Player notes the program now writes. |
| `edits.code_notes` | integer | yes | Notes from the program. |
| `edits.unchanged` | boolean | yes | Same as the previous take. |
| `edits.period` | number | yes | Quarter beats. |
| `edits.controls` | integer | yes | Controller events. |
| `edits.sysex` | integer | yes | System exclusive messages. |
| `part` | object |  | With part, the performance read. |
| `part.hash` | string | yes | Pass as expect_part_hash. |
| `part.length` | number | yes | Quarter beats. |
| `part.notes` | integer | yes | Notes. |
| `part.controls` | integer | yes | Controller events. |
| `part.item` | string |  | Source item. |
| `part.status` | string | yes | The saved part compared with its item. |
| `part.current_hash` | string |  | hash of the item now. |
| `part.ignored_sysex` | integer |  | System exclusive messages left out. |
| `part.ignored_turns` | integer |  | Notes whose knob turns were left out. |
| `fx_hash` | string |  | With fx. Pass as fx_hash. |
| `voice_hash` | string |  | With voice_file. Pass as voice_hash. |
| `warnings` | array of string or object |  | Mix and installed-instrument notices. |
| `at` | object |  | A drawing's value at the requested beat. |
| `at.beat` | number | yes | Item-relative beat. |
| `at.source_beat` | number | yes | Beat in the drawing. |
| `at.base` | number | yes | Underlying value. |
| `at.value` | number | yes | Written value. |
| `at.line` | integer | yes | Source line of the segment. |
| `at.scaled` | number or null | yes | After the item's amplitude. |
| `outline` | array of object |  | With outline, the first 1024 strikes. |
| `outline[].event` | integer | yes | Strike number, from 1. |
| `outline[].line` | integer | yes | Source line that scheduled it, from 1. 0 for a played note. |
| `outline[].beat` | number | yes | Start in quarter beats from the source origin. |
| `outline[].length` | number | yes | Written length in quarter beats. |
| `outline[].pitch` | integer | yes | MIDI key, 69 for an unpitched emit. |
| `outline[].cents` | number | yes | Fine tuning from the key. |
| `outline[].offset` | number | yes | Per-hit time in seconds read by offset. |
| `outline[].send` | number | yes | Amount sent to the shared echo and room. |
| `outline[].gain` | number | yes | Linear note gain. |
| `outline[].pan` | number | yes | -1 left to 1 right. |
| `outline[].velocity` | number | yes | 0..1. |
| `outline[].instrument` | string | yes | Voice name, empty for an unnamed expression. |
| `outline[].start_frame` | integer | yes | First frame, relative to the source origin. |
| `outline[].end_frame` | integer | yes | Frame after the release ends. |
| `outline[].column` | integer |  | Byte column of a phrase token, from 1. |
| `outline[].word` | string |  | Written word. |
| `outline[].turn` | object |  | Knob turns for this strike by control name. |
| `outline[].turn.<key>.base` | number | yes | The knob's setting before the turn. |
| `outline[].turn.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `outline[].turn.<key>.value` | number | yes | The value played, within the knob's range. |
| `outline[].turn.<key>.clamped` | boolean | yes | The range limited the turn. |
| `outline[].ring` | number |  | Sustained MIDI gate in quarter beats. |
| `outline[].channel` | integer |  | MIDI channel 1..16. |
| `outline[].note_index` | integer |  | Zero-based index in midi.notes after writing. |
| `outline[].release_velocity` | integer |  | MIDI release velocity. |
| `outline[].by_hand` | boolean |  | A player's note kept with edits=keep. |
| `midi_outline` | array of object |  | With outline on MIDI, the first 1024 controller events. |
| `midi_outline[].lane` | string | yes | Lane ID such as ch1:cc64. |
| `midi_outline[].beat` | number | yes | Quarter beats. |
| `midi_outline[].channel` | integer | yes | MIDI channel 1..16. |
| `midi_outline[].kind` | string | yes | Controller kind. |
| `midi_outline[].number` | integer | yes | Controller number. |
| `midi_outline[].value` | integer | yes | Raw controller value. |
| `source_beat` | number |  | With at, the beat in the source. |
| `source_frame` | integer |  | With at, the frame in the source. |
| `active` | array of object |  | With at, up to 64 sounding strikes. |
| `active[].event` | integer | yes | Strike number, from 1. |
| `active[].line` | integer | yes | Source line that scheduled it, from 1. 0 for a played note. |
| `active[].beat` | number | yes | Start in quarter beats from the source origin. |
| `active[].length` | number | yes | Written length in quarter beats. |
| `active[].pitch` | integer | yes | MIDI key, 69 for an unpitched emit. |
| `active[].cents` | number | yes | Fine tuning from the key. |
| `active[].offset` | number | yes | Per-hit time in seconds read by offset. |
| `active[].send` | number | yes | Amount sent to the shared echo and room. |
| `active[].gain` | number | yes | Linear note gain. |
| `active[].pan` | number | yes | -1 left to 1 right. |
| `active[].velocity` | number | yes | 0..1. |
| `active[].instrument` | string | yes | Voice name, empty for an unnamed expression. |
| `active[].start_frame` | integer | yes | First frame, relative to the source origin. |
| `active[].end_frame` | integer | yes | Frame after the release ends. |
| `active[].column` | integer |  | Byte column of a phrase token, from 1. |
| `active[].word` | string |  | Written word. |
| `active[].turn` | object |  | Knob turns for this strike by control name. |
| `active[].turn.<key>.base` | number | yes | The knob's setting before the turn. |
| `active[].turn.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `active[].turn.<key>.value` | number | yes | The value played, within the knob's range. |
| `active[].turn.<key>.clamped` | boolean | yes | The range limited the turn. |
| `active[].ring` | number |  | Sustained MIDI gate in quarter beats. |
| `active[].channel` | integer |  | MIDI channel 1..16. |
| `active[].note_index` | integer |  | Zero-based index in midi.notes after writing. |
| `active[].release_velocity` | integer |  | MIDI release velocity. |
| `active[].by_hand` | boolean |  | A player's note kept with edits=keep. |
| `active_count` | integer |  | With at, all sounding strikes. |
| `source` | string |  | With include_source, the program after any patch. |
| `report` | value |  | Values given to report(name, value). |
| `live_node_limit` | integer | yes | Nodes a live instrument may use. |
| `instrument_nodes` | object | yes | Nodes per named voice. |
| `instrument_keyboard` | object |  | Keyboard response per voice. |
| `instrument_keyboard.<key>.gain` | number | yes | Starting gain. |
| `instrument_keyboard.<key>.voices` | integer | yes | Polyphony. |
| `instrument_keyboard.<key>.dynamics` | string | yes | What velocity changes. |
| `instrument_keyboard.<key>.articulation` | number | yes | Starting articulation. |
| `instrument_keyboard.<key>.pressure` | boolean |  | The voice reads per-key pressure. |
| `instrument_words` | object |  | Named turns per voice and word. |
| `instrument_words.<key>.<key>.<key>.base` | number | yes | The knob's setting before the turn. |
| `instrument_words.<key>.<key>.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `instrument_words.<key>.<key>.<key>.value` | number | yes | The value played, within the knob's range. |
| `instrument_words.<key>.<key>.<key>.clamped` | boolean | yes | The range limited the turn. |
| `instrument_material` | array of string |  | Voices that read the recording. |
| `instrument_keys` | object |  | Playable keys of sparse by_key voices. |
| `node_samples` | integer | yes | Work of this score. |
| `render_budget` | integer | yes | Work allowed for a render. |
| `renderable` | boolean | yes | Fits the interactive limits for audio rendering. |
| `profile` | string |  | A background or extended check's profile. |
| `refusal` | object |  | With profile, why an interactive write refuses an unrenderable score. |
| `refusal.code` | string | yes | Error code a write would return. |
| `refusal.message` | string | yes | Why. |
| `refusal.hint` | string | yes | What to change. |
| `refusal.line` | integer |  | Source line, when known. |
| `profile_renderable` | boolean |  | With profile, whether a write job under that profile renders the score. |
| `profile_render_budget` | integer |  | With profile, the work that profile allows a render. |
| `profile_refusal` | object |  | With profile, why a write under it refuses an unrenderable score. |
| `profile_refusal.code` | string | yes | Error code a write would return. |
| `profile_refusal.message` | string | yes | Why. |
| `profile_refusal.hint` | string | yes | What to change. |
| `profile_refusal.line` | integer |  | Source line, when known. |
| `voice_costs` | array of object | yes | Most expensive voices first, at most 32. |
| `voice_costs[].instrument` | string | yes | Voice. |
| `voice_costs[].line` | integer | yes | Source line. |
| `voice_costs[].events` | integer | yes | Strikes. |
| `voice_costs[].nodes` | integer | yes | Weighted nodes per frame. |
| `voice_costs[].node_samples` | integer | yes | Work. |

Shape 2 of 2: **`music_job`** (object). With job true. Follow it with job.get for the result.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `job` | string | yes | Job ID. |
| `warnings` | array of object |  |  |

## `music.preview@1`

Back to [`music.preview@1`](music.md#musicpreview1).

Shape 1 of 2: **`music_preview`** (object). Synchronous result. With job true the reply is {job}; job.get returns this.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `kind` | string | yes | audio or midi, or automation for a drawing. audio for a key. |
| `position` | number | yes | Start in quarter beats. With mix, the mixed span. |
| `length` | number | yes | Quarter beats including tails. |
| `seed` | integer | yes | Random seed. |
| `sample_rate` | number | yes | Project rate of the render. |
| `frames` | integer | yes | Frames rendered. |
| `seconds` | number | yes | Length in seconds. |
| `events` | integer | yes | Strikes scheduled. |
| `controls` | array of object | yes | Declared controls. |
| `controls[].name` | string | yes | Name declared by control(). |
| `controls[].minimum` | number | yes | Lowest setting. |
| `controls[].maximum` | number | yes | Highest setting. |
| `controls[].initial` | number | yes | Declared default. |
| `controls[].value` | number | yes | Setting used by this run. |
| `controls[].signal` | boolean | yes | The control was read as a signal. |
| `instruments` | array of string | yes | Named voices. |
| `library_hash` | string |  | With library. Pass as library_hash. |
| `recipe_hash` | string |  | With item. Pass as expect_hash. |
| `item_position` | number |  | With item, its start in quarter beats. |
| `item_length` | number |  | With item, its length in quarter beats. |
| `input` | object |  | With input, the selected recording interval. |
| `input.hash` | string | yes | Media hash of the recording. |
| `input.first_frame` | integer | yes | First frame of the interval. |
| `input.frames` | integer | yes | Frames in the interval. |
| `input.range_hash` | string | yes | Pass as expect_input_hash. |
| `input.item` | string |  | The audio item chosen. |
| `input.status` | string |  | The item compared with the saved interval. |
| `input.current_hash` | string |  | range_hash of the item now. |
| `input.notice` | string |  | Timing advice. |
| `input.sample_rate` | number |  | Recording rate. |
| `input.channels` | integer |  | Recording channels. |
| `input.seconds` | number |  | Interval length. |
| `input.selector` | string |  | Pass as input to borrow this sample. |
| `input.wrap` | boolean |  | The interval runs past the end of the media. |
| `input.hits` | integer |  | Hits detected in the interval. |
| `buffers` | object |  | Only for a score that made buffers. |
| `buffers.created` | integer | yes | Buffers created. |
| `buffers.work` | integer | yes | Charged work units. |
| `buffers.work_limit` | integer | yes | Work allowed per run. |
| `buffers.memory_limit` | integer | yes | Bytes of buffer memory allowed. |
| `buffers.play_limit` | integer | yes | Buffer plays allowed. |
| `buffers.played` | array of object | yes | Each buffer a voice plays. |
| `buffers.played[].line` | integer | yes | First line that played it. |
| `buffers.played[].frames` | integer | yes | Length in frames. |
| `buffers.played[].sample_rate` | number or null | yes | Frames per second. |
| `buffers.played[].seconds` | number or null | yes | Length in seconds. |
| `buffers.played[].peak` | number or null | yes | Linear peak. |
| `buffers.played[].rms` | number or null | yes | Linear RMS. |
| `buffers.offline_only` | boolean | yes | A voice plays a buffer, so it cannot go live. |
| `buffers.live` | string |  | Why music.instrument refuses such a voice. |
| `env` | string |  | A drawing's lane. |
| `automation_item` | string |  | The drawing being regenerated. |
| `lane` | object |  | A drawing's lane. |
| `lane.param` | string | yes | Parameter. |
| `lane.object` | string | yes | Owner ID. |
| `lane.minimum` | number | yes | Lowest value. |
| `lane.maximum` | number | yes | Highest value. |
| `lane.unit` | string | yes | Lane units. |
| `lane.covers` | boolean | yes | The lane varies under the drawing. |
| `lane.start` | number | yes | Underlying value at the start. |
| `lane.end` | number | yes | Underlying value at the end. |
| `lane.profile` | array of number |  | With outline, 257 underlying samples. |
| `loop` | boolean |  | A drawing's item loops. With play, whether the audition repeats. |
| `baseline` | number |  | A drawing item's baseline. |
| `amplitude` | number |  | A drawing item's amplitude. |
| `blocked` | object |  | Why a drawing cannot be written. |
| `blocked.code` | string | yes | Error code a write would return. |
| `blocked.message` | string | yes | Why. |
| `blocked.hint` | string | yes | What to change. |
| `blocked.line` | integer |  | Source line, when known. |
| `points` | array of object |  | A drawing's points. |
| `points[].beat` | number | yes | Quarter beats. |
| `points[].scaled` | number or null | yes | After the item's amplitude. |
| `points[].value` | number | yes | Written value. |
| `points[].shape` | string | yes | Point shape. |
| `points[].tension` | number | yes | Shape tension. |
| `points[].line` | integer | yes | Source line. |
| `points[].base` | number | yes | Underlying value at the point. |
| `controls_dropped` | array of object |  | After a patch, saved settings the new score cannot use. |
| `controls_dropped[].name` | string | yes | Saved control name. |
| `controls_dropped[].value` | number | yes | Saved value the new score cannot use. |
| `midi_lanes` | array of object |  | MIDI only. The owner of each controller lane. |
| `midi_lanes[].id` | string | yes | Lane ID, such as ch1:cc64. |
| `midi_lanes[].owner` | string | yes | Who wrote the lane. |
| `midi_lanes[].events` | integer | yes | Events in the result. |
| `midi_lanes[].code_changed` | boolean | yes | The program changed this lane. |
| `midi_lanes[].player_changed` | boolean | yes | The player changed this lane. |
| `midi_lanes[].played_events` | integer | yes | Events the player wrote. |
| `midi_lanes[].code_events` | integer | yes | Events the program wrote. |
| `midi_controls` | integer |  | MIDI only. Controller events. |
| `turns` | object |  | Only when a strike turns a knob. |
| `turns.events` | integer | yes | Strikes with knob turns. |
| `turns.clamped` | integer | yes | Strikes with a turn clamped at a knob limit. |
| `edits` | object |  | With edits=keep, how the player's edits carried. |
| `edits.removed` | integer | yes | Program notes the player removed. |
| `edits.added` | integer | yes | Notes the player added. |
| `edits.absorbed` | integer | yes | Player notes the program now writes. |
| `edits.code_notes` | integer | yes | Notes from the program. |
| `edits.unchanged` | boolean | yes | Same as the previous take. |
| `edits.period` | number | yes | Quarter beats. |
| `edits.controls` | integer | yes | Controller events. |
| `edits.sysex` | integer | yes | System exclusive messages. |
| `part` | object |  | With part, the performance read. |
| `part.hash` | string | yes | Pass as expect_part_hash. |
| `part.length` | number | yes | Quarter beats. |
| `part.notes` | integer | yes | Notes. |
| `part.controls` | integer | yes | Controller events. |
| `part.item` | string |  | Source item. |
| `part.status` | string | yes | The saved part compared with its item. |
| `part.current_hash` | string |  | hash of the item now. |
| `part.ignored_sysex` | integer |  | System exclusive messages left out. |
| `part.ignored_turns` | integer |  | Notes whose knob turns were left out. |
| `fx_hash` | string |  | With fx. Pass as fx_hash. |
| `voice_hash` | string |  | With voice_file. Pass as voice_hash. |
| `warnings` | array of string or object |  | Mix and installed-instrument notices. |
| `key` | integer |  | With key, the MIDI key. |
| `hold` | number |  | With key, seconds held. |
| `velocity` | number |  | With key, 0..1. |
| `keyboard` | object |  | With key, the voice's response. |
| `keyboard.gain` | number | yes | Starting gain. |
| `keyboard.voices` | integer | yes | Polyphony. |
| `keyboard.dynamics` | string | yes | What velocity changes. |
| `keyboard.articulation` | number | yes | Starting articulation. |
| `keyboard.pressure` | boolean |  | The voice reads per-key pressure. |
| `pressure` | number |  | With key on a pressure voice, 0..1. |
| `word` | string |  | With key, the word auditioned. |
| `turn` | object |  | With key and word, its turns by control name. |
| `turn.<key>.base` | number | yes | The knob's setting before the turn. |
| `turn.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `turn.<key>.value` | number | yes | The value played, within the knob's range. |
| `turn.<key>.clamped` | boolean | yes | The range limited the turn. |
| `instrument` | string |  | With key, the voice. |
| `stage_edit` | object |  | With swap, the checked edit. |
| `stage_edit.patch` | array of object | yes | Apply with patch to keep the swap. |
| `stage_edit.patch[].line` | integer | yes | Line, from 1. |
| `stage_edit.patch[].column` | integer | yes | Byte column, from 1. |
| `stage_edit.patch[].old` | string | yes | Text to replace. |
| `stage_edit.patch[].new` | string | yes | Replacement. |
| `stage_edit.events` | integer | yes | Strikes whose voice uses this operation. |
| `stage_edit.instruments` | array of string | yes | Voices affected. |
| `word_edit` | object |  | With event and word, a source edit or the reason there is none. |
| `word_edit.reason` | string |  | Why no edit is offered. |
| `word_edit.patch` | array of object |  | Apply with patch. |
| `word_edit.patch[].line` | integer | yes | Line, from 1. |
| `word_edit.patch[].column` | integer | yes | Byte column, from 1. |
| `word_edit.patch[].old` | string | yes | Text to replace. |
| `word_edit.patch[].new` | string | yes | Replacement. |
| `word_edit.events` | array of integer |  | Strikes the edit changes, from 1. |
| `mix` | boolean |  | Heard in the arrangement. |
| `tap` | string |  | Stage heard. |
| `without` | string |  | Stage or input left out. |
| `listen_gain_db` | number |  | Trim applied to tap or without. |
| `dc_removed` | boolean |  | Offset removed for tap or without. |
| `solo` | object |  | With event, the strike heard. |
| `solo.event` | integer | yes | Strike number, from 1. |
| `solo.line` | integer | yes | Source line that scheduled it, from 1. 0 for a played note. |
| `solo.beat` | number | yes | Start in quarter beats from the source origin. |
| `solo.length` | number | yes | Written length in quarter beats. |
| `solo.pitch` | integer | yes | MIDI key, 69 for an unpitched emit. |
| `solo.cents` | number | yes | Fine tuning from the key. |
| `solo.offset` | number | yes | Per-hit time in seconds read by offset. |
| `solo.send` | number | yes | Amount sent to the shared echo and room. |
| `solo.gain` | number | yes | Linear note gain. |
| `solo.pan` | number | yes | -1 left to 1 right. |
| `solo.velocity` | number | yes | 0..1. |
| `solo.instrument` | string | yes | Voice name, empty for an unnamed expression. |
| `solo.start_frame` | integer | yes | First frame, relative to the source origin. |
| `solo.end_frame` | integer | yes | Frame after the release ends. |
| `solo.column` | integer |  | Byte column of a phrase token, from 1. |
| `solo.word` | string |  | Written word. |
| `solo.turn` | object |  | Knob turns for this strike by control name. |
| `solo.turn.<key>.base` | number | yes | The knob's setting before the turn. |
| `solo.turn.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `solo.turn.<key>.value` | number | yes | The value played, within the knob's range. |
| `solo.turn.<key>.clamped` | boolean | yes | The range limited the turn. |
| `solo.ring` | number |  | Sustained MIDI gate in quarter beats. |
| `solo.channel` | integer |  | MIDI channel 1..16. |
| `solo.note_index` | integer |  | Zero-based index in midi.notes after writing. |
| `solo.release_velocity` | integer |  | MIDI release velocity. |
| `solo.by_hand` | boolean |  | A player's note kept with edits=keep. |
| `peak` | number | yes | Linear peak before encoding. |
| `reference_voice` | boolean | yes | MIDI heard through a neutral voice. |
| `reference_controllers` | array of string |  | Controllers the reference voice follows. |
| `audition` | string |  | With play, the audition ID. |
| `audition_seconds` | number |  | With play, seconds queued. |
| `truncated` | boolean |  | With play, the audition was shortened. |
| `path` | string |  | Without play, the preview file. |
| `format` | string |  | File format. |
| `file_sample_rate` | number |  | File rate. |
| `inline_audio` | array of object |  | Synchronous with include_audio, the attached file. |
| `inline_audio[].path` | string | yes | File. |
| `inline_audio[].bytes` | integer |  | Size. |
| `inline_audio[].mime_type` | string |  | Attached as this type. |
| `inline_audio[].reason` | string |  | Why it was not attached. |

Shape 2 of 2: **`music_job`** (object). With job true. Follow it with job.get for the result.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `job` | string | yes | Job ID. |
| `warnings` | array of object |  |  |

## `music.trace@1`

Back to [`music.trace@1`](music.md#musictrace1).

Shape 1 of 2: **`music_trace`** (object). Synchronous result. With job true the reply is {job}; job.get returns this.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `instrument` | string | yes | Voice of the strike. |
| `kind` | string |  | audio for a test key. |
| `seconds` | number | yes | Cursor from note-on. |
| `sample_rate` | number | yes | Render rate. |
| `peak` | number | yes | Output peak. |
| `frames` | integer | yes | Strike length. |
| `cursor` | number | yes | Seconds read. |
| `first` | integer | yes | First row, from 1. |
| `total` | integer | yes | Rows in the path. |
| `stages` | array of object | yes | Inputs to output. Set detail for every operation. |
| `stages[].id` | string | yes | Pass as tap, without or swap.stage. |
| `stages[].op` | string | yes | Operation. |
| `stages[].label` | string | yes | Display name. |
| `stages[].line` | integer | yes | Source line. |
| `stages[].uses` | integer | yes | Uses in this voice. |
| `stages[].stereo` | boolean | yes | Two channels. |
| `stages[].output` | boolean | yes | The voice output. |
| `stages[].sound` | boolean | yes | An audio-rate signal. |
| `stages[].listen` | boolean | yes | Can be heard with tap. |
| `stages[].bypass` | boolean | yes | Can be skipped with without. |
| `stages[].peak` | number | yes | Linear peak over the strike. |
| `stages[].rms` | number | yes | RMS over the strike. |
| `stages[].mean` | number | yes | Mean over the strike. |
| `stages[].value` | number | yes | Left value at the cursor. |
| `stages[].alternatives` | array of string |  | Operations for swap.op. |
| `stages[].harmonics` | array of object |  | Written weights of harmonics(). |
| `stages[].harmonics[].sine` | number | yes | Sine weight. |
| `stages[].harmonics[].cosine` | number | yes | Cosine weight. |
| `stages[].harmonics[].level` | number or null | yes | Amplitude. |
| `stages[].component` | object |  | A component stage. |
| `stages[].component.name` | string | yes | Component. |
| `stages[].component.inputs` | array of string | yes | process() parameters. |
| `stages[].component.states` | integer | yes | State variables. |
| `stages[].component.instructions` | integer | yes | Instructions. |
| `stages[].component.cost` | integer | yes | Cost per sample. |
| `stages[].component.source` | string | yes | Canonical text. |
| `stages[].right` | number |  | Right value at the cursor. |
| `stages[].turn` | object |  | A knob turned for this note. |
| `stages[].turn.base` | number | yes | The knob's setting before the turn. |
| `stages[].turn.amount` | number | yes | The requested change, in the knob's units. |
| `stages[].turn.value` | number | yes | The value played, within the knob's range. |
| `stages[].turn.clamped` | boolean | yes | The range limited the turn. |
| `stages[].unit` | string |  | Units. |
| `stages[].inputs` | array of object |  | Inlets. |
| `stages[].inputs[].id` | string | yes | Source stage ID. |
| `stages[].inputs[].name` | string | yes | Inlet. |
| `stages[].inputs[].value` | number | yes | Value at the cursor. |
| `stages[].inputs[].at_start` | boolean |  | Read at onset. |
| `stages[].inputs[].unit` | string |  | Units. |
| `stages[].inputs[].right` | number |  | Right value. |
| `stages[].inputs[].right_id` | string |  | Right source stage ID. |
| `stages[].inputs[].mute` | string |  | Pass as without to hear this use left out. |
| `stages[].inputs[].source` | object |  | With connections. |
| `stages[].inputs[].source.step` | integer | yes | Stage step, from 1. |
| `stages[].inputs[].source.op` | string | yes | Operation. |
| `stages[].inputs[].source.label` | string | yes | Display name. |
| `stages[].inputs[].source.line` | integer | yes | Source line. |
| `stages[].inputs[].source.channel` | string |  | Only one side. |
| `stages[].inputs[].source.knobs` | array of string |  | Controls feeding it. |
| `stages[].inputs[].right_source` | object |  | With connections. |
| `stages[].inputs[].right_source.step` | integer | yes | Stage step, from 1. |
| `stages[].inputs[].right_source.op` | string | yes | Operation. |
| `stages[].inputs[].right_source.label` | string | yes | Display name. |
| `stages[].inputs[].right_source.line` | integer | yes | Source line. |
| `stages[].inputs[].right_source.channel` | string |  | Only one side. |
| `stages[].inputs[].right_source.knobs` | array of string |  | Controls feeding it. |
| `stages[].bins` | array of array of number |  | With bins, [low, high, first sample] per bin. |
| `stages[].weight_list` | boolean |  | harmonics() has a literal weight list. |
| `stages[].step` | integer |  | With connections, step from 1. |
| `stages[].feeds` | array of object |  | With connections, where the output goes. |
| `stages[].feeds[].step` | integer | yes | Stage step, from 1. |
| `stages[].feeds[].op` | string | yes | Operation. |
| `stages[].feeds[].label` | string | yes | Display name. |
| `stages[].feeds[].line` | integer | yes | Source line. |
| `stages[].feeds[].channel` | string |  | Only one side. |
| `stages[].feeds[].id` | string | yes | Stage ID. |
| `stages[].feeds[].input` | string | yes | Inlet. |
| `stages[].feeds[].side` | string |  | Side of a split stereo input. |
| `window` | object |  | With window_seconds. |
| `window.first_frame` | integer | yes | From note-on. |
| `window.frames` | integer | yes | Frames in the window. |
| `next` | integer |  | Pass as first for the next page. |
| `lines` | object | yes | Source text of the stages, by line number. |
| `lines_omitted` | boolean |  | Some lines exceeded 8192 bytes. |
| `recipe_hash` | string |  | With item. |
| `library_hash` | string |  | With library. |
| `key` | integer |  | With key, the MIDI key. |
| `hold` | number |  | With key, seconds held. |
| `velocity` | number |  | With key, 0..1. |
| `keyboard` | object |  | With key, the voice's response. |
| `keyboard.gain` | number | yes | Starting gain. |
| `keyboard.voices` | integer | yes | Polyphony. |
| `keyboard.dynamics` | string | yes | What velocity changes. |
| `keyboard.articulation` | number | yes | Starting articulation. |
| `keyboard.pressure` | boolean |  | The voice reads per-key pressure. |
| `pressure` | number |  | With key on a pressure voice, 0..1. |
| `word` | string |  | With key, the word auditioned. |
| `turn` | object |  | With key and word, its turns by control name. |
| `turn.<key>.base` | number | yes | The knob's setting before the turn. |
| `turn.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `turn.<key>.value` | number | yes | The value played, within the knob's range. |
| `turn.<key>.clamped` | boolean | yes | The range limited the turn. |
| `solo` | object |  | With event, the strike traced. |
| `solo.event` | integer | yes | Strike number, from 1. |
| `solo.line` | integer | yes | Source line that scheduled it, from 1. 0 for a played note. |
| `solo.beat` | number | yes | Start in quarter beats from the source origin. |
| `solo.length` | number | yes | Written length in quarter beats. |
| `solo.pitch` | integer | yes | MIDI key, 69 for an unpitched emit. |
| `solo.cents` | number | yes | Fine tuning from the key. |
| `solo.offset` | number | yes | Per-hit time in seconds read by offset. |
| `solo.send` | number | yes | Amount sent to the shared echo and room. |
| `solo.gain` | number | yes | Linear note gain. |
| `solo.pan` | number | yes | -1 left to 1 right. |
| `solo.velocity` | number | yes | 0..1. |
| `solo.instrument` | string | yes | Voice name, empty for an unnamed expression. |
| `solo.start_frame` | integer | yes | First frame, relative to the source origin. |
| `solo.end_frame` | integer | yes | Frame after the release ends. |
| `solo.column` | integer |  | Byte column of a phrase token, from 1. |
| `solo.word` | string |  | Written word. |
| `solo.turn` | object |  | Knob turns for this strike by control name. |
| `solo.turn.<key>.base` | number | yes | The knob's setting before the turn. |
| `solo.turn.<key>.amount` | number | yes | The requested change, in the knob's units. |
| `solo.turn.<key>.value` | number | yes | The value played, within the knob's range. |
| `solo.turn.<key>.clamped` | boolean | yes | The range limited the turn. |
| `solo.ring` | number |  | Sustained MIDI gate in quarter beats. |
| `solo.channel` | integer |  | MIDI channel 1..16. |
| `solo.note_index` | integer |  | Zero-based index in midi.notes after writing. |
| `solo.release_velocity` | integer |  | MIDI release velocity. |
| `solo.by_hand` | boolean |  | A player's note kept with edits=keep. |
| `controls_dropped` | array of object |  | After a patch, saved settings the new score cannot use. |
| `controls_dropped[].name` | string | yes | Saved control name. |
| `controls_dropped[].value` | number | yes | Saved value the new score cannot use. |
| `midi_lanes` | array of object |  | MIDI only. The owner of each controller lane. |
| `midi_lanes[].id` | string | yes | Lane ID, such as ch1:cc64. |
| `midi_lanes[].owner` | string | yes | Who wrote the lane. |
| `midi_lanes[].events` | integer | yes | Events in the result. |
| `midi_lanes[].code_changed` | boolean | yes | The program changed this lane. |
| `midi_lanes[].player_changed` | boolean | yes | The player changed this lane. |
| `midi_lanes[].played_events` | integer | yes | Events the player wrote. |
| `midi_lanes[].code_events` | integer | yes | Events the program wrote. |
| `midi_controls` | integer |  | MIDI only. Controller events. |
| `turns` | object |  | Only when a strike turns a knob. |
| `turns.events` | integer | yes | Strikes with knob turns. |
| `turns.clamped` | integer | yes | Strikes with a turn clamped at a knob limit. |
| `edits` | object |  | With edits=keep, how the player's edits carried. |
| `edits.removed` | integer | yes | Program notes the player removed. |
| `edits.added` | integer | yes | Notes the player added. |
| `edits.absorbed` | integer | yes | Player notes the program now writes. |
| `edits.code_notes` | integer | yes | Notes from the program. |
| `edits.unchanged` | boolean | yes | Same as the previous take. |
| `edits.period` | number | yes | Quarter beats. |
| `edits.controls` | integer | yes | Controller events. |
| `edits.sysex` | integer | yes | System exclusive messages. |
| `part` | object |  | With part, the performance read. |
| `part.hash` | string | yes | Pass as expect_part_hash. |
| `part.length` | number | yes | Quarter beats. |
| `part.notes` | integer | yes | Notes. |
| `part.controls` | integer | yes | Controller events. |
| `part.item` | string |  | Source item. |
| `part.status` | string | yes | The saved part compared with its item. |
| `part.current_hash` | string |  | hash of the item now. |
| `part.ignored_sysex` | integer |  | System exclusive messages left out. |
| `part.ignored_turns` | integer |  | Notes whose knob turns were left out. |
| `fx_hash` | string |  | With fx. Pass as fx_hash. |
| `voice_hash` | string |  | With voice_file. Pass as voice_hash. |
| `warnings` | array of string or object |  | Mix and installed-instrument notices. |

Shape 2 of 2: **`music_job`** (object). With job true. Follow it with job.get for the result.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `job` | string | yes | Job ID. |
| `warnings` | array of object |  |  |

# `engine` result fields

Generated from the command registry. Every field of the results too large to print whole in [`engine.md`](engine.md), one table per shape: an object's members as `field.member`, a list's items as `field[]` (`field[].member`), a map's values as `field.<key>`. Required is relative to the enclosing object. The exact JSON Schema: `registry.describe {command}` or `registry --markdown`.

## `engine.start@1`

Back to [`engine.start@1`](engine.md#enginestart1).

**`engine_status`** (object)

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `running` | boolean | yes |  |
| `preparing_audio` | boolean | yes |  |
| `prepared_version` | integer | yes |  |
| `preparation_version` | integer | yes |  |
| `preparation_error` | string | yes |  |
| `backend` | string | yes |  |
| `sample_rate` | number | yes |  |
| `block` | integer | yes |  |
| `period` | integer | yes |  |
| `plan_latency` | integer | yes |  |
| `device_latency` | integer | yes |  |
| `xruns` | integer | yes |  |
| `bridge_late` | integer | yes |  |
| `bridge_timing` | object | yes |  |
| `bridge_timing.calls` | integer | yes |  |
| `bridge_timing.late` | integer | yes |  |
| `bridge_timing.settles` | integer | yes |  |
| `bridge_timing.past_deadline` | integer | yes |  |
| `bridge_timing.spun` | integer | yes |  |
| `bridge_timing.wait_max_us` | number | yes |  |
| `bridge_timing.wait_mean_us` | number | yes |  |
| `bridge_timing.wake_max_us` | number | yes |  |
| `bridge_timing.wake_mean_us` | number | yes |  |
| `bridge_timing.work_max_us` | number | yes |  |
| `bridge_timing.return_max_us` | number | yes |  |
| `bridge_timing.wakes_over_200us` | integer | yes |  |
| `bridge_timing.wakes_over_1ms` | integer | yes |  |
| `bridge_timing.bridge_cpus` | array of integer | yes |  |
| `bridge_timing.migrations` | integer | yes |  |
| `bridge_timing.class_mismatches` | integer | yes |  |
| `bridge_timing.longest_cycle_us` | number | yes |  |
| `bridge_timing.overruns_late_wait` | integer | yes |  |
| `bridge_timing.overruns_slow_bridge` | integer | yes |  |
| `bridge_timing.overruns_not_waiting` | integer | yes |  |
| `deadline` | object | yes |  |
| `deadline.quanta` | integer | yes | callbacks with frames since start (backend chunks) |
| `deadline.over_budget` | integer | yes | quanta that took longer than their frames at the device rate |
| `deadline.p99_load` | number | yes | elapsed over budget at the 99th percentile, rounded up to 0.01; 2 means twice the budget or more |
| `deadline.max_us` | number | yes | the longest quantum |
| `deadline.oversize` | integer | yes | callbacks longer than the plan's block, played silent |
| `deadline.nonfinite_samples` | integer | yes | NaN or infinite output samples played as 0 |
| `midi_dropped` | integer | yes |  |
| `midi_inputs` | value | yes |  |
| `midi_outputs` | value | yes |  |
| `midi_lead_frames` | integer | yes |  |
| `midi_out_dropped` | integer | yes |  |
| `midi_output_warnings` | array of object | yes |  |
| `midi_output_warnings[].device` | string | yes |  |
| `midi_output_warnings[].os_error` | integer | yes |  |
| `midi_output_warnings[].message` | string | yes |  |
| `midi_output_warnings[].hint` | string | yes |  |
| `midi_output_latency` | array of integer | yes |  |
| `midi_warnings` | array of object | yes |  |
| `midi_warnings[].device` | string | yes |  |
| `midi_warnings[].os_error` | integer | yes |  |
| `midi_warnings[].message` | string | yes |  |
| `midi_warnings[].hint` | string | yes |  |
| `midi_devices_changed` | boolean | yes |  |
| `midi_devices_message` | string | yes |  |
| `cycles` | integer | yes |  |
| `process_errors` | integer | yes |  |
| `restart_needed` | boolean | yes |  |
| `anticipative` | boolean | yes |  |
| `anticipation_misses` | integer | yes |  |
| `disk_misses` | integer | yes | Callback cycles without sound because the disk had not brought the audio in time |
| `live_helpers` | integer | yes |  |
| `scheduling` | object | yes |  |
| `scheduling.callback` | object | yes |  |
| `scheduling.callback.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.callback.priority` | integer | yes | Range: 0.0..99.0. |
| `scheduling.live` | object | yes |  |
| `scheduling.live.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.live.priority` | integer | yes | Range: 0.0..99.0. |
| `scheduling.renderer` | object | yes |  |
| `scheduling.renderer.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.renderer.priority` | integer | yes | Range: 0.0..99.0. |
| `scheduling.background` | object | yes |  |
| `scheduling.background.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.background.priority` | integer | yes | Range: 0.0..99.0. |
| `cpu_placement` | object | yes |  |
| `cpu_placement.method` | string | yes | One of: system, hybrid, ideal, workgroup. |
| `cpu_placement.preferred_live_helpers` | integer | yes | helpers given preference, excluding the callback At least 0.0. |
| `workgroup` | object | yes |  |
| `workgroup.state` | string | yes |  |
| `workgroup.joined` | integer | yes |  |
| `workgroup.failed` | integer | yes |  |
| `workgroup.os_error` | integer | yes |  |
| `workgroup.message` | string | yes |  |
| `workgroup.hint` | string | yes |  |
| `warnings` | array of string or object | yes |  |
| `memory_lock` | object | yes |  |
| `memory_lock.requested` | boolean | yes |  |
| `memory_lock.active` | boolean | yes |  |
| `memory_lock.error` | object |  |  |
| `memory_lock.error.code` | string | yes |  |
| `memory_lock.error.message` | string | yes |  |
| `memory_lock.error.path` | string | yes |  |
| `memory_lock.error.hint` | string | yes |  |
| `memory_lock.error.errno` | integer | yes |  |
| `cpu_idle_latency` | object | yes |  |
| `cpu_idle_latency.requested` | boolean | yes |  |
| `cpu_idle_latency.active` | boolean | yes |  |
| `cpu_idle_latency.automatic` | boolean | yes |  |
| `cpu_idle_latency.error` | object |  |  |
| `cpu_idle_latency.error.code` | string | yes |  |
| `cpu_idle_latency.error.message` | string | yes |  |
| `cpu_idle_latency.error.path` | string | yes |  |
| `cpu_idle_latency.error.hint` | string | yes |  |
| `cpu_idle_latency.error.errno` | integer | yes |  |
| `thp_opt_out` | object | yes |  |
| `thp_opt_out.active` | boolean | yes |  |
| `thp_opt_out.advised_only` | boolean | yes |  |
| `thp_opt_out.inherited` | boolean | yes |  |
| `thp_opt_out.error` | object |  |  |
| `thp_opt_out.error.code` | string | yes |  |
| `thp_opt_out.error.message` | string | yes |  |
| `thp_opt_out.error.path` | string | yes |  |
| `thp_opt_out.error.hint` | string | yes |  |
| `thp_opt_out.error.errno` | integer | yes |  |
| `audio_page_faults` | object | yes |  |
| `audio_page_faults.scope` | string | yes | Matches `^(audio_threads\|process\|none)$`. |
| `audio_page_faults.minor` | integer | yes |  |
| `audio_page_faults.major` | integer |  |  |
| `audio_page_faults.threads` | integer | yes |  |
| `audio_page_faults.saturated` | boolean | yes |  |
| `meter_drops` | object | yes |  |
| `meter_drops.renderer` | integer | yes |  |
| `meter_drops.callback` | integer | yes |  |
| `failed_fx` | array of string | yes |  |
| `disabled_fx` | array of string | yes | fx whose plug-in this run has disabled (plugin.override): the strip passes audio through |
| `bridge_threads_refused` | array of string | yes |  |
| `dropped` | integer | yes |  |
| `voice_dropped` | integer | yes |  |
| `modulation_deferred` | integer | yes | Modulation events that waited past their grid point for room in a block |
| `failed_errors` | value | yes |  |
| `sync` | object | yes |  |
| `sync.source` | string | yes |  |
| `sync.input` | string | yes |  |
| `sync.present` | boolean | yes |  |
| `sync.running` | boolean | yes |  |
| `sync.locked` | boolean | yes |  |
| `sync.state` | string | yes |  |
| `sync.bpm` | number | yes |  |
| `sync.timecode` | string | yes |  |
| `sync.rate` | string | yes |  |
| `sync.chase_rate` | number | yes |  |
| `sync.error_ms` | number | yes |  |
| `sync.locate_ms` | number | yes |  |
| `sync.ltc_output` | boolean | yes |  |
| `sync.warnings` | array of string | yes |  |

## `engine.status@1`

Back to [`engine.status@1`](engine.md#enginestatus1).

**`engine_status`** (object)

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `running` | boolean | yes |  |
| `preparing_audio` | boolean | yes |  |
| `prepared_version` | integer | yes |  |
| `preparation_version` | integer | yes |  |
| `preparation_error` | string | yes |  |
| `backend` | string | yes |  |
| `sample_rate` | number | yes |  |
| `block` | integer | yes |  |
| `period` | integer | yes |  |
| `plan_latency` | integer | yes |  |
| `device_latency` | integer | yes |  |
| `xruns` | integer | yes |  |
| `bridge_late` | integer | yes |  |
| `bridge_timing` | object | yes |  |
| `bridge_timing.calls` | integer | yes |  |
| `bridge_timing.late` | integer | yes |  |
| `bridge_timing.settles` | integer | yes |  |
| `bridge_timing.past_deadline` | integer | yes |  |
| `bridge_timing.spun` | integer | yes |  |
| `bridge_timing.wait_max_us` | number | yes |  |
| `bridge_timing.wait_mean_us` | number | yes |  |
| `bridge_timing.wake_max_us` | number | yes |  |
| `bridge_timing.wake_mean_us` | number | yes |  |
| `bridge_timing.work_max_us` | number | yes |  |
| `bridge_timing.return_max_us` | number | yes |  |
| `bridge_timing.wakes_over_200us` | integer | yes |  |
| `bridge_timing.wakes_over_1ms` | integer | yes |  |
| `bridge_timing.bridge_cpus` | array of integer | yes |  |
| `bridge_timing.migrations` | integer | yes |  |
| `bridge_timing.class_mismatches` | integer | yes |  |
| `bridge_timing.longest_cycle_us` | number | yes |  |
| `bridge_timing.overruns_late_wait` | integer | yes |  |
| `bridge_timing.overruns_slow_bridge` | integer | yes |  |
| `bridge_timing.overruns_not_waiting` | integer | yes |  |
| `deadline` | object | yes |  |
| `deadline.quanta` | integer | yes | callbacks with frames since start (backend chunks) |
| `deadline.over_budget` | integer | yes | quanta that took longer than their frames at the device rate |
| `deadline.p99_load` | number | yes | elapsed over budget at the 99th percentile, rounded up to 0.01; 2 means twice the budget or more |
| `deadline.max_us` | number | yes | the longest quantum |
| `deadline.oversize` | integer | yes | callbacks longer than the plan's block, played silent |
| `deadline.nonfinite_samples` | integer | yes | NaN or infinite output samples played as 0 |
| `midi_dropped` | integer | yes |  |
| `midi_inputs` | value | yes |  |
| `midi_outputs` | value | yes |  |
| `midi_lead_frames` | integer | yes |  |
| `midi_out_dropped` | integer | yes |  |
| `midi_output_warnings` | array of object | yes |  |
| `midi_output_warnings[].device` | string | yes |  |
| `midi_output_warnings[].os_error` | integer | yes |  |
| `midi_output_warnings[].message` | string | yes |  |
| `midi_output_warnings[].hint` | string | yes |  |
| `midi_output_latency` | array of integer | yes |  |
| `midi_warnings` | array of object | yes |  |
| `midi_warnings[].device` | string | yes |  |
| `midi_warnings[].os_error` | integer | yes |  |
| `midi_warnings[].message` | string | yes |  |
| `midi_warnings[].hint` | string | yes |  |
| `midi_devices_changed` | boolean | yes |  |
| `midi_devices_message` | string | yes |  |
| `cycles` | integer | yes |  |
| `process_errors` | integer | yes |  |
| `restart_needed` | boolean | yes |  |
| `anticipative` | boolean | yes |  |
| `anticipation_misses` | integer | yes |  |
| `disk_misses` | integer | yes | Callback cycles without sound because the disk had not brought the audio in time |
| `live_helpers` | integer | yes |  |
| `scheduling` | object | yes |  |
| `scheduling.callback` | object | yes |  |
| `scheduling.callback.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.callback.priority` | integer | yes | Range: 0.0..99.0. |
| `scheduling.live` | object | yes |  |
| `scheduling.live.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.live.priority` | integer | yes | Range: 0.0..99.0. |
| `scheduling.renderer` | object | yes |  |
| `scheduling.renderer.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.renderer.priority` | integer | yes | Range: 0.0..99.0. |
| `scheduling.background` | object | yes |  |
| `scheduling.background.policy` | string | yes | One of: none, normal, fifo, rr, high. |
| `scheduling.background.priority` | integer | yes | Range: 0.0..99.0. |
| `cpu_placement` | object | yes |  |
| `cpu_placement.method` | string | yes | One of: system, hybrid, ideal, workgroup. |
| `cpu_placement.preferred_live_helpers` | integer | yes | helpers given preference, excluding the callback At least 0.0. |
| `workgroup` | object | yes |  |
| `workgroup.state` | string | yes |  |
| `workgroup.joined` | integer | yes |  |
| `workgroup.failed` | integer | yes |  |
| `workgroup.os_error` | integer | yes |  |
| `workgroup.message` | string | yes |  |
| `workgroup.hint` | string | yes |  |
| `warnings` | array of string or object | yes |  |
| `memory_lock` | object | yes |  |
| `memory_lock.requested` | boolean | yes |  |
| `memory_lock.active` | boolean | yes |  |
| `memory_lock.error` | object |  |  |
| `memory_lock.error.code` | string | yes |  |
| `memory_lock.error.message` | string | yes |  |
| `memory_lock.error.path` | string | yes |  |
| `memory_lock.error.hint` | string | yes |  |
| `memory_lock.error.errno` | integer | yes |  |
| `cpu_idle_latency` | object | yes |  |
| `cpu_idle_latency.requested` | boolean | yes |  |
| `cpu_idle_latency.active` | boolean | yes |  |
| `cpu_idle_latency.automatic` | boolean | yes |  |
| `cpu_idle_latency.error` | object |  |  |
| `cpu_idle_latency.error.code` | string | yes |  |
| `cpu_idle_latency.error.message` | string | yes |  |
| `cpu_idle_latency.error.path` | string | yes |  |
| `cpu_idle_latency.error.hint` | string | yes |  |
| `cpu_idle_latency.error.errno` | integer | yes |  |
| `thp_opt_out` | object | yes |  |
| `thp_opt_out.active` | boolean | yes |  |
| `thp_opt_out.advised_only` | boolean | yes |  |
| `thp_opt_out.inherited` | boolean | yes |  |
| `thp_opt_out.error` | object |  |  |
| `thp_opt_out.error.code` | string | yes |  |
| `thp_opt_out.error.message` | string | yes |  |
| `thp_opt_out.error.path` | string | yes |  |
| `thp_opt_out.error.hint` | string | yes |  |
| `thp_opt_out.error.errno` | integer | yes |  |
| `audio_page_faults` | object | yes |  |
| `audio_page_faults.scope` | string | yes | Matches `^(audio_threads\|process\|none)$`. |
| `audio_page_faults.minor` | integer | yes |  |
| `audio_page_faults.major` | integer |  |  |
| `audio_page_faults.threads` | integer | yes |  |
| `audio_page_faults.saturated` | boolean | yes |  |
| `meter_drops` | object | yes |  |
| `meter_drops.renderer` | integer | yes |  |
| `meter_drops.callback` | integer | yes |  |
| `failed_fx` | array of string | yes |  |
| `disabled_fx` | array of string | yes | fx whose plug-in this run has disabled (plugin.override): the strip passes audio through |
| `bridge_threads_refused` | array of string | yes |  |
| `dropped` | integer | yes |  |
| `voice_dropped` | integer | yes |  |
| `modulation_deferred` | integer | yes | Modulation events that waited past their grid point for room in a block |
| `failed_errors` | value | yes |  |
| `sync` | object | yes |  |
| `sync.source` | string | yes |  |
| `sync.input` | string | yes |  |
| `sync.present` | boolean | yes |  |
| `sync.running` | boolean | yes |  |
| `sync.locked` | boolean | yes |  |
| `sync.state` | string | yes |  |
| `sync.bpm` | number | yes |  |
| `sync.timecode` | string | yes |  |
| `sync.rate` | string | yes |  |
| `sync.chase_rate` | number | yes |  |
| `sync.error_ms` | number | yes |  |
| `sync.locate_ms` | number | yes |  |
| `sync.ltc_output` | boolean | yes |  |
| `sync.warnings` | array of string | yes |  |

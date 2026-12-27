# `engine` commands

The audio engine: devices, inputs, start, stop and status.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `engine.devices@1`

List audio devices: names, host APIs, rates, channel counts.

Enumerates PortAudio devices on macOS/Windows without opening a stream. backend defaults to portaudio; dummy returns an empty list without initializing hardware. Use exact host_api and name values with engine.start. Linux uses JACK ports and returns backend.unsupported; engine.inputs lists running JACK inputs.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `backend` | string |  |  |  | One of: jack, dummy, portaudio. |

### Result

```json
{
  "type": "object",
  "title": "engine_devices_result",
  "properties": {
    "devices": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "audio_device",
        "properties": {
          "host_api": {
            "type": "string"
          },
          "name": {
            "type": "string"
          },
          "inputs": {
            "type": "integer"
          },
          "outputs": {
            "type": "integer"
          },
          "default_rate": {
            "type": "number"
          },
          "default_input": {
            "type": "boolean"
          },
          "default_output": {
            "type": "boolean"
          }
        },
        "required": [
          "host_api",
          "name",
          "inputs",
          "outputs",
          "default_rate",
          "default_input",
          "default_output"
        ],
        "additionalProperties": false
      }
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["devices"],
  "additionalProperties": false
}

```

### Errors

- `backend.unsupported`: native device enumeration is unavailable Hint: use engine.inputs with JACK

### Examples

**Without hardware** (`empty`)

```json
{
  "backend": "dummy"
}

```

Result:

```json
{
  "devices": []
}

```

## `engine.inputs@1`

The device's audio inputs, MIDI devices and master outputs.

audio: one entry per input channel (channel, the 1-based number track.set record_input takes, and the device port it is connected to). midi: the MIDI devices (names track.set record_midi matches; JACK ports or native CoreMIDI/WinMM inputs, fixed until restart). midi_outputs: destination names for the hardware output API (routing and clock generation are separate). outputs: one entry per output channel (channel, the number track.set hw_output takes for a master, and the port it is connected to). While the engine is stopped: running false and empty lists (engine.start opens the device).

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{}

```

### Examples

**Stopped** (`empty`)

```json
{}

```

Result:

```json
{
  "running": false,
  "audio": [],
  "midi": [],
  "outputs": [],
  "midi_outputs": []
}

```

## `engine.start@1`

Start playback through JACK, native PortAudio, or a device-free dummy.

Use backend jack (Linux default), portaudio (native macOS/Windows) or dummy (paced, no device, default elsewhere). For portaudio use exact host_api, input_device and output_device names from engine.devices. inputs defaults to 0 (JACK opens up to 64). outputs defaults to JACK's physical playback port count (2-64), otherwise 2. Route masters with track.set hw_output. PortAudio opens up to 16 MIDI ports each way (engine.inputs). block requests 256 frames by default. Check period for the actual size. rate defaults to the project rate. CoreAudio tries to switch rates and WASAPI converts. On PipeWire JACK, a rate request suggests node.rate when idle and allowed. force_graph=true forces block and any supplied rate while running. Playback follows the device rate with media resampling. Renders use the project rate. anticipative=true (default) renders ahead on workers, delaying edits up to 200 ms. Set false for all processing in the callback. The app's Audio processing threads setting limits both pools (default Automatic). Live helpers add no latency. hybrid_scheduling=false leaves placement to the OS for this start. Otherwise the app preference applies (default Automatic). cpu_placement reports the active policy. memory_lock reports host memory locking (default off). On Linux, cpu_idle_latency reports a 20 microsecond idle limit requested while enabled or a bridged plug-in plays live. Stopping releases it. thp_opt_out excludes Linux transparent huge pages while running (advised_only allows explicit requests). Protection failures allow startup. See engine.status for diagnostics. midi_warnings and midi_output_warnings list skipped ports with OS errors and hints. midi_output_latency gives signed audio minus MIDI frames per output.

Kind: `action`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `backend` | string |  |  |  | One of: jack, dummy, portaudio. |
| `host_api` | string |  |  |  |  |
| `input_device` | string |  |  |  |  |
| `output_device` | string |  |  |  |  |
| `rate` | number |  | 1.0..768000.0 |  |  |
| `inputs` | integer |  | 0.0..64.0 |  |  |
| `outputs` | integer |  | 2.0..64.0 |  |  |
| `block` | integer |  | 16.0..4096.0 |  |  |
| `anticipative` | boolean |  |  |  |  |
| `force_graph` | boolean |  |  |  |  |
| `hybrid_scheduling` | boolean |  |  |  |  |

### Result

The result schema is 16 KB, so this lists its top-level fields. Every nested field: [`engine.start@1` in `engine.results.md`](engine.results.md#enginestart1). The exact JSON Schema: `registry.describe {command: "engine.start@1"}` or `registry --markdown`.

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
| `deadline` | object | yes |  |
| `midi_dropped` | integer | yes |  |
| `midi_inputs` | value | yes |  |
| `midi_outputs` | value | yes |  |
| `midi_lead_frames` | integer | yes |  |
| `midi_out_dropped` | integer | yes |  |
| `midi_output_warnings` | array of object | yes |  |
| `midi_output_latency` | array of integer | yes |  |
| `midi_warnings` | array of object | yes |  |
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
| `cpu_placement` | object | yes |  |
| `workgroup` | object | yes |  |
| `warnings` | array of string or object | yes |  |
| `memory_lock` | object | yes |  |
| `cpu_idle_latency` | object | yes |  |
| `thp_opt_out` | object | yes |  |
| `audio_page_faults` | object | yes |  |
| `meter_drops` | object | yes |  |
| `failed_fx` | array of string | yes |  |
| `disabled_fx` | array of string | yes | fx whose plug-in this run has disabled (plugin.override): the strip passes audio through |
| `bridge_threads_refused` | array of string | yes |  |
| `dropped` | integer | yes |  |
| `voice_dropped` | integer | yes |  |
| `modulation_deferred` | integer | yes | Modulation events that waited past their grid point for room in a block |
| `failed_errors` | value | yes |  |
| `sync` | object | yes |  |

### Errors

- `engine.running`: the engine is already running Hint: engine.stop first
- `backend.device.not_found`: the input or output device was not found Hint: choose an exact name from engine.devices
- `backend.device.ambiguous`: two devices share the name Hint: rename one in its driver, or choose another host API
- `backend.device.no_inputs`: the input device is listed without inputs Hint: set inputs to zero for playback only
- `backend.device.channels`: the device has too few channels Hint: reduce inputs or outputs to the counts engine.devices shows
- `backend.device.invalid`: the device is gone or held in exclusive mode Hint: list engine.devices again, or free the device
- `backend.host_api.not_found`: the host API was not found Hint: choose an exact host_api from engine.devices
- `backend.busy`: another stream or process holds the device Hint: stop it, then start again
- `backend.driver`: the ASIO driver or the JACK server did not start Hint: close other apps using the driver, or start PipeWire with pipewire-jack
- `backend.rate`: the device does not support the rate (ASIO: or is absent) Hint: name a rate engine.devices lists as the device's default_rate
- `backend.config`: device format is invalid Hint: check rate and channel capacities
- `backend.unavailable`: JACK is not installed Hint: install pipewire-jack
- `backend.open`: the device did not open for another reason Hint: check engine.devices, rate and channels
- `backend.unsupported`: backend is unavailable on this platform Hint: select dummy

### Examples

**Without a device** (`empty`)

```json
{
  "backend": "dummy",
  "block": 128
}

```

Result:

```json
{
  "running": true,
  "backend": "dummy",
  "sample_rate": 48000.0,
  "block": 128,
  "period": 128,
  "plan_latency": 0,
  "device_latency": 0,
  "xruns": 0,
  "bridge_late": 0,
  "bridge_timing": {
    "calls": 0,
    "late": 0,
    "settles": 0,
    "past_deadline": 0,
    "spun": 0,
    "wait_max_us": 0,
    "wait_mean_us": 0,
    "wake_max_us": 0,
    "wake_mean_us": 0,
    "work_max_us": 0,
    "return_max_us": 0,
    "wakes_over_200us": 0,
    "wakes_over_1ms": 0,
    "bridge_cpus": [],
    "migrations": 0,
    "class_mismatches": 0,
    "longest_cycle_us": 0,
    "overruns_late_wait": 0,
    "overruns_slow_bridge": 0,
    "overruns_not_waiting": 0
  },
  "deadline": "<any>",
  "midi_dropped": 0,
  "midi_warnings": [],
  "midi_out_dropped": 0,
  "midi_output_warnings": [],
  "midi_output_latency": [],
  "midi_inputs": [],
  "midi_outputs": [],
  "midi_lead_frames": 0,
  "midi_devices_changed": false,
  "midi_devices_message": "",
  "preparing_audio": false,
  "preparation_error": "",
  "prepared_version": "<any>",
  "preparation_version": 0,
  "cycles": "<any>",
  "process_errors": 0,
  "restart_needed": false,
  "anticipative": true,
  "anticipation_misses": 0,
  "disk_misses": 0,
  "live_helpers": "<any>",
  "scheduling": {
    "callback": {
      "policy": "normal",
      "priority": 0
    },
    "live": "<any>",
    "renderer": {
      "policy": "normal",
      "priority": 0
    },
    "background": "<any>"
  },
  "cpu_placement": {
    "method": "system",
    "preferred_live_helpers": 0
  },
  "workgroup": {
    "state": "none",
    "joined": 0,
    "failed": 0,
    "os_error": 0,
    "message": "",
    "hint": ""
  },
  "warnings": [],
  "memory_lock": {
    "requested": false,
    "active": false
  },
  "cpu_idle_latency": {
    "requested": false,
    "active": false,
    "automatic": false
  },
  "thp_opt_out": "<any>",
  "audio_page_faults": "<any>",
  "meter_drops": {
    "renderer": 0,
    "callback": 0
  },
  "failed_fx": [],
  "disabled_fx": [],
  "bridge_threads_refused": [],
  "dropped": 0,
  "voice_dropped": 0,
  "modulation_deferred": 0,
  "failed_errors": [],
  "sync": "<any>"
}

```

## `engine.status@1`

Engine state: backend, rate, block, device period, latency, xruns.

During preparing_audio the previous plan stays audible; just after a start, playback waits for the audio. prepared_version names the last compiled version, preparation_version the pending target (0 when idle), preparation_error any failure. plan_latency includes plug-in delay and midi_lead_frames. device_latency counts frames to the device. On restart_needed (rate change or device loss), use engine.stop then engine.start. midi_inputs and midi_outputs mirror midi.inputs.get and midi.outputs.get, including timing, loss and sent sync types. midi_devices_changed is advisory. Audio continues with fixed port names until restart (see midi_devices_message). midi_dropped counts rejected or lost inputs. midi_out_dropped includes rejections, queue/device loss and events discarded at shutdown. midi_warnings and midi_output_warnings list skipped ports with device, numeric os_error, message and hint. midi_output_latency gives signed audio minus MIDI frames per output. sync matches sync.get status. Since start, deadline.quanta counts nonempty callbacks, over_budget counts overruns and max_us gives the longest callback. p99_load is the 99th percentile of elapsed time divided by budget (2 means 200% or more). oversize counts silenced blocks and nonfinite_samples counts invalid samples zeroed before output. meter_drops counts missing peak/RMS records per renderer or callback ring. Audio continues. dropped and voice_dropped count lost plug-in output and voice records. memory_lock reports host-only requested/active status and optional OS error and hint even while stopped. Linux cpu_idle_latency reports the same for the 20 microsecond idle limit. automatic means live bridging triggered it without the option, with no warning on refusal. CPU frequency policy stays unchanged. Linux thp_opt_out reports active, advised_only, inherited (preserved at stop) and any error excluding transparent huge pages. audio_page_faults reports faults since start. scope is audio_threads on Linux (callback and live helpers), process on macOS and Windows (major omitted), or none while stopped. If saturated, minor=0 and major absent mean unavailable. live_helpers is capacity. cpu_placement.method reports system, hybrid (Linux masks), ideal (Windows hints) or workgroup (macOS width). preferred_live_helpers excludes the callback. scheduling reports policy (none, normal, fifo, rr, high) and priority at start for callback, live helpers, renderer and background workers. Background RT runs below the RT callback where possible. CoreAudio workgroup reports state (none, ready, joined, partial or failed), helper joins, refusals and last OS error with hint. warnings includes scheduling fallbacks and plan warnings. failed_fx lists instances with processing errors, non-finite output or bridge failures. failed_errors gives code, message, path, hint and optional incident (crash.read may lack the report). Use fx.restart to recover. bridge_late counts callbacks missing a bridge deadline (larger of one period and 2 ms), also counted in xruns. Late or failed effects pass compensated dry audio. Instruments contribute no wet signal. bridge_threads_refused lists plug-ins whose bridge kept its previous scheduling and may fall behind. Grant real-time privileges and restart.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

The result schema is 16 KB, so this lists its top-level fields. Every nested field: [`engine.status@1` in `engine.results.md`](engine.results.md#enginestatus1). The exact JSON Schema: `registry.describe {command: "engine.status@1"}` or `registry --markdown`.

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
| `deadline` | object | yes |  |
| `midi_dropped` | integer | yes |  |
| `midi_inputs` | value | yes |  |
| `midi_outputs` | value | yes |  |
| `midi_lead_frames` | integer | yes |  |
| `midi_out_dropped` | integer | yes |  |
| `midi_output_warnings` | array of object | yes |  |
| `midi_output_latency` | array of integer | yes |  |
| `midi_warnings` | array of object | yes |  |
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
| `cpu_placement` | object | yes |  |
| `workgroup` | object | yes |  |
| `warnings` | array of string or object | yes |  |
| `memory_lock` | object | yes |  |
| `cpu_idle_latency` | object | yes |  |
| `thp_opt_out` | object | yes |  |
| `audio_page_faults` | object | yes |  |
| `meter_drops` | object | yes |  |
| `failed_fx` | array of string | yes |  |
| `disabled_fx` | array of string | yes | fx whose plug-in this run has disabled (plugin.override): the strip passes audio through |
| `bridge_threads_refused` | array of string | yes |  |
| `dropped` | integer | yes |  |
| `voice_dropped` | integer | yes |  |
| `modulation_deferred` | integer | yes | Modulation events that waited past their grid point for room in a block |
| `failed_errors` | value | yes |  |
| `sync` | object | yes |  |

### Examples

**Not running** (`empty`)

```json
{}

```

Result:

```json
{
  "running": false,
  "backend": "",
  "sample_rate": 0.0,
  "block": 0,
  "period": 0,
  "plan_latency": 0,
  "device_latency": 0,
  "xruns": 0,
  "bridge_late": 0,
  "bridge_timing": {
    "calls": 0,
    "late": 0,
    "settles": 0,
    "past_deadline": 0,
    "spun": 0,
    "wait_max_us": 0,
    "wait_mean_us": 0,
    "wake_max_us": 0,
    "wake_mean_us": 0,
    "work_max_us": 0,
    "return_max_us": 0,
    "wakes_over_200us": 0,
    "wakes_over_1ms": 0,
    "bridge_cpus": [],
    "migrations": 0,
    "class_mismatches": 0,
    "longest_cycle_us": 0,
    "overruns_late_wait": 0,
    "overruns_slow_bridge": 0,
    "overruns_not_waiting": 0
  },
  "deadline": {
    "quanta": 0,
    "over_budget": 0,
    "p99_load": 0,
    "max_us": 0,
    "oversize": 0,
    "nonfinite_samples": 0
  },
  "midi_dropped": 0,
  "midi_warnings": [],
  "midi_out_dropped": 0,
  "midi_output_warnings": [],
  "midi_output_latency": [],
  "midi_inputs": [],
  "midi_outputs": [],
  "midi_lead_frames": 0,
  "midi_devices_changed": false,
  "midi_devices_message": "",
  "preparing_audio": false,
  "preparation_error": "",
  "prepared_version": 0,
  "preparation_version": 0,
  "cycles": 0,
  "process_errors": 0,
  "restart_needed": false,
  "anticipative": false,
  "anticipation_misses": 0,
  "disk_misses": 0,
  "live_helpers": 0,
  "scheduling": {
    "callback": {
      "policy": "none",
      "priority": 0
    },
    "live": {
      "policy": "none",
      "priority": 0
    },
    "renderer": {
      "policy": "none",
      "priority": 0
    },
    "background": {
      "policy": "none",
      "priority": 0
    }
  },
  "cpu_placement": {
    "method": "system",
    "preferred_live_helpers": 0
  },
  "workgroup": {
    "state": "none",
    "joined": 0,
    "failed": 0,
    "os_error": 0,
    "message": "",
    "hint": ""
  },
  "warnings": [],
  "memory_lock": {
    "requested": false,
    "active": false
  },
  "cpu_idle_latency": {
    "requested": false,
    "active": false,
    "automatic": false
  },
  "thp_opt_out": {
    "active": false,
    "advised_only": false,
    "inherited": false
  },
  "audio_page_faults": {
    "scope": "none",
    "minor": 0,
    "major": 0,
    "threads": 0,
    "saturated": false
  },
  "meter_drops": {
    "renderer": 0,
    "callback": 0
  },
  "failed_fx": [],
  "disabled_fx": [],
  "bridge_threads_refused": [],
  "dropped": 0,
  "voice_dropped": 0,
  "modulation_deferred": 0,
  "failed_errors": [],
  "sync": "<any>"
}

```

## `engine.stop@1`

Stop real-time playback and release the audio device.

A clip launcher capture is kept, not lost: one running ends here, at what was heard. warnings names a capture launch.commit has not written; it stays committable after the engine starts again (launch.state's capture_kept).

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{
  "type": "object",
  "title": "engine_stop_done",
  "properties": {
    "warnings": {
      "type": "array",
      "items": {
        "anyOf": [
          {
            "type": "string"
          },
          {
            "type": "object"
          }
        ]
      }
    }
  },
  "additionalProperties": false
}

```

### Examples

**Stop** (`engine_running`)

```json
{}

```

Result:

```json
{}

```

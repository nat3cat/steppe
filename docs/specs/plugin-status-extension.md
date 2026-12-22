# CLAP extension: plug-in status

`com.suppleaudio.plugin-status/1`, `plugins/suite/semantic/include/supple/clap/plugin_status.h`. A plug-in says what is wrong
with it right now, for example that its script was stopped. Any plug-in can implement it.

```json
{
  "schema": "supple.plugin-status/1.0",
  "problems": [{
    "code": "script.runtime.budget",
    "message": "The script exceeded its loop budget and was stopped.",
    "scope": "audio",
    "line": 14,
    "hint": "Fix the loop and save the script again, or restart the plugin.",
    "silent": true
  }]
}
```

- Every problem has a code, a message, a scope (`audio`, `editor`, `reload` or the plug-in's own) and a hint. `line` counts from
  1. `silent` means that the plug-in makes no sound **because of this**.
- The list is empty when all is well. It is the present state, not a history, and asking changes nothing.
- `get_status` is called on the main thread. What the audio thread reports must get there without locks or allocation.
- The struct grows only at its end; anything else gets `/2`.

**In the host**, `host::Instance::pluginStatus()` works in process and over the bridge. `fx.describe` and `plugin.describe` show the
problems. `status_available: false` means that nobody knows, not that all is well. If asking fails, that is reported as a
problem with the scope `host`.

**DSP scripts** report:

| Code | When | Until |
|---|---|---|
| `script.runtime.budget` | a hook ran too long and was stopped | reset, or new code |
| `script.runtime.index` | an index was out of range; a spare element was used | reset, or new code |
| `script.runtime.memory` | `prepare()` asked for more than 1 GiB; the script stays silent | new code, or activation |
| `script.editor.budget`, `script.editor.index` | the same in its editor; audio goes on | the editor is rebuilt |
| `script.reload.failed` | a saved change did not compile; the old version plays on | a version that does |

New code fades in over the old. What the old code does wrong while fading out is not reported.

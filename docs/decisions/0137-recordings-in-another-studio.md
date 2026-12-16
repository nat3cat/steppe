# ADR-0137. A player keeps the same recording in every studio

**Status** Accepted for development on 2026-12-16. Amends the installation
and path rules in [ADR-0136](0136-collect-instruments.md).

## What broke

The singer's sampler was on a frozen track. The receiving musician could
play the printed audio. To change the part, they needed to unfreeze it.
Unfreezing needed a working instrument. Installing the instrument wanted
to edit a frozen patch, which the engine quite rightly refused.

In a second song, the two musicians had changed different things on
different branches. Installing the band wrote a new recording path to
both branches. A merge now saw competing changes to the same patch.
The paths also entered history and the hashes that protect a revision.

## Decision

The project owns a reference to the recording. The studio supplies the
file. Use the score editor's existing `sample:<script>:<recording>`
selector in the generated player's `properties.material`. Both digests
must match. A generated instrument ID names a specific script, and each
recording is verified against its full SHA-256. A second performance
using the same voice can still choose another recording.

Recognize the exact suffix of an older installed recording path too.
Keep its original spelling through capture, preview, freeze, save,
reopen and history replay. No migration changes the hash of an earlier
musical edit. Ordinary file properties continue to represent paths.

Translate at the engine's semantic patch boundary. The in-process and
bridged plug-ins receive the same absolute filename. A scratch instance
validating an edit uses the same check. Capturing a patch restores the
stored binding if the player returned the corresponding file. Never
open an arbitrary path found in another studio's project to resolve a
binding. Verify the local file before the player sees the path, outside
the audio callback. Cache a successful check only while its file
identity and change stamp still match.

This keeps the shared plug-in framework independent of the DAW's
library layout. It also lets an existing player keep its generated DSP
and plug-in ID. Changing the generator to teach it the folder layout
would have made the first collected voices fail their identity checks.

## Consequences

Bring and Collect inspect all branch heads. Bringing files to a studio
does not dirty the project or add an undo step. Opening a project never
installs anything. A successful install refreshes a running plan even
when a script was already present and just its recording was missing.
The earlier internal relink edit remains available to replay old history.

A musician who selects an ordinary WAV outside the installed library
still has a local dependency. The transfer check identifies the
unsupported player. It also lists dependencies outside generated
instruments, counts recordings already in the selection, and tells the
sender to inspect the rest of the media folder. A successful instrument
check alone cannot establish that a complete mix will play elsewhere.

See [engine](../specs/engine.md) and
[transfer rules](../specs/music-code.md#taking-a-project-to-another-studio).

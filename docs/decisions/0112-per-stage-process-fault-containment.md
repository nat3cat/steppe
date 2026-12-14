# ADR-0112: Contain processing failures at the plug-in stage

**Accepted 2026-12-14.** Amends [ADR-0013](0013-plugin-isolation.md) §6,
[ADR-0081](0081-live-bridged-plugins.md) §4,
[ADR-0088](0088-lost-bridged-output-ends-held-notes.md) and
[ADR-0090](0090-offline-renders-and-bridged-plugins.md). See the
[engine contract](../specs/engine.md) §3 and §5.

## Context

A processing error could silence the entire mix. A non-finite output could
reach the next delay line and keep sounding broken after the bad block.
A missed bridge deadline also sounded like a drop even when the processor
recovered immediately. These outcomes need different recovery policies.

## Decision

The host reports what happened to each call. The engine decides how to
continue.

| Host result | Live engine response |
|---|---|
| `Ok` | Check all main and auxiliary output before downsampling or mixing. |
| `Skipped` | Keep the delayed input. Invalid frame counts and lifecycle refusals do not establish a processor fault. |
| `Late` | Keep the delayed input, retain the bridge's input event carry and lost-output handling, and ramp the wet signal back when output returns. |
| `Fault` | Quarantine the instance and keep the delayed input. |

Zero non-finite inputs before they reach processors or delays. Treat
conversion and mixing overflow as engine-side signal damage. Keep finite
values at their original level. Quarantine a processor that produces
non-finite output from clean input, including on an unused pin.

The fault belongs to the instance. On its first fault, release held output
notes, reset affected controllers, discard invalid events and wake main.
An effect passes latency-compensated dry audio. A failed instrument adds
no sound and failed auxiliary outputs contribute nothing. Other tracks and
other instances sharing the same bridge keep playing.

## Consequences

After the block's tasks finish, the owning executor stops and releases the
faulted instance. Main deactivates it and reports `fx.failed` with
`engine.plugin_process` or `engine.plugin_nonfinite`. A processing fault has
no crash incident ID. No graph replacement is needed for teardown. Ordinary
edits preserve the failure. Use `fx.restart`, replace the plugin or change
its isolation to create a new instance.

An offline render that encounters a new processing error, skipped call or
non-finite plug-in output fails with `engine.process_error`. A bridge lost
during the render still gives `engine.fx_failed`. An already quarantined
stage retains its warned, compensated bypass. Offline processing never
quarantines an instance on the live engine's behalf.

## Alternatives considered

Killing a shared bridge would take healthy processors down with the faulty
one. Retrying errors on every block risks repeated failures and restarting
on an unrelated edit can unexpectedly bring the fault back. Treating a late
block as a fault would permanently disable a healthy processor after a
single scheduling delay.

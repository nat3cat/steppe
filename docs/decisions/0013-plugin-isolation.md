# ADR-0013: Plug-ins can run in a process of their own

## Decision

- Each plug-in runs in the app, in one bridge process shared with others, or in one of its own. The app
  preference chooses the default ([ADR-0081](0081-waiting-for-bridged-plugins.md)). The engine does not know the
  difference: `host::Instance` has a local and a remote form.
- **Audio goes through shared memory**, one region for each instance, woken by the platform's cheapest
  cross-process wait. Control messages go through a socket or pipe with a deadline. The output is identical
  to running in the app.
- **A dead or stuck bridge fails its plug-ins, not the session.** The rest keeps playing. `fx.restart`
  makes the plug-in again from the project's state, which is the truth.
- **A bad block is contained at the plug-in.** An error or a non-finite sample takes that instance out: an
  effect passes its input on, delayed by its latency; an instrument is silent; held notes are released. It
  stays out until someone restarts it. A late block is not an error: the plug-in comes back with a short
  ramp. An offline render fails instead of writing different audio.
- **Plug-ins are discovered in a supervised child process** with a time and size limit, whatever the
  isolation. Results and failures are cached by the files' sizes and times.
- **The bridge tells the app when something changed**; the app does not poll it. The child process belongs
  to the app through a process group or job, so nothing is left running.

## Why

One crashing plug-in must not take the song with it. Isolation costs two context switches a block, so it is
a choice. It is protection against crashes, not a sandbox against hostile code.

## Alternatives

- **A block of latency for every bridged plug-in** instead of waiting: no gain while it is rendered ahead.
- **One memory region for a whole bridge:** one plug-in's overrun damages another's audio.
- **Killing the shared bridge on a fault, or retrying every block:** punishes healthy plug-ins, or repeats
  the fault.

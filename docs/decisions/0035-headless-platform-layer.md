# ADR-0035: One small layer for what differs between systems

## Decision

- `libs/core-base` has one type for each thing that differs: waiting on an address, an event handle, waking
  the main thread, folders, files, denormals and thread priorities. The code above it has no `#ifdef` for
  these.
- **Audio threads wake others with one non-blocking call** (`rt::wake`), the only system call they make on
  their own. A relay thread turns it into an event for the main thread.
- **The main thread waits for events and deadlines.** Whoever makes work announces it after publishing it.
  There is no service timer; an idle app sleeps.
- **Windows processes use UTF-8** through their manifest, so paths are the same text everywhere. This needs
  Windows 10 1903.
- Memory locking and CPU latency requests exist on Linux only and say so elsewhere.

## Alternatives

- **Polling every few milliseconds:** wakes the machine for nothing and still answers late.
- **Converting every path by hand on Windows:** 145 places, and the next one is forgotten.

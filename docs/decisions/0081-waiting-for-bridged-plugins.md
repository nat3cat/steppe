# ADR-0081: How long the engine waits for a plug-in in another process

The contract is [engine](../specs/engine.md); why plug-ins run in other processes is
[ADR-0013](0013-plugin-isolation.md).

## Decision

- **The device callback may wait for a bridged plug-in, until a deadline.** That is one period or 2 ms after
  the cycle began, whichever is longer, for all such plug-ins together. This is the only wait allowed there.
- So bridged plug-ins work on monitored inputs, add no latency and sound the same as in process.
- **Late** means that block passes the dry signal, delay-compensated, and the plug-in's notes end and its
  controllers reset. The events it missed reach it with the next block, so a note off or a pedal is never
  lost. After 50 ms of late blocks the plug-in is stopped.
- **Starting is judged differently.** A plug-in that is slow to start is passed through until it answers, up
  to 7 s.
- **Offline renders wait up to a minute.** Live, one glitch is better than a stall; in an export, a wrong
  file is worse than a wait. If the plug-in still fails, the render fails and says which one. Cancelling
  ends the wait at once.
- While bridged plug-ins play live, Linux is asked to keep CPUs out of deep idle, for this process only.
- On Windows the wait ends on a high-resolution timer. The ordinary tick is 15.6 ms, and changing it would
  affect every program.

## Alternatives

- **One block of delay for each bridged plug-in:** never waits, but a monitored input cannot hide it, and
  the result differs from in process.
- **A deadline for each plug-in:** a chain could stall the cycle for several periods.
- **Failing at the first late block:** one hiccup of the scheduler would silence a healthy plug-in.
- **A warning instead of a failed render:** the file would exist with a plug-in missing.

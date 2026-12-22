# ADR-0012: Render ahead of the playhead on background threads

## Decision

- Everything that depends on nothing live is rendered up to 200 ms ahead, in large blocks, by one renderer
  thread and a pool of helpers. The device callback copies finished audio and renders only what is live
  ([ADR-0024](0024-live-multiprocessing.md)).
- **One thread at a time owns a plan and its plug-ins.** They are never touched from two.
- **A seek or pause starts a new epoch.** The callback drops audio of older epochs at once; nobody waits
  for anybody on the audio thread. A start waits until a whole render block is ready, so it never begins
  with a gap.
- **An edit is heard after the audio already rendered.** That is up to 200 ms while playing, and never a
  dropout. [ADR-0060](0060-live-edits.md) says which edits are faster.
- **The pool wakes only as many helpers as the graph can use**, and idle threads sleep. Sums have a fixed
  order, so the output is the same for any number of threads.
- **The renderer sleeps until something happens**: space in the buffer, a new plan, a transport change, a
  plug-in's request, or a deadline. A long timeout is insurance, not the pace.
- **Under a real-time callback the renderer and the pool run at a low real-time priority**, 10 on Linux.
  At normal priority a build in another window silenced the mix (measured: every callback of the run
  missed; at priority 10, none). Kernel interrupt threads, the callback and other programs' audio stay
  above it, and at least two CPUs are left free of it.
- **Each node runs with denormals flushed to zero**, whichever thread runs it, so the thread cannot change
  the result. The thread's own setting is restored afterwards.
- **No page faults we can prevent.** Audio memory is written when it is prepared. On Linux the process
  opts out of transparent huge pages while the engine runs: the kernel's compaction made callbacks wait
  100 ms and more.

## Alternatives

- **Clearing the buffer on each edit:** a dropout for every change.
- **A lock between callback and renderer:** priority inversion on the audio thread.
- **Nice levels instead of real-time priority:** no effect across the control groups that desktops use.
- **A higher real-time priority:** delays disk, graphics and network interrupts.
- **Pinning to fast cores:** measured, 2 % of difference.

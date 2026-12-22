# ADR-0083: Crash reports stay on the user's computer

The contract is [diagnostics](../specs/diagnostics.md).

## Decision

- **Every process records itself** in one private file that it keeps open while it runs. If it crashes, the
  fault handler adds where, in one bounded write. A crashed process cannot be trusted with more: it formats
  nothing, saves no project and calls no plug-in.
- **The next start makes the report.** A file that nobody holds and nobody removed is a run that ended badly,
  so a kill or a power cut is noticed too, though it cannot say why.
- **A plug-in's bridge does the same**, in a file its host gives it. The host says how the bridge ended.
- **Nothing is ever sent.** There is no uploader. The system's own crash reporting runs as the user set it.
- **A report has no private content:** no project names, paths, audio, parameters, scripts, exception texts
  or memory. It names plug-ins, modules, commands and addresses within modules.
- **It does not blame without evidence.** A plug-in is suspected only if the crash was in its code or while
  it was being called.
- After such a crash the user is asked, before the plug-in loads again, whether to load it as usual, in a
  process of its own, or not at all. Agents see the same information and are never asked.
- **A hang is not detected.** The user ends the program, and the next start says that it did not end by itself.
- Reports are few and small, and are removed oldest first. Recovery does not depend on them.

## Alternatives

- **A second process that watches the program** and reads the failed one from outside: it saw every thread's
  stack. It also cost a process for every start, a different debugger interface on each platform, and care for
  every way the two can lose each other, for a stack that is nearly always the failing thread's.
- **Minidumps:** contain the user's memory.
- **Crashpad:** a large dependency that does not solve the privacy problem.
- **Disabling the plug-in automatically:** changes the user's song because of a guess.

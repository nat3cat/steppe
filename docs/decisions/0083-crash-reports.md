# ADR-0083: Crash reports stay on the user's computer

The contract is [diagnostics](../specs/diagnostics.md).

## Decision

- **A second process watches the program** and writes the report. A crashed process cannot be trusted to
  format one, save a project or call a plug-in.
- **Losing the watcher does not stop the program**, unless it was killed without a word: that is how a
  launcher or service manager stops us, and a program left behind would keep its socket.
- **Nothing is ever sent.** There is no uploader. The system's own crash reporting runs as the user set it.
- **A report has no private content:** no project names, paths, audio, parameters, scripts, exception texts
  or memory. It names plug-ins, modules, commands and addresses within modules.
- **It does not blame without evidence.** A plug-in is suspected only if the crash was in its code or while
  it was being called.
- After such a crash the user is asked, before the plug-in loads again, whether to load it as usual, in a
  process of its own, or not at all. Agents see the same information and are never asked.
- **A hang is reported and never ended for the user.**
- Reports are few and small, and are removed oldest first. Recovery does not depend on them.

## Alternatives

- **Minidumps:** contain the user's memory.
- **Crashpad:** a large dependency that does not solve the privacy problem.
- **Disabling the plug-in automatically:** changes the user's song because of a guess.

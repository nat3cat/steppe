# core-base

`libs/core-base`, namespace `supple`, MIT. What every other part builds on and what differs between systems.
It depends on nothing of ours. Each header says how to use it; this page has what goes across them.

| Header (`supple/base/`) | For | Audio thread |
|---|---|---|
| `result.h` | `Result<T>`, `Status`, `Error` with code, message, path and hint | no |
| `rt.h` | `SUPPLE_RT`, wait and wake on an atomic, the sanctioned system calls | yes |
| `handoff.h`, `spsc.h` | giving objects and messages to the audio thread, and getting the old ones back | yes |
| `main_thread_wake.h`, `waitable.h` | waking the main thread from audio, waiting for several sources | `notify()` only |
| `thread.h` | names, priorities, usable CPUs, page-fault counts | no |
| `sleep.h`, `stop.h`, `job_threads.h` | precise sleeping; cancelling and joining workers; background jobs, a thread each | no |
| `files.h`, `paths.h` | durable files, where they go | no |
| `sha256.h`, `md5.h`, `hash.h` | identity; the MD5 a FLAC file carries; a small hash for lookups, never for identity | no |
| `units.h`, `closest.h` | units, "did you mean" | conversions only |
| `chars.h`, `ascii.h` | numbers, case and white space without the locale | what builds no string |
| `rng.h`, `fader.h` | seeded randomness; a fader's travel | yes |
| `native_window.h`, `environment.h` | a window handle that owns nothing; environment flags | no |

Failed results print themselves in tests: `REQUIRE(result)` shows code, path, message and hint, while
`REQUIRE(result.ok())` shows only `false`.

## Waking the main thread

An audio thread must not write to a descriptor. `MainThreadWake::notify()` sets a flag and wakes a parked relay
thread, which signals the native event the main loop waits on: an eventfd, a pipe or a Windows event.

- **Publish first, then notify.** Many notifications can become one.
- **Drain first, then read the queues.** In the other order, something published in between is lost.
- The relay outlives all its producers. Stop them before destroying it.
- A wake says that there may be something to do. It never means that audio has finished with an object.

`rt::wait` and `rt::wake` work within a process and for one waiter. The bridge has its own waits.

## Files that survive

`writeFileAtomic` writes a temporary file, syncs it and renames it. A reader sees the old file or the new one.
`writeFileNew` does the same and never replaces anything. `publishFile` and `moveFileNew` are those last steps for
a file something else wrote.

- The folders above a new file are synced too, up to the first that the user may not read.
- An error `file.write` means that nothing changed. **`file.sync_published` means that the new file may be there**, so
  the caller must keep everything it refers to.
- macOS syncs with `F_FULLFSYNC`. Windows can flush files but not directories without administrator rights, so a
  new name can be lost in a power cut there. We say so rather than promise it.
- On Windows a scanner or a sync client often holds a new file open. Replacing it is tried for about a second and
  then fails with an error that says who to blame.
- exFAT, FAT and many network shares can neither rename without replacing nor link. There the name is taken with an
  empty file first, so a crash at that moment leaves an empty file, but nothing is ever replaced.
- `openRegular` and `readRegularFile` never wait on a pipe or a device that someone put in a file's place.

## Where files go

`paths.h` returns these folders without creating them. Callers add the product's slug.

| | Linux | macOS | Windows |
|---|---|---|---|
| config | `XDG_CONFIG_HOME`, `~/.config` | `~/Library/Application Support` | `APPDATA` |
| data | `XDG_DATA_HOME`, `~/.local/share` | `~/Library/Application Support` | `APPDATA` |
| localData | as data | as data | `LOCALAPPDATA` |
| cache | `XDG_CACHE_HOME`, `~/.cache` | `~/Library/Caches` | `LOCALAPPDATA` |
| runtime | `XDG_RUNTIME_DIR`, `/run/user/<uid>` if private, `/tmp` | the user's temporary folder | `LOCALAPPDATA\Temp` |

An empty path means that the folder is unknown. Crash reports use localData, because data can roam between
computers. Text is UTF-8 everywhere; on Windows our programs run with that code page.

## Threads

- `High` is a raised priority without real-time rights: `THREAD_PRIORITY_HIGHEST` on Windows, user-interactive QoS on
  macOS, where only the thread itself can ask for it. FIFO and round-robin exist on Linux only.
- `allowedCpuCount()` is 0 when Linux doesn't say. The engine then starts no live helpers.
- Page faults are counted for each thread on Linux only. macOS counts for the process, in clusters, so many new pages can
  show as few faults.

`stop.h` is `std::stop_token` and `std::jthread` where they exist. Apple's library lacks them, so there is a
replacement with the same behaviour. A test program that forces the replacement must link nothing else that includes
`stop.h`.

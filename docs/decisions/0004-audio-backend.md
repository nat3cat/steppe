# ADR-0004: JACK on Linux, PortAudio elsewhere, and a dummy

## Decision

- The engine talks to one `AudioBackend` interface with one real-time callback. Device changes, errors
  and restarts are handled on control threads.
- **Linux: the JACK API**, which PipeWire provides. libjack is opened at run time, so the program starts
  without it. **macOS and Windows: PortAudio** with Core Audio, WASAPI and ASIO; no other host API is
  compiled in.
- **The dummy backend** calls the same callback from a timer. It is the default for the headless engine,
  tests and agents, so none of them opens hardware unasked. The app opens the default device, or the one
  chosen in **Edit > Audio device…**; if that is refused it tries the backend's defaults and keeps the
  choice for when the device returns. ASIO is never the default: it locks its driver.
- **We ask, never impose.** Sample rate and block size are requests for our own client
  (`PIPEWIRE_LATENCY`, `PIPEWIRE_RATE`), and we report what was granted. Forcing the PipeWire graph is
  an option the user turns on; it lasts while the engine runs, and the dialog says it affects other
  programs. Server-wide settings are never written.
- **Threads schedule themselves.** Each audio helper applies its own policy before it takes work:
  `SCHED_FIFO` or rtkit on Linux, MMCSS on Windows, a time constraint and the device's workgroup on
  macOS. A refusal is reported and never stops the engine from starting.
- Offline renders use no backend.

## Why

JACK already worked everywhere on Linux, and its clients connect to anything. PortAudio is one tested
device layer for three APIs; separate backends would repeat the lifecycle code three times. MMCSS cannot
register another thread, which settles who applies the policy.

## Alternatives

- **A native PipeWire stream** could run Steppe alone at another rate. It costs a second Linux backend
  and resampling latency; worth another look if forcing the graph proves too rude.
- **ALSA** bypasses the desktop and takes the interface away from it.
- **`pw-metadata` settings** outlive the program: system configuration.
- **Joining the workgroup from the plug-in bridge** needs a Mach port, so a second kind of IPC. Not
  before someone measures that the join helps.

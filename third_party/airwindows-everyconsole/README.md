# Airwindows console reference (Console 9, EveryConsole, Console 6, PurestConsole 3)

Upstream: <https://github.com/airwindows/airwindows>, commit
`3db867bb543dc19a334e77736873a3010e7ffa97`. MIT, © 2018 Chris Johnson.

Unmodified files from `plugins/LinuxVST/src/Console9Channel/`,
`plugins/LinuxVST/src/Console9Buss/`, `plugins/LinuxVST/src/EveryConsole/`,
`plugins/LinuxVST/src/Console6Channel/`, `plugins/LinuxVST/src/Console6Buss/`,
`plugins/LinuxVST/src/PurestConsole3Channel/` and
`plugins/LinuxVST/src/PurestConsole3Buss/`. They are built against original
minimal test stand-in headers in `libs/console9/tests/reference/` and
`libs/everyconsole/tests/reference/`; no VST2 SDK is used. The two `.cpp` files
in `mono/` are from `plugins/MacSignedAU/Console9ChannelMono/` and
`Console9BussMono/`; they are reference text only and are not compiled. All
original notices are retained.

Test-only, never linked into a shipped binary. The ports are `libs/console9`
(ADR-0019) and `libs/everyconsole` (ADR-0106).

## Upstream operator-precedence bug in the EveryConsole VST

`EveryConsole/EveryConsoleProc.cpp` lines 19 and 199 (`processReplacing` and
`processDoubleReplacing`) select the algorithm with

```cpp
int console = (int) A*11.999;
```

The cast binds before the multiplication, so this is `((int) A) * 11.999`, not
the intended `(int)(A * 11.999)` that `getParameterDisplay` uses. For the
float parameter `A` in `[0, 1]` it reaches only case 0 (original
ConsoleChannel, `A < 1`) and case 11 (ConsoleZeroBuss, `A == 1`); the display
still names all twelve. The files are kept as published. The null tests use
only those two reachable cases of `EveryConsole`, and take Console 6 from
`Console6Channel`/`Console6Buss` and BShifty from
`PurestConsole3Channel`/`PurestConsole3Buss`; the other algorithms are checked
against independent reference equations.

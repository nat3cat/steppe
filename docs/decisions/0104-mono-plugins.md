# ADR-0104: Mono plug-ins meet the stereo pair in the host

**Status:** Accepted, 2026-11-29. Amends ADR-0020 decision 3 ("Plug-ins keep their stereo main
ports"). Diagnosed from Nate's report that closing and reopening the editor of LSP's "Multiband
Dynamics Processor Mono x8" reset it; the co-director accepted the fix plan.

Contracts: `specs/engine.md` §1.1 (FxInstance, "Main port widths"); `specs/sandbox.md`
(`render.layout`); `host::Instance::process` and `audioInputChannels()` in
`host/clap-host/include/supple/host/clap_host.h`.

## Context

Every stage of a plan runs its plug-in on the engine's stereo pair: two input channels (none for an
instrument) and two output channels. Plan preparation refused any plug-in whose main output was not
two channels with `engine.layout`, and that error failed the whole compile, so one such plug-in
silenced the project: the device ran no plan and the toolbar said "Audio stopped". `fx.add`
accepted the plug-in all the same.

Mono plug-ins are common (every LSP `*_mono` plug-in has a one-channel main port), and the failure
was hard to see. While the transport was stopped nothing was processed anyway, and a plug-in whose
editor hands its edits to the DSP only inside `process()` (LSP does: its editor calls only
`request_process`, never `request_flush`) lost every edit. Closing and reopening the editor rebuilt
it from the unchanged DSP, which looked like a reset of the plug-in. A headless probe under Xvfb
showed the same edit surviving on the plug-in's stereo variant, with the plan running.

## Decision

1. **A mono main port meets the stereo pair in `host::Instance::process`**, the one entry every
   backing shares (CLAP in process, the bridge's parent side, VST3), so every executor, the
   offline render, rack plug-in modules, take FX and the sandbox get the same samples:
   - a one-channel main input hears `(L + R) * 0.5f` of the block's first two channels, computed
     into a buffer sized at activation (no allocation on the audio thread), before the plug-in
     runs, so a block processed in place is read before it is written;
   - a one-channel main output is written to the block's first channel and copied to its second
     (any further block channels are cleared).
   A bridged plug-in receives the mean over the bridge and returns one channel; its child process
   sees a block of its own width and adapts nothing, so the arithmetic happens once, in the parent.
   Mono in with stereo out and stereo in with mono out are served by the same two rules.
2. **A layout the engine cannot host costs only its stage.** A stage hosts main ports of one or
   two channels each way (an instrument has no input), or none at all for a notes-only plug-in
   (ADR-0068). Any other layout (a main port wider than stereo, or an effect with no main output)
   is checked before activation and again on the widths a VST3 or bridged plug-in settles on: the
   stage drops its instance and passes audio through with no latency, as for a missing plug-in,
   and the plan carries an `engine.layout` warning naming the plug-in, its widths and what to do.
   It is not a plug-in failure: nothing crashed and `fx.restart` would not help, so it is not
   listed in `failed_fx` and the plug-in's editor can still be opened.
3. The sandbox's chain render accepts mono main ports on the same terms; `render.layout` remains for
   wider ports and for an instrument placed after the first stage.

## Consequences

- LSP's mono plug-ins, and any other mono CLAP or VST3, play everywhere a stereo one does, and their
  editors' edits reach the DSP while the transport is stopped, as for any other plug-in.
- One plug-in with an odd layout no longer stops the project's audio.
- The engine still has no mono signal path: a mono strip is a stereo pair with equal sides, and a
  mono plug-in in a stereo chain sums its input. Pins (ADR-0020) still choose which strip channels
  form the pair.
- Out of scope: with no audio device running at all, nothing calls `process()`, and an editor that
  hands its edits over only there (LSP) still loses them on close (`STATUS.md`).

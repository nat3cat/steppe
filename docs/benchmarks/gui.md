# GUI performance (ADR-0005 §5 gates)

## Four workspace designs, 2026-12-20

This baseline predates the shared transport position preference in
[ADR-0159](../decisions/0159-transport-position.md).
The release build used the offscreen SDL3 driver, a 1920 × 1080 window and
Mesa 26.3.1 on an Intel Arc B580. Each design ran the same 600-frame script
on 64 tracks, then idled for ten seconds. Cold start is the median of seven
separate empty-project launches per design with no builds running.

| Design | Cold start (ms) | CPU p50 (ms) | CPU p95 (ms) | CPU maximum (ms) | Idle CPU |
|---|---:|---:|---:|---:|---:|
| Slate | 74.0 | 0.868 | 1.908 | 2.558 | 0.34% |
| Linen | 74.7 | 0.909 | 1.825 | 13.188 | 0.52% |
| Ion | 72.5 | 0.928 | 1.871 | 2.166 | 0.64% |
| Ochre | 71.2 | 0.845 | 1.788 | 2.093 | 0.57% |

The p95 gate is 8 ms. There were no individual UI tasks over 2 ms.
Frame time counts the whole draw separately. The largest frame in Linen
took 13.188 ms during a concurrent build. The 28 separate launches took
65.3–82.4 ms. Under build load two of twelve earlier launches exceeded the
300 ms target, both in Linen, reaching 430.1 ms. The remaining idle cost
still needs attribution.

## Earlier measurements

**Result (2026-10-01, release build, offscreen SDL3 driver on EGL, Mesa 26.2.3
on Intel Arc B580, Core Ultra 5 225F, `powersave` governor, other builds running — load average ~12 on 10 cores):**

| Gate | Target | Measured |
|---|---|---|
| Cold start to first presented frame | < 300 ms | **157–378 ms under this load** (median 270; 100–112 ms measured on a quiet machine earlier, 8 runs) |
| Frame time p95, 64-track session, scripted zoom/scroll | ≤ 8 ms | **0.45–0.60 ms** UI-thread CPU (p50 0.23–0.27, max 1.26 ms, 3 × 600 frames) |
| Idle CPU (no input, no model change, 10 s) | ≈ 0 | **0.46–0.71 %** (see the note below) |
| UI-thread tasks over 2 ms during the run | none | **0** |

Debug (`dev`) build for comparison: p95 1.4–2.8 ms (load-dependent), cold start
~345 ms.

**Idle note (open item).** With the arrange view, the TCP and the transport bar
drawn, the idle-loop cost rose to ~3 % and is now **0.5–0.9 %** (≈ 5–9 ms per
second) after three fixes found by measuring it: the transport bar only writes
a label when its text actually changes, `Shell::sync()` skips the bar while no
engine is running and the model is unchanged, and a `ui::Meter` at its floor no
longer asks for an animation frame forever (that last one lives in
`ui/src/controls.cpp` and also stops the mixer's idle meters from animating).
The remaining cost is not yet attributed; the gate says "≈ 0" and the earlier
0.25–0.51 % was measured against a much smaller shell, so this is recorded as
an open item rather than a pass.

## How it is measured

```
steppe --offscreen --no-socket --workdir DIR --size 1920x1080 --audio none \
      --generate 64 --script --frames 600 --idle 10 --bench --theme slate
steppe --offscreen --no-socket --workdir DIR --size 1920x1080 --audio none \
      --frames 1 --bench --theme slate
```

- `--generate 64` builds the session through the command bus in **one
  transaction**: 64 channel strips, each with an audio item (one of eight
  generated 30 s stereo WAVs) and an 8-bar MIDI item (4096 notes in total),
  plus a tempo change (140 BPM at bar 33), a meter change (3/4 at bar 35),
  three markers, a region, fades on every audio item, a muted item every third
  strip and a second take every third strip — so the arrange view's ruler
  lanes, item states and take badges are all exercised. Its time is included in
  the JSON's `cold_start_ms` for that run (≈ 3.0–4.4 s, dominated by writing
  the eight 30 s WAVs), so cold start is measured separately on an empty
  session.
- Counted frames start once every visible waveform pyramid is ready (the first
  run builds 8 pyramids in the background worker, ≈ 1 s; later runs load them
  from the disk cache). `--script` then changes the arrange viewport every
  frame: zoom sweeps over 8×–⅛× (5–320 px/s), horizontal pans and a full
  vertical scroll, so a frame repaints the ruler, the track control panel (a
  row per visible strip with its badge, name, toggles, fader, pan and meter)
  and the lanes area (waveform columns from the pyramid, item bodies, fades and
  notes as instanced GL rectangles), plus the transport deck. The
  playhead sits on the root's overlay and is not part of the counted cost.
- `frame_cpu_ms` is the UI thread's CPU time inside `Root::frame()` (layout,
  damage repaint into the cached framebuffer, GL submission, blit). It does
  not include GPU execution time; GL timer queries are a follow-up for the
  X11 path, where vsync also bounds presentation.
- Cold start: from the kernel's process start time (`/proc/self/stat`) to the
  first `present()`.

## Not covered yet

- X11 on the desktop (same code path; measure when the machine is attended).
- Meters fed by a *running* engine end to end (the feed is wired to
  `EngineApp::meters()` and the TCP's rows attach to it on show and detach on
  rebuild; an unattended measurement needs the engine running and a signal on
  the strips, which is the JACK device-test opt-in), automation lanes, editing drags.
- Playhead follow scrolling while the transport runs end to end (the overlay
  path is covered by `gui-views.tests`; a real-device run needs the JACK test
  opt-in).

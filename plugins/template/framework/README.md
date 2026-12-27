# The plug-in framework

What turns a DSP script into a CLAP, a VST3 and, on macOS, an Audio Unit: one engine, the CLAP plug-in around it, and
the editor. Every stock plug-in, the Script Player and every exported script are built on it. It is MIT licensed and
contains nothing of the program it came from. [BUILDING.md](BUILDING.md) says how to build an exported script.

## Parts

| Folder | What it holds |
| --- | --- |
| `core/` | what a plug-in is (`Definition.h`), the engine that runs a processor, parameters, state, presets, files |
| `dsp/` | filters, envelopes, oscillators, voices, oversampling, STFT, convolution, audio files |
| `plugin/` | the CLAP plug-in (`PluginInstance.h`, implemented by the `Plugin*.cpp` beside it), its entry, and the hook for a family of plug-ins (`Layer.h`) |
| `gui/` | the window, the controls and their gestures (`Ui.h`), how they look (`Widgets.h`), the automatic editor |
| `cmake/`, `tools/`, `test/` | the build, the probes and validators, and the tests that run on any plug-in built with it |

`core/` and `dsp/` include no plug-in SDK and no graphics header. A plug-in is a `Definition` made at run time (its
name, buses, parameters, properties and presets), a processor (the contract is at the top of `core/ProcessorBase.h`), and
optionally a layer. The module lists its plug-ins through `core/Catalog.h`.

## What it promises

**One engine for every format.** Only `Engine` drives a processor, in a host and in a test alike. clap-wrapper makes the
VST3 and the Audio Unit from the same CLAP, so the formats sound the same. `vst3-host` proves it by playing both.

**Threads.** While a plug-in is active, only the audio thread touches its processor. The editor, a host's flush and a
loaded state write the `ParamStore`, and the engine applies what changed at the start of the next block. A property or a
decoded file reaches the audio thread by a pointer swap and is freed elsewhere.

**The same output in any blocks.** The engine splits a block at every event, so a processor may be asked for one sample.
Parameters glide per sample from the change's own frame, for that reason.

**Reset means new.** After `reset()` the output depends only on the state. Nothing earlier may be heard.

**What a session stores never changes.** A plug-in's ID, its state tag, its parameter IDs, ranges and tapers are
permanent once released. A parameter with a taper gives the host its position, 0 to 1, and any other gives its value. A
parameter that is gone stays in the table, marked `.retired()`.

**State** (`core/StateFormat.h`) is chunks of parameters by ID, properties, and what a layer adds. Saving, loading and
saving again gives the same bytes: hosts compare states to tell whether a project changed, and "modified" and A/B rely on
it too. Unknown chunks and IDs are skipped. A state that does not parse changes nothing. Outputs are never saved. A
preset is the same format without what belongs to the session: the editor's size, the preset's name and properties
marked `.perProject()`.

**Latency** changes only across an activation, as CLAP requires. A parameter that changes it is `.restartOnChange()`: the
framework asks the host to restart, and the processor builds the new path in `prepare()`.

**Tail and rest.** `tailSamples()` is how long the plug-in sounds on after its input stops, beyond its latency, until it
stays under -120 dB of full scale. Hosts read it to know when a sound is over. A processor that does not say may go on
for ever, so no host cuts it off. `settleSamples()` is how long until what it would play next no longer depends on the
length of the silence, such as a compressor's gain coming back. A delay line has to be empty by then, since a longer
time would bring back what it holds: one with feedback needs its own length after its last echo. Once both are over,
with no voice sounding (`busy()`) and no editor watching, the plug-in answers `CLAP_PROCESS_SLEEP`, and the next event
or sound finds it as if it had been called all along. `Block::slept` tells an oscillator that runs on by itself how far
it is by then. A processor that does not say when it has settled is never left out.

**Bypass** is the framework's: a 10 ms crossfade to the input delayed by the latency. Extra outputs fade to silence. A
note effect has no audio to fade, so its bypass is its own.

**Buses.** A sidechain and every extra output are as wide as the main bus, because hosts settle one width for all. A bus
the host left unconnected is silence.

**Notes** arrive at their own frame, after every parameter change stamped before them. Each note given to a processor is
reported over exactly once, which is what `dsp/Voices.h` keeps track of.

**Gestures balance.** `EditBridge` turns the editor's edits into begin, value and end for the host, and retries what a
full queue refuses. `Ui` keeps one gesture open at a time, so a wheel turn and a key press cannot nest.

**An idle editor draws nothing.** It compares what it last drew with the values now, on a timer. Time is real seconds,
never frames.

## Traps

- Many plug-ins share a host's process, and several are built with this framework. Everything is compiled with hidden
  visibility. Linux modules also have an export list, because some libstdc++ and Pugl symbols are visible anyway.
- Objective-C classes share one namespace per process, so Pugl's and nanovg_metal's are renamed after the plug-in's ID.
- A Windows window class belongs to a DLL. Pugl's must be registered, used and removed with that DLL's handle, which is
  what a patch adds. Otherwise a window can run code the host has unloaded.
- Window sizes are physical pixels on Windows and X11, and points on macOS. Pugl works in pixels everywhere, so `Window`
  converts at its edge.
- Space is never bound. A plug-in with the focus would take it from the host's transport.
- Pugl and `pugl_metal.m` are built without ARC; `nanovg_mtl.m` needs it.
- VST3 has no MIDI controllers. clap-wrapper maps them to hidden parameters and back.
- VST3 has no word for a tail that changes, as it does with a knob or a held note: a host reads it when it wants to
  know. Upstream's clap-wrapper reports it as a changed latency, for which a host restarts the plug-in while it plays; a
  patch leaves that out, and `vst3-restart` checks what does ask for a restart.
- Text is made and read without the locale. A German host would otherwise show `1,5 dB` and fail to read `1.5`.

## Dependencies

`cmake/Pins.cmake` pins each to a commit. The patches in `cmake/patches/` are applied to a copy in the build folder, and
a `patch-*` test checks each one, so an update cannot lose it. Licences are in [THIRD_PARTY.md](THIRD_PARTY.md), and
[NOTICES.txt](NOTICES.txt) is the text that goes with every built plug-in.

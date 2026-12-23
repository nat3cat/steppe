# ADR-0011: Stock plug-ins are DSP scripts, compiled together

## Decision

- **A stock plug-in is one DSP script** (`plugins/<name>/script/<name>.cpp`), the language users and agents
  write ([ADR-0032](0032-dsp-scripting.md)). Compiled natively it plays the samples it plays in the
  player, and it does not need the player's compiler, which some hosts forbid.
- **They build together.** `plugins/stock/CMakeLists.txt` compiles the framework, the script runtime and
  the editor stack once and links them statically into each plug-in, so a single file can be copied to
  another host. Script Player builds the same way.
- **`plugins/template/` is ours to edit**, and is what a source export contains. It stays MIT,
  self-contained and without a reference to Steppe; `plugin.export.source` builds exports on their own.
- **A reset copies as little as it can.** The compiler finds which fields the audio code can change and
  restores those; empty delay memory is restored by its size and cleared in place. Where it cannot prove
  this, it copies everything.
- Names come from nature. IDs (`com.suppleaudio.<name>`) and state tags are permanent.
  A different instrument or processor gets a fresh ID. [Session readers](../specs/session-readers.md)
  keep their own modules, assets and regression tests. The application can load a project by ID
  without requiring a user to install a second collection in another host.

## Why

Hand-written plug-ins were several thousand lines each, and every one had its own copy of the framework
and its own build. As scripts they are the largest examples of the language, and what they needed went
into it.

## Alternatives

- **A project for each plug-in:** as many configurations and copies of the same objects and tests.
- **One module with all plug-ins:** a crash takes them all, and they cannot be shipped one by one.
- **A shared runtime library:** a copied plug-in would need it beside it.
- **Asking script authors to write the reset:** they would have to find every changing field, always.

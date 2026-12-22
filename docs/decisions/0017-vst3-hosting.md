# ADR-0017: VST3 through the MIT SDK, behind the same interface as CLAP

## Decision

- VST3 is another form of `host::Instance`, so the engine, the bridge and the sandbox have one code path.
  Its ids are `vst3:` and the class id.
- We vendor the parts of Steinberg's SDK that a host needs (`host/clap-host/VST3.md`), not VSTGUI or the
  samples. The SDK is MIT since 3.8.0.
- **Automation is converted before playing.** VST3 processors take normalized values; the plan holds them
  already, so the audio thread never asks the plug-in's controller.
- Notes the plug-in was given are remembered and ended by the host, because VST3 has no way to ask for it.
- A sidechain bus is active only while something feeds it: many compressors listen to an active, silent key.
- **Modules are never unloaded.** Two plug-ins can share symbols the loader merges, and unloading one then
  crashes the other.
- There are no semantic parameters: names, plain values and the plug-in's own text.

## Alternatives

An adapter from VST3 to CLAP (none exists for hosting under a permissive licence), or a separate class
that every caller would have to know about.

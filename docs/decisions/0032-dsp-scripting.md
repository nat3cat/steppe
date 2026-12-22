# ADR-0032: DSP scripts are a checked part of C++, played by a plug-in

## Decision

- **A script is one C++ file** that also compiles as ordinary C++ against `<supple/script.h>`, with the same
  meaning. Whatever is outside the subset is refused, with the way to do it inside.
- **Everything is defined.** Indexing is checked, conversions saturate, loops have a budget, and an order of
  evaluation that C++ leaves open is refused. The compiler knows which code runs on the audio thread and
  allows no allocation or file access there. The compiled script, the interpreter and an export must agree
  bit for bit, and tests compare them.
- **MIR compiles it** as it is saved. The interpreter exists for those comparisons.
- **Scripts play in Script Player, an ordinary CLAP plug-in** that lists each script of the library with its
  own id. The host treats a script like any other plug-in: presets, automation, isolation, projects.
- **Two exports.** A copy of the player with the script inside, which needs no compiler, or a C++ project on
  the plug-in template. Neither contains anything of the DAW.
- **A built-in is added for what a script cannot do**: reach the host, files or the editor, or work the loop
  budget forbids, as an FFT. Saving a few lines is not a reason.
- State and presets are the script's patch, by parameter key, so parameters can move and be renumbered.

## Why

Language models write C++ well, and an export that is the same file cannot drift from what was heard. A
script that is a plug-in needs no second path for automation, state, editors or isolation.

## Alternatives

- **Faust, Cmajor, EEL2, WebAssembly or a new language:** less known, and the export would be a translation.
- **LLVM:** too large to ship in a plug-in. **Cranelift:** a Rust toolchain. **AsmJit:** a code generator
  for each architecture. **TCC:** LGPL.
- **A script engine inside the DAW:** everything the host does for plug-ins again, and the exported player
  would not be what was tested.
- **One plug-in id with the script in its state:** all scripts would share one list of presets.

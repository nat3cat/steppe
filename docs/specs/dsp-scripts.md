# DSP scripts

The C++ subset scripts are written in, its compiler, what runs them, Script
Player, and exporting a script as a plug-in. How to write one is in the
[language guide](../../skill/guides/dsp-language.md); what the commands promise is
in [sandbox](sandbox.md#dsp-scripts).

## Exporting a script

`dsp.export` makes a plug-in for other hosts, or a project that builds one. The
code is `host/commands/src/clap_export.cpp` and `source_export.cpp` beside it.

**A CLAP** is a copy of Script Player with the script in it. It offers that one
plug-in and nothing from the user's library. Samples and the current settings do
not come along; exporting an export replaces its script.

- On Linux and Windows the script is appended to the module: its JSON
  (`supple.script-export/1.0`), the length and the magic `SPLSCRPT`
  (`script_export.hpp`). Windows signatures are not kept.
- On macOS the whole bundle is copied, the same JSON goes to
  `Contents/Resources/supple-script.json`, and the bundle is signed ad hoc with
  `codesign`. Nothing is appended to the executable.
- The new plug-in is made beside its place and moved there at the end. When
  signing or moving fails, the export that was there before stays; if it cannot
  be put back, the error names the copy.
- The player's licence and notices are read first, and written beside the
  plug-in as `<name>-NOTICES.txt`. Without them nothing is exported
  (`dsp.notices`).

**A source project** holds the plug-in template, the suite without its compiler,
and the script. It builds without a network and without the rest of Steppe, so
everything it carries is MIT or permissive: `libs/core-json`, part of
`libs/core-base` and `fast_float`, with their licences.

Exporting changes no search path and installs nothing. A plug-in works from any
folder its host looks in.

### How exports are tested

`plugin.export.source` (`plugins/suite/tests/source_export.py`) exports every
script in `plugins/suite/examples`, and `tilt`, both ways and on all three
platforms. Each must pass the semantic conformance test, have the factory
patches it has in Script Player, and **render the same bytes**. Effects get
a file and a key where they need one, so that nothing compares silence.

Building a source project takes long, so four of them are built by default
(`sampler`, `compressor`, `reverb` and `tilt`) and all with
`SUPPLE_TESTS_FULL=1`. They are built one after another in the same folder, which
lets the compiled framework be used again; the test only touches files that
differ, and removes the finished plug-ins between two.

## The compiler and the runtime

The host, `stock-catalog` and `Script Player` build the same script compiler
through `plugins/suite/compiler/Compiler.cmake` (`supple_script_compiler`, plus
`supple_player_compiler` for standalone player, static-CRT Windows and
ASan/UBSan builds; other in-tree builds reuse the host's `script-compiler`
target), which embeds `plugins/suite/runtime/include/supple/sampler.h` at build
time via `Bin2c.cmake`. Every script still requires `#include <supple/script.h>`
(`script.include.missing` otherwise) and may include `#include <supple/sampler.h>`
once (`script.include.duplicate` on a second include) for the shared Coppice
and Pollard voice, filter and hit-detection library. The parser expands only
that exact angled include from the embedded byte array without looking up user
or filesystem paths, rejecting any other header or relative path such as
`#include <../supple/sampler.h>` with `script.unsupported.include`.
`script-compiler.tests` (`plugins/suite/compiler/tests/test_compiler.cpp`)
covers JIT and interpreter execution of `<supple/sampler.h>` plus those include
diagnostics, replacing the removed `plugin.pollard.engine-copy` check.

`Param::repeat(name, key, group[, default])`
(`plugins/suite/runtime/include/supple/script.h`, `script_code.h`,
`plugins/suite/compiler/src/sema_expr.cpp`) clones an earlier `Param` member's
kind, unit, range, curve, choices, smoothing, modulation, flags, roles and help
text while assigning an independent name, non-empty patch key, group, default
(validated against the copied range with `script.param.range` when supplied),
fresh CLAP ID and empty activity conditions. Only activity conditions and
`.withId(...)` may follow `.repeat()`, and forward references, non-parameter
receivers, other modifiers or invalid arguments fail with
`script.param.repeat`. Native `NativeCode` and `NativeModuleCode` share member
offset and key binding (`native::bindMembers`, `native::sharedMembers` in
`script_native.h`) and scoped registrar restoration (`collectMembers` in
`script_runtime.h`).

Only non-static methods of an `Effect`, `Instrument` or `Module` can return
references, and only `const Param&`. A selector returns the address of a
parameter member, a `const Param&` argument or the result of another selector
on the same instance. Other references, including local aliases, fail with
`script.function.result_reference`. A parameter reference must bind to an
existing parameter, so even `{}` fails with `script.type.reference`. As in any
function with a result, every path must return (`script.return.missing_path`).
Native C++, the JIT and the interpreter all preserve the parameter's identity.

`Canvas` (`plugins/suite/runtime/include/supple/script.h`,
`plugins/suite/runtime/src/runtime.cpp`) exposes UI-only style/path shortcuts
and themed editor components (`skill/guides/dsp-language.md`). The script
compiler binds `Canvas` and other built-in methods directly to member pointers
through thunks marshaling enums and booleans as `int`
(`plugins/suite/compiler/src/builtins.cpp`), keeping `Script Player` and native
exports on identical implementations.

`Fft` (`plugins/suite/runtime/include/supple/script.h`,
`plugins/suite/runtime/src/runtime.cpp`, ADR-0151) is a resource member over
the framework's `dsp::Fft` with a frame, a spectrum and a work array sized
only by `prepare(size)` (`kInit`; 64 bytes a sample plus 1 KiB against
`Instance::kMemoryLimit`). Sizes other than a power of two from 16 to 65536
leave it unprepared and count in `Status::outOfRange`; a constant one fails
compilation with `script.call.fft_size` (`sema_expr.cpp`). Indices outside the
frame or bins, use before preparation and `multiply`/`multiplyConjugate`/
`copyFrom` with an operand of another size change nothing, read 0 (or -1
from `peakBin()`) and count the same way. Whole-frame operations charge
`size() / 16` to `Instance::budget`, which the player's compiled hooks check;
source exports have no budget. `Fft::Window` is a nested runtime enum bound
like `Oversampler::Phase`. `script-examples.tests` compares
`compiler/tests/fft_surface.h` (every method, valid and refused) and
`examples/brickwall.cpp` across native C++, the JIT and the interpreter.

`ScriptProcessor`
(`plugins/suite/glue/include/supple/suite/script_processor.h`) reads parameter
values directly in table order via `ParamValues::atIndex(i)` (`load()`,
matching generation parameter order) and binds smoothed parameter glides
directly from `block.glides[k]` across `table_->smoothed()` (`runProcess()`),
avoiding per-parameter ID lookup on the audio path.

After the script prepares, `suite::Generation` saves a reset image on the
main thread. Only this copy uses `script::detail::PristineCopy`. An all-zero
`Buffer` (byte comparison, so negative zero counts as data) or a `DelayLine`
with no pushes since prepare or clear needs only its dimensions in the image.
Reset clears the existing audio storage in place. Each prepare refreshes the
image, even if the sample rate stays the same.

The one exception is the internal `ScratchBuffer<double>`, which generated
music voices use for per-slot delay memory
([ADR-0155](../decisions/0155-scratch-buffer-reset.md)). The image always
keeps it as its size alone, without a scan, and a reset leaves its live
contents as they are, in O(1). Code that uses it must never read an element
it has not written since the reset; the delay pool's restored lane ages see
to that. Any other copy of it (a different size, or from live storage)
copies as a `Buffer` does. The compiler accepts it for `double` only.

The compiler walks audio hooks and their callees to determine what to
restore. In an `Effect` or `Instrument` struct it may skip an unused plain
numeric array or an arithmetic buffer that audio code cannot change. Writes
include mutation through a method or a mutable reference. An ambiguous
target keeps all fields it could modify. The base record, host bindings and
shared state still participate in reset.

`Code::copyAudioState` implements both snapshot and restore. The JIT and
interpreter copy the same layout ranges. The stock catalog generates typed
assignments from the same analysis. Classes, modules, editable source
exports and handwritten native adapters without a copy routine keep the
full copy, as do scripts with no eligible split. See
`script-compiler.tests` and `plugin.player.processor`.

`ScriptProcessor::loadFile`
(`plugins/suite/glue/include/supple/suite/script_processor.h`) runs on the
framework's loading thread, decoding up to 20 seconds for `Convolver` impulse
responses and 600 seconds for `AudioFile` samples, rejecting zero-frame or
zero-channel audio, resampling rate mismatches through
`supple::script::detail::resampleFile`
(`plugins/suite/glue/src/script_files.cpp`), computing `peak()` and `rms()`
block pyramids, and preparing `dsp::Convolution` for impulse responses. The
audio thread receives the finished `FileContents` at block start with no
audio-thread changes. `resampleFile` matches `dsp::resample` sample for sample
using one shared static 8,192-step Kaiser window table (100 dB beta) and a
conversion-local tap table indexed by `n % period` where
`period = rate / gcd(in.sampleRate, rate)`. Each slot stores its exact `double`
phase and recomputes taps whenever floating-point division produces a different
phase value. Non-integral rates, rates outside `8000..768000` Hz, short outputs
with `frames <= period`, and phase tables above 4 MiB fall back to
`dsp::resample`.

The script player's `dsp.preview` pictures use EGL on Linux/BSD, headless
Metal on macOS and WGL on a never-shown window on Windows. An editor build
and an available renderer are required; Windows needs OpenGL framebuffer
objects. Missing devices/drivers return `dsp.no_picture` with the renderer's
reason and a platform-specific corrective hint. Pictures return top-row-first
RGBA through the extension; repeated draws of the same state are identical
on the same rendering setup. `dsp.preview` encodes those top-to-bottom RGBA8
rows with filter 0 and system zlib through the shared private `libs/rgba-png`
library (`supple::rgba-png`, also used for GUI snapshots) and writes the PNG as
an atomic file (`writeFileAtomic`). Native editor windows are independent.

# DSP compiler and C++ subset

## Types and statements

- Numbers: `double` (use it by default), `float`, `int`, `bool`. Integer
  arithmetic wraps; float arithmetic stays float, mixed promotes to double.
- `enum class Mode { A, B };`, named `Mode::A`.
- `struct`s with members, default member values and member functions
  (`const` ones too). Free functions. `constexpr` globals and
  `static constexpr` members for constants. As in C++, a free function or
  a global constant is used only below its declaration (a member function
  may call any member).
- `Array<T, N>`: fixed size, any element type, `= {1.0, 0.5}`, `.size()`,
  `.fill(v)`, range-based `for`. `Buffer<T>`: numbers, sized by
  `resize(n)` in `prepare()`, a member only. Each instance owns its buffers,
  including those in nested structs and arrays' spare elements, and releases
  them on destruction. A host's reset snapshot copies their contents into
  independent storage; restoring buffers of the same size does not allocate
  or free. (`ScratchBuffer` is an internal name for generated music voices,
  which a reset does not clear; use `Buffer`.)
- Declare structs, enums, constants and free functions above the code that uses
  them (`script.name.order` says which to move). Inside a struct, function
  bodies and members' starting values may also name members declared further
  down. A local cannot take the name of a parameter, or of the variable of the
  loop whose body it opens (`script.name.duplicate`).
- Locals have a value when declared: `double y = 0.0;`, `auto& v = voices[i];`.
  References bind to the selected variable or member; a `const` reference
  to a converted number holds a temporary value. Assignments evaluate the
  right-hand value before selecting the target, as in C++20.
  A function's local storage, including temporaries, is limited to 64 KiB,
  and the functions along any chain of calls to 256 KiB together; keep
  larger arrays and structs as plugin members.
- A non-static method of an `Effect`, `Instrument` or `Module` can select a
  parameter by returning `const Param&`. Use the selection like any parameter,
  for example `const auto& p = pick(i);`, `pick(i).value()` or
  `pick(i).edit(v)` in `pointer()`. A selector may return a parameter member
  by name, a `const Param&` argument, or another selector's result on the same
  instance. A method of a plug-in can also select a file by returning
  `const AudioFile&`. Return the name of an audio file member directly.
  Local aliases and other reference results are rejected
  (`script.function.result_reference`).
- A function with a result returns on every path that can reach its end
  (`script.return.missing_path`). A `break` that leaves a `switch` is such a
  path; a `for (;;)` or `while (true)` without a `break` is not.
- Expressions, blocks and types nest at most a few hundred deep (a chain
  such as `a + b + c` counts a level per link).
- `if`/`else`, `switch`, `for`, range-based `for`, `while`, `do`, `break`,
  `continue`, `return`, `? :`.
- Conversions: `static_cast<float>(x)` between numbers; float to int only
  through `toInt` (toward zero), `floorToInt`, `ceilToInt`, `roundToInt`,
  which are defined for every input.

Not in the subset, each refused with a hint: pointers and `nullptr`, C arrays
(`Array` instead), `new`/`delete`, `std::` and other `#include`s beyond
`<supple/script.h>` and the optional bundled `<supple/sampler.h>` (the runtime
has its own `sin`, `min`, `clamp`...), templates, lambdas, `virtual`,
inheritance
other than the plugin's, constructors and destructors, `class` (write
`struct`), operator overloading, exceptions, `goto`, recursion, static locals,
unions, `typedef`/`using`, macros and the preprocessor, `sizeof`, namespaces,
`if` with an initializer, `if constexpr`, character literals, `constexpr`
functions, `noexcept` with a condition (plain `noexcept` is fine), and
declaring a function apart from its definition. A comma expression is its
right operand's value, never the variable: `(a, b) = 1` is refused.

A struct, enum, function or constant of the script's own may have the name of
one of the runtime's types (`Trigger`, `Group`), which it then hides; only
the runtime's functions' and constants' names are taken, and `Plugin` and
`Module`, which yours derive from. A function or constant leaves no way to
write the type, so none can be called `Block` or `Info` in a plugin.

## Defined behaviour

A script cannot do what C++ leaves undefined. The compiler refuses:

- integer `/` or `%` by anything but a positive constant: use `idiv(a, b)`
  and `imod(a, b)` (0 when `b` is 0), or `wrap(i, n)` for an index;
- shifts by anything but a constant 0 to 31;
- a float stored in an int without one of the conversions above;
- two operands of one expression that both change the same thing
  (`r.next() - r.next()` on one `Random`), or where one changes what the
  other uses, the two sides of an assignment included (`a[++i] = i`:
  compilers disagree on it);
- a variable or member without a starting value;
- constant int arithmetic that overflows (`2147483647 + 1`); values computed
  at run time wrap.

At run time, invalid indices are reported with their source line. An index
outside a numeric `Array`, `Buffer` or channel reads 0; enum elements read
the value with underlying integer 0. An `Array` of trivially copyable
aggregates (plain structs of numbers/enums, including nested arrays) resets
its spare element to the type's default-constructed value on **each invalid
access**, including declared member defaults. Writes affect only that spare
and are discarded by the next invalid access. A reference to the spare
aliases it and observes the next reset too.

An `Array` whose elements hold resources (`Buffer`, `DelayLine`,
`Oversampler`, `Stft`, `Fft`, or structs containing them) instead keeps a persistent
spare: invalid accesses share its state, including earlier writes. Resetting
such an element could allocate or free on the audio thread. Valid elements
are never touched by invalid accesses. These rules are identical in native,
JIT and interpreter execution.

Each hook has a
budget of loop iterations and calls (65,536 per frame in `process`); a
script that spends it is stopped and silent until it is reset or reloaded,
and the log names the line. An `Fft`'s whole-frame operations spend
`size() / 16` of it each, as that many loop turns would.

What `prepare()` sizes may hold 1 GiB per instance, all resources together:
a `Buffer` its elements, a `DelayLine` its ring (the delay rounded up to a
power of two, in doubles), an `Stft` or an `Fft` 64 bytes per sample of its
size, an `Oversampler` 16 KiB. That is far beyond any delay, table or transform a
plugin needs (a 10-second stereo delay at 192 kHz is about 34 MB). A
request past it is refused before anything is allocated, and the script is
stopped and silent (`script.runtime.memory`) until it is prepared again; a
saved revision that asks for more is not loaded, and the previous version
keeps playing.

These guards are the player's. A source export (`exec {"command": "dsp.export"}` with
`format: "source"`) is ordinary C++: invalid indices follow the same spare
rules and are reported without a line, but there is no budget, so a loop that never ends
hangs the plugin. Test a script in the player before exporting its source.

Inspect a loaded instance with `fx_describe` (DAW) or `plugin_describe`
(sandbox): its `problems` report loop budgets, memory refused in
`prepare()`, invalid indices and failed reloads with a source line when
known and a corrective hint. `silent: true` means that problem stopped the
audio. Audio observations clear on reset, activation or adoption of
replacement code (refused memory only on the last two); reads never clear
them.

## Compiler messages

Each message has a line, a column, a code and a hint that says what
to write instead:

```
tilt.cpp:12:9: error: integer division needs a positive constant divisor [script.ub.division]
    hint: use idiv(a, b) or imod(a, b)
```

Fix the first error first: later ones often follow from it. The codes group
by area: `script.parse.*` (syntax), `script.include.*` (required and bundled
includes), `script.unsupported.*` (outside the
subset), `script.type.*`, `script.name.*`, `script.call.*`,
`script.plugin.*`, `script.param.*` and `script.source.*` (the plugin's
shape), `script.ub.*`
(undefined in C++), `script.rt.*` (real-time rules), `script.editor.*`,
`script.shared.*` and `script.format.*` (the editor's rules).

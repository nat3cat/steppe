# DSP scripts

The C++ subset scripts are written in, its compiler, what runs them, Script
Player, and exporting a script as a plug-in. How to write one is in the
[language guide](../../skill/guides/dsp-language.md); what the commands promise is
in [sandbox](sandbox.md#dsp-scripts); why it is C++ is in
[ADR-0032](../decisions/0032-dsp-scripting.md).

| part | what it does |
|---|---|
| `plugins/suite/compiler` | source text to a `Program`: a description and machine code |
| `plugins/suite/runtime` | what a script can call: `<supple/script.h>`, `<supple/sampler.h>`, and their implementation |
| `plugins/suite/glue` | runs a script as a plug-in on the [framework](../../plugins/template/framework/README.md): processor, editor, files, state |
| `plugins/suite/player` | Script Player: the library's scripts, compiled as they are saved |
| `plugins/suite/export` | the files a source project adds |

A rack module is the same language with other hooks; [rack](rack.md) runs it.

## The language

A script is one C++ file, and it means what C++ says it means. The compiler
refuses whatever is outside the subset, and its hint shows how to write it inside.
Where C++ leaves something open, the script language does not:

- An index is checked. Outside, it means a spare element that reads zero, and the
  instance counts the mistake with its line.
- Integers are 32 bits and wrap. A `double` becomes an `int` only through
  `toInt()` and its kin, which stop at the ends of the range and turn NaN into 0.
  Division of integers goes through `idiv()` and `imod()`, which accept a zero.
- Arithmetic is done in the types C++ computes in, and never fused into one
  multiply-add. `float` stays `float`.
- An expression whose result depends on an order C++ leaves open is refused.
- Every path of a function with a result returns one. Nothing is read before it
  was given a value.
- There is no recursion, no `new` and no pointer, and the frames along any chain of
  calls have a limit, so the stack a hook needs is known before it runs.
- Every pass of a loop and every call takes from the hook's budget, so nothing runs
  for ever.

**Where code may run is part of a function's type.** The compiler follows calls
from each hook. `prepare()` may size things and take its time; `update()`,
`process()` and the voice hooks may not; the editor's functions belong to the
editor. Calling one from the wrong place is an error in the script, so the audio
thread needs no check for it.

**References.** A non-static method of the plug-in struct may return
`const Param&` or `const AudioFile&`. A file selector returns one of the
plug-in's own audio file members by name. It follows the current binding
on the calling instance, even after a file replacement. A parameter
selector names a parameter member, a `const Param&`
argument, or what another such method returned, so a script can choose between
parameters without copying one. The parameter keeps its identity: a gesture or
`.changed()` reaches the real one.

**Includes.** Every script includes `<supple/script.h>` and may include
`<supple/sampler.h>` for sample voices, filtering and hit detection. Its text is built into the compiler, which opens no file for an include;
any other name is refused.

### Parameters

A `Param` member describes itself where it is declared, and the plug-in's list is
the members in order. The compiler evaluates the descriptions, so a host knows
every parameter without running the script.

- The **key** names a parameter in projects and presets: the member's name in
  snake case, unless `.withKey()` gives another. Its CLAP id is made from the key.
  Changing a key loses the value in saved projects; changing the order does not.
- A **group**, `Group<Pad, 16>`, is a struct of parameters that many times, and
  `Params<8>` one parameter eight times. An element is an ordinary parameter, with
  its number in its name and key ("Pad 3 Level", `pad3.level`; `steps_3`), so
  changing how many there are keeps the values of the rest. The struct holds only
  parameters, and is read where it stands: an element is never copied, since a
  parameter is known by its place. Conditions stay within an element.
- `.repeat()` copies an earlier member's whole description, and takes its own name,
  key, group and, if it needs one, default. Conditions are not copied, since they
  usually name a neighbour; only they and `.withId()` can follow it.
- A condition (`.activeWhen()` and its kin) names parameters declared before it,
  so there are no circles.

## The compiler

Text becomes tokens, a tree (`ast.h`), a checked tree with every type, call and
conversion settled, and then [MIR](https://github.com/vnmakarov/mir), which makes
machine code or interprets it. A stage runs only when the one before found no
error, so a message is never the echo of another. The first stages know nothing of
MIR, and code generation decides nothing about the language.

The **built-ins** are one table, `plugins/suite/compiler/src/builtins.cpp`: each
function, type and member a script can name, where it may run, what it changes, and
what it calls. The signatures come from thunks that call `script.h` itself, so the
table cannot disagree with the header. The few that are expanded in place, such as
`clamp` or reading a buffer, repeat the header's definition step for step.

An error has a code (`script.<part>.<what>`), a place, a sentence and a hint with
the accepted way to write it.

A script's own name wins over a type of the runtime's, as in C++, so a type the
runtime gains takes no name from a saved script. Its functions' and constants' names
are taken, but for ones younger than saved scripts (`restoreShared`), and so are
`Plugin` and `Module`, which C++ finds first inside a struct that derives from them.

A script is at most 1 MiB (`kMaxScriptBytes`), wherever it is written, read or
compiled, and nests to a fixed depth, so no text can exhaust the compiler's own stack. Compiling is safe on any thread, several at a time.

One set of sources, `plugins/suite/compiler/Compiler.cmake`, is built into the host
(`dsp.check`, racks), the tool that turns stock scripts into C++ (`stock-catalog`)
and Script Player. A player that must stand alone, such as one with the static
Windows runtime, compiles its own copy.

### Three ways to run a script

| | used by |
|---|---|
| machine code from MIR | Script Player, racks |
| a C++ compiler | stock plug-ins and modules, source projects |
| MIR's interpreter | tests only |

**All three give the same bits.** This is why MIR is compiled so that integers
wrap (`-fwrapv`), why C++ builds of scripts turn contraction off
(`-ffp-contract=off`), and why functions such as `sin` go through the runtime
instead of a compiler's own version. The framework also disables contraction
when it scales a host position back to plain units. Otherwise a position
such as 2/3 on a −24 to +12 dB fader can miss unity by a few bits.

Three tests hold it:

- `script-examples.tests` runs every example, and files that use each corner of
  the language, all three ways and compares the output and the editor's drawing.
- `script-fuzz.tests` does the same with random scripts from fixed seeds. To look
  for new trouble, run `plugins/suite/compiler/tests/fuzz/generate_scripts.py`
  with other ones.
- `script-compiler.tests` holds the rules one by one, and compiles every whole
  script in the guides.

C++ cannot see a member's name, which its key is made from. So a C++ build gets a
list of members and keys from whoever wrote it: `stock-catalog` for plug-ins and
exports, `modules/cmake/stock_module.cmake` for rack modules.

What differs is protection: only compiled scripts have a budget. A loop that the
player would stop hangs a C++ build, which is why a script is played before it is
exported.

## Running as a plug-in

`ScriptProcessor` (`plugins/suite/glue/include/supple/suite/script_processor.h`)
runs a script in the framework's engine, whichever way it was compiled. The header
says how each part works. What it promises:

**Budgets.** A hook may take 2²⁶ loop passes, and `process()` 65,536 for each
frame. A script that spends more is stopped where it was and stays silent until it
is prepared or replaced. Everything `prepare()` sizes may hold 1 GiB together;
past that, the script is silent until it is prepared again. Both reach the host as
[plug-in status](plugin-status-extension.md), with the line.

**Nothing is allocated on the audio thread**: not by a hook, a reset, new code or
a new file. `plugin.player.processor` checks this under `rtsan`.

**A reset gives what `prepare()` left**, so a script writes no reset code. The
main thread keeps a copy of the struct after `prepare()`; a reset copies it back.

- The compiler works out which members audio code can change, and only those are
  copied. A write through a method or a reference counts, and when it is unclear
  which member is meant, all of them do. Modules and source projects copy
  everything.
- A `Buffer` that is all zero, or a `DelayLine` that is empty, is kept as its size
  alone. A reset clears the real one in place. A negative zero counts as data.
- `ScratchBuffer`, which generated music voices use, is the exception: a reset
  leaves its contents. Code that uses it never reads what it has not written since
  ([why](music-components.md#delay-memory)).

**Starting again gives what a new plug-in has.** A host stops and starts a plug-in
when the sample rate, the block size or a parameter that `.restarts()` changes.

- `prepare()` then runs on a new struct. A script need not know that it ran before,
  and needs no flag to guard an expensive table.
- When everything `prepare()` can read is as it was, it does not run: starting is a
  reset, and as quick. The compiler works out which parameters `prepare()` reads. A
  source project, whose author may edit the script, counts them all. Files are never
  among them, since they arrive after `prepare()`.
- Notes, the pedal, pitch bend and the last key glided from are gone too.
- A readout (`.meter()`) has its default until the script sets it.
- What the editor shows is not sound, so it may stay. `restoreShared()` in
  `prepare()` gives back the `Shared` members as they were, and a display that scrolls
  goes on when the user changes the lookahead. The script asks, because only it knows
  whether the old picture still belongs to what follows. [Undertow](undertow.md)
  uses this to keep the passage in view across changes of lookahead.
  A script that asks has its `prepare()` run at each start, and a
  reset returns to what that left, the display included. It keeps nothing the sound
  depends on in `Shared` members, or that would come back too.

**Its tail and its rest are the script's to say.** `.tail` in `Info` or `setTail()` is how long it sounds on after its
input stops, or an instrument's last voice ends, until it stays below -120 dBFS. The host is told of each change. A
script that says nothing may go on for ever: the host is told an endless tail and cuts nothing off. `setSettling()` is
how long until what it plays next no longer depends on the length of the silence. Without it that is the tail and, after
it, the longest `DelayLine` or `Buffer` that `prepare()` leaves empty, since a longer time would bring back what such a
line still holds; and at least ten seconds. The [framework](../../plugins/template/framework/README.md#what-it-promises)
lets the host stop calling once both are over, no voice sounds and no editor is open, and `io.slept` then gives a free
LFO the frames that went by. `plugin.player.processor` plays the examples to their tails and beyond.

**New code takes over while playing.** Script Player looks at the file twice a
second. When the parameters are the same, the new code is prepared on the main
thread, taken at a block's start and crossfaded over 10 ms, with files and sounding
voices carried over. When they are not, the plug-in is defined again and values
follow by key. Code that does not compile, or reports another latency, changes
nothing: the old one plays on, and the reason goes to the host's log.

**Pedals.** Instruments normally leave sustain to the voice manager. An
instrument that defines [`pedalChange`](../../skill/guides/dsp-instruments.md)
receives controller numbers 64, 66 and 67 with their seven-bit values at the
event frame. It also receives every key release at once. Pedals act across
channels. A reset clears all three. On a live code change a held sostenuto
pedal is reapplied to the surviving keys caught at its original edge, before
later keys restart. The [player test](../../plugins/suite/player/test/pedals.h)
exposes the damper and key positions as audio for sample-by-sample checks.

**Files** load on the framework's thread: an `AudioFile` up to 600 seconds, a
`Convolver`'s response up to 20. Of a longer file the beginning is taken, and the
file's line in the editor says how much. They are converted to the plug-in's rate before
the audio thread sees them. The converter has a fast path with a table for ordinary
pairs of rates, which gives the same samples as the plain one.

The loader measures peaks and sums of squares once for an `AudioFile`.
It keeps those tables and the samples together in an immutable object.
The audio thread borrows a pointer from the slot until the next handoff.
The editor holds its own reference, refreshed before painting or editing.
A change invalidates the drawing even when the transport stands still.
Only the worker and main thread manage references. A `Convolver` has
mutable history and no editor view. `noteNames()` uses parameters alone.
Each `AudioFile` copy keeps a local revision counter for cache invalidation.

For `audioFile("Source").forSampler()` the loader also prepares five
lower octaves. An 81-tap half-band filter centres each new frame on
an even input frame. Together these tables take about as much space
as the decoded audio. Ordinary files omit them. `readPitched()` takes
a position and a signed speed in source frames per output frame.
It interpolates a Kaiser-windowed sinc in phase and cutoff, blending
adjacent octaves near each change of rate. The filter has 96 taps below
80 kHz, 48 from 80 kHz and 24 from 160 kHz. The transition widens at high
rates, where it can stay above hearing. `plugin.player.processor` checks
the response at 20.1 kHz and rejection of a tone that would otherwise
fold to 21.2 kHz through both sides of an octave change. Reads at integer
positions and original speed return the original sample exactly. Speed
sets the bandwidth up to 64× in either direction. The caller moves the
head and handles the ends of the region. All voices run at project rate.

The same loader measures attacks about once a millisecond, summing energy
across channels in the waveform and its first and second differences. Each
of these three measurements has its own reference peak. A rise above the
previous 16 windows can mark an attack. Two candidates within 18 windows
compete by strength. `nearestOnset` searches this immutable list by frame.
Neither reading it nor querying individual markers runs the detector.

**An `Fft`** has a power of two from 16 to 65,536 points and is made in
`prepare()`. A size that is constant and wrong is a compile error. Anything else
wrong (a bin outside, two transforms of different size, use before `prepare()`)
does nothing, reads zero and is counted, as an index is. A transform takes
`size() / 16` from the budget.

**Patches.** Restoring state by key skips unknown keys and gives missing ones
their defaults. Applying a [patch](semantic-params-extension.md#the-patch) checks
parameter keys and skips only those the script reserves in `Info.retiredKeys`.

### Editors

A script's editor runs on the main thread in its own instance of the struct, so
drawing never touches what plays. Before each call its parameters take the values in
use. `Shared` members travel from the audio thread through a lock-free channel, and
only while something looks. Each editor sees the latest published frame.
Taking a picture leaves the frame available to other windows and pictures
even when the transport has stopped.

An edit goes through the same path as the framework's own controls, so a press is
one gesture in the host until it is released, however many parameters it moves. A
drawing requesting `keyInput()` hears shortcuts after a press focuses it.
Its key repeats use the wheel's gesture timing, and a loss of focus cancels
the drawing's unfinished input. See [editors](../../skill/guides/dsp-editors.md).

An instrument's `noteNames()` runs the same way, in an instance of its own: when a
host asks for the names, and again when a parameter has moved. A host that has read
them hears when one has changed. Without the hook a plug-in does not offer CLAP's
note names, except in Script Player, whose script may gain it.

`dsp.preview` allows for plug-in latency and stops before a release or
reverb tail clears the display. With a generated signal and zero seconds
it still activates the plug-in at the session rate so the editor can
inspect its files before any audio plays. Both `dsp.test` and `dsp.preview` accept a
`sidechain_file`, for example to compare microphone positions or hear a
compressor triggered by a drum track. The key starts at frame zero and
falls silent at its end. The main signal sets the duration. In `dsp.test`
the file takes the place of the generated key. The comparison with a
silent key uses the middle half of the time both signals play.

A picture (`dsp.preview`, `plugin.gui`) is drawn off
screen by EGL, headless Metal
or WGL on a hidden window, and is the same each time on the same machine. Without a
graphics driver the answer is `dsp.no_picture`, with the reason.

## Script Player

Script Player is an ordinary CLAP plug-in. It offers one plug-in for each script in
the folders `SUPPLE_SCRIPT_LIBRARY` names, at `<folder>/<name>/<name>.cpp`, with the
id, name and kind the script declares. A script that does not compile is not
offered. When two scripts claim one id, the first folder wins, then the first name.

An exported player has its script inside. It then offers that one alone, and
neither follows a file nor reads the library.

## Exporting a script

`dsp.export` makes a plug-in for other hosts, or a project that builds one. The
code is `host/commands/src/clap_export.cpp` and `source_export.cpp` beside it.

**A CLAP** is a copy of Script Player with the script in it. It offers that one
plug-in and nothing from the user's library. Samples and the current settings do
not come along; exporting an export replaces its script.

- On Linux and Windows the script is appended to the module: its JSON
  (`supple.script-export/1.0`), the length and the magic `SPLSCRPT`
  (`script_export.h`). Windows signatures are not kept.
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
and the script. It builds without the rest of Steppe, so
everything it carries is MIT or permissive: `libs/core-json`, part of
`libs/core-base` and `fast_float`, with their licences. Configuring it fetches the
sources the template pins. `cmake -P framework/tools/vendor.cmake` copies them into
the project, which then builds without a network.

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

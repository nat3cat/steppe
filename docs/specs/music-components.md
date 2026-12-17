# Music components

A component is a small sample processor the musician writes once in a
straight-line subset of C++ and then uses like a built-in signal in music
code. This spec is the contract for the checked component core in
`libs/music/src/component.{h,cpp}` and for its use in music code: the Lua
binding (`libs/music/src/component_lua.cpp`), the plan node and its cost
(`plan.h`), the offline renderer (`render.cpp`), the trace (`trace.cpp`),
the live Script Player instrument (`instrument.cpp`) and the portable voice
(`voice_source.cpp`). Why it looks like this:
[ADR-0152](../decisions/0152-music-components.md).

```lua
local soft = component [[
struct OnePole : Processor {
    double y = 0;
    double process(double in, double hz) {
        const double g = 1 - exp(-6.283185307179586 * clamp(hz, 1, 0.49 * rate) / rate);
        y += g * (in - y);
        return y;
    }
};]]
play(soft(saw(pitch), 300 + 2000 * velocity), 0, 60, 1)
```

Three texts are involved and are kept apart:

- The **program** is the musician's Lua, including the component text as
  written, with its comments and spacing. A project can retain the full
  program in its saved score. Sharing the project can share those comments.
- The **canonical text** (below) is the component rewritten from what was
  checked. Comments are gone; names, numbers and order are kept. The
  trace and portable voice carry it. Its digest contributes to the instrument ID.
- The **live script** is the Script Player source for an instrument. It
  holds a body printed from the verified instructions with generated
  names only, never any text of the component, canonical or not.

## Language

```
component  := "struct" Name ":" "Processor" "{" field* method "}" ";"
field      := "double" Name "=" ["-"] number ";"
method     := "double" "process" "(" input ("," input)* ")" "{" statement* return "}"
input      := ["const"] "double" Name
statement  := "const" "double" Name "=" expr ";"
            | Field ("=" | "+=" | "-=" | "*=" | "/=") expr ";"
return     := "return" expr ";"
expr       := sum;  sum := product (("+" | "-") product)*
product    := sign (("*" | "/") sign)*;  sign := ("-" | "+") sign | atom
atom       := number | Name | "rate" | "pi" | "twoPi" | function "(" args ")" | "(" expr ")"
            | "delay" "(" expr "," expr "," number ["," expr] ")"
number     := decimal digits with optional "." and exponent (no suffix, no hex)
```

- 1 to 4 `double` inputs; 0 to 16 `double` state fields, each initialised
  from a number literal (optionally negated).
- `const double` locals, assignments and compound assignments to state
  fields, then exactly one `return`, last.
- `rate` is the sample rate in Hz; `pi` and `twoPi` are the Script Player
  constants.
- Functions, with Script Player's meaning (`plugins/suite/runtime/include/supple/script.h`):
  `sin cos tan asin acos atan atan2 sinh cosh tanh exp exp2 log log2 log10 pow
  sqrt cbrt floor ceil trunc round fmod hypot abs min max clamp lerp sign mtof
  ftom`, and `delay` (below). `abs`, `min`, `max`, `clamp`, `lerp` and `sign` are Script Player's
  definitions (for example `clamp(x, lo, hi)` is `x < lo ? lo : (hi < x ? hi : x)`),
  not `std::`'s.
- `delay(in, seconds, maxSeconds)` is a delay line. Each call in the text
  is its own lane, however alike its arguments, numbered 0, 1, ... in
  order of occurrence; `Component::delays` holds each lane's `maxSeconds`
  in that order. `maxSeconds` is a plain number literal above 0 and at
  most 0.25 (no sign, name or expression); `seconds` is any expression,
  read every sample. Feedback can go through a state field:
  `y = in + 0.5 * delay(y, t, 0.1);` delays the field's value from before
  this sample, so each trip round the loop adds one sample.
- `delay(in, seconds, maxSeconds, feedback)` keeps the loop inside the
  lane: it reads `d` as above, pushes `in + clamp(feedback, -0.999, 0.999)
  * d` (`Component::kMaxFeedback`) instead of `in`, and returns `d`. An
  impulse then repeats exactly every `seconds`, scaled by the clamped
  feedback each time, with no extra sample per trip. `feedback` is any
  expression, read every sample; an integer such as `1` is clamped like
  any other value. The three-argument form is unchanged.
- `delay` is special only when called. It may still name the component,
  a field, an input or a local, and `delay(...)` means the function even
  then: `double process(double delay) { return delay(delay, 0.01, 0.1); }`
  delays the input named `delay`.
- Comments (`//`, `/* */`) are allowed anywhere whitespace is and are
  dropped. Comment text may be any bytes; everything else must be ASCII.
- Names: letters, digits and `_`, at most 63 characters, not a C++ keyword,
  not a function or constant above (`delay` is allowed), not `process`, `Processor`, `isFinite`,
  and not starting with `__` or `_` plus a capital. Every name is declared
  once (struct, fields, inputs and locals share one namespace).

Rejected, each with a hint: `if`/`else`/loops/`switch`, comparisons, `?:`,
`!`, `&`, `|`, `%`, `++`/`--`, arrays, pointers, member access, strings,
preprocessor lines, other types (`float`, `int`, `auto`, `bool`), other
methods, non-const locals, writes to inputs or locals, statements after
`return`, unknown names and functions, wrong argument counts, number
suffixes, hex and out-of-range literals, a `delay` whose third argument is
not a literal in (0, 0.25], a `delay` with fewer than 3 or more than 4
arguments, a ninth `delay` call, and any text after the
closing `};`.

### Limits

| Limit | Value |
|---|---|
| Source text | 4096 bytes (`Component::kMaxSource`), for the musician's text and its canonical text alike |
| Inputs | 1–4 (`kMaxInputs`) |
| State fields | 0–16 (`kMaxState`) |
| Instructions | 128 (`kMaxInstructions`): each operator, call and distinct constant counts once |
| Nesting | 32 levels of parentheses, calls and signs (`kMaxDepth`), in the original and the canonical text |
| Name length | 63 bytes (`kMaxName`) |
| Delay calls | 0–8 (`kMaxDelays`), one lane each; each is one instruction of the 128 |
| Delay length | `maxSeconds` in (0, 0.25] (`kMaxDelaySeconds`) per lane |

The parser is a single bounded recursive-descent pass; it recurses only
through nesting, which `kMaxDepth` bounds. There is no syntax tree to walk
afterwards.

## Meaning of one sample

1. Inputs, the current state and `rate` are read.
2. Statements run in order. A `delay` call, where it occurs, first reads
   its lane `samples` back, where `samples` is
   `max(min(seconds * rate, maxSeconds * rate), 0)`, or 0 when that is not
   finite; then it pushes `x` into the lane, or 0 when `x` is not finite,
   where `x` is `in`, or `in + clamp(feedback, -0.999, 0.999) * d` with
   `d` the value just read when the call has a fourth argument. The call's
   value is `d`. So the lane's memory only ever holds finite values (a NaN
   feedback passes `clamp` and makes `x` NaN, so 0 is stored). How a read at
   `samples` back is interpolated, and what an unfilled lane holds, is the
   delay memory's contract, not the component's.
   A state field read after an assignment sees the
   new value; all fields are stored together after `return` is computed, so
   `const double t = a; a = b; b = t;` swaps.
3. If the returned value or any written field is not finite, the output is
   `0` and *every* field returns to its initial value.
4. Then any field with magnitude below `1e-30` (`kTiny`) becomes exactly 0.

A component with any `delay` needs delay memory supplied by the caller.
Without it (`step` given no lanes, or lanes missing `read` or `push`) it
fails closed: the output is 0 and every field returns to its initial value
(then settles), and nothing is read or pushed. Steps 3 and 4 do not touch
delay memory: a non-finite sample resets fields, but lanes keep what they
held, including this sample's finite pushes.

The interpreter (`Component::step`) and the body `writeBody` prints for
Script Player perform the same operations in the same order: one
instruction at a time, constants inline, the same `isFinite` test, then
the same settling. Both call the platform's `std::` math (Script Player's
runtime wraps the same functions), and the project builds with
`-ffp-contract=off`. What the tests measure is listed under
[Offline and live agreement](#offline-and-live-agreement). As elsewhere in
music code, results across operating systems are as close as their math
libraries.

## Errors

Every parse error from `parseComponent` has code `music.component`, a
one-sentence message, a non-empty hint and `loc` with line and column
(1-based, bytes) counted from the start of the component text. CRLF, LF
and lone CR each end one line. Writer errors (`writeBody`) use the same
code with path `/names`. In music code the binding moves `loc` into the
program; see [Where errors point](#where-errors-point).

## Canonical text

`Component::canonical` is the checked text rewritten: comments and spacing
normalised, four-space indentation, one statement per line, the musician's
names kept, `+x` dropped, parentheses only where precedence or the
left-to-right grouping of the original requires them (`a - (b - c)`,
`-(-x)`), and every number printed as the shortest decimal that reads back
as the same double, always with a `.` or exponent (`1` becomes `1.0`,
`0.001` stays, `1e300` becomes `1e+300`). Parsing the canonical text gives
an identical component: same canonical text, instructions and registers.
Two components are equal (`operator==`) exactly when their canonical texts
are. So two texts that differ only in comments or spacing are one
component, and two texts that differ in any name (the struct, a field, an
input or a local) are two components even when their instructions are
identical.

Canonical text can be longer and nest deeper than what the musician wrote
(`y=1;` becomes an indented `y = 1.0;` line; `- - x` becomes `-(-x)`, one
level deeper per pair). So that it always parses back, a component is
refused when its canonical text would pass either limit: "component's
checked text grows past the 4096-byte limit here", at the declaration or
statement that crossed it, or "expression nests too deeply once written
out", at the start of the expression. `luaLiteral()` returns the canonical text as a double-quoted Lua
string with `\\`, `\"` and `\n` escapes (any other control byte as a
three-digit decimal escape) for writing it back into a score.

## In music code

`component(text)` checks `text` and returns a Lua function. Calling that
function with one signal or number per `process()` input, in order, adds
one component node to the voice; a number becomes a constant signal, as
for any operation. `component` takes exactly one string, so
`local f = component [[...]]` and `component(text)` with computed text both
work.

- A wrong number of inputs, or an input that is neither a signal nor a
  number, fails with `music.arguments`. For a count, the message is
  `<Name> takes <n> input(s), like its process()` and the hint lists the
  input names (`pass one signal or number for each of in hz`).
- A non-string argument, or no argument, fails with `music.arguments`.

### Over buffers

When any operand is a [buffer](music-buffers.md), the same function runs
the processor over data instead of adding a node, and returns a new real
buffer: `soft(x, 800)` or `soft(x, hz)`. It never touches a voice.

- Every other operand is a real buffer or a number. Numbers repeat for
  every frame. Buffers must have equal length and equal sample rate. The
  result has that length and rate.
- Each call starts every field from its declared value, then calls
  `Component::step` once per frame, in order, with `rate` set to the
  buffers' rate (not the project's). The output equals stepping the parsed
  component by hand from `reset()`, bit for bit, including the dropout
  rule. A buffer of length 0 gives an empty buffer.
- The call is charged `(instructionCount() + fields.size() +
  inputs.size() + 1) × frames` buffer work, plus the fixed charge of every
  buffer operation, and 8 bytes per frame of live buffer memory, before
  any frame runs (`admitBuffer` in `buffer.h`). The run checks
  cancellation every 16384 frames and stops with `job.cancelled`.
- Errors are `music.buffer`, with a hint: `<Name> needs buffers of the
  same length`, `<Name> needs buffers with the same sample rate`, `<Name>
  over buffers takes buffers and numbers, not a signal`, or the buffer
  module's message for complex bins. A wrong operand count is
  `music.arguments` as above, with the hint `pass one buffer or number for
  each of ...` when a buffer was among the operands. Running out of memory
  is `music.memory`.
- With no buffer operand the call builds a signal exactly as before, and
  a buffer among signal operands is refused as data, not a signal.

### Program limits

| Limit | Value |
|---|---|
| Distinct components | 16 per program (`kMaxComponents` in `plan.h`), counted by canonical text |
| Component text checked | 262144 bytes (64 × `kMaxSource`, 256 KiB) per program |

A program keeps each component text it has checked, byte for byte. The
same bytes declared again, for example inside a loop, return the same
component without parsing or charging again. Each new text is charged its
full length before it is parsed, whether or not it turns out to equal an
earlier component: comments or spacing that differ make a new text to
check. Past the byte budget the declaration fails with `music.limit`,
"components ask to check more than 256 KiB of text", hint "declare each
component once, outside loops". A seventeenth distinct component fails
with `music.limit`, "use at most 16 distinct components". Texts with equal
canonical text share one entry in `Plan::components`, which keeps
components in order of first declaration.

### Where errors point

Every error from a declaration has path `/source`. The binding takes the
line Lua reports for the `component` call, which is the line where the
call's arguments end.

- When the text is written in the program as a literal spanning that
  line (or ending just before it), the parser's line is counted from the
  literal's first line. On the literal's first line the column is counted
  from the start of the program line; on later lines it is the parser's
  column. In the test program `local f = component [[struct Bad :
  Processor { int y = 0; }; ]]`, the error is at line 1, column 48.
- When the text is computed, so it does not appear in the program, `loc`
  is the call's line, column 1, and the message ends with `(component text
  line L, column C)`.
- `music.limit` errors from a declaration point at the call's line,
  column 1.

### Each note, each side

Every note, scheduled or struck on a key, starts every component node
from the declared field values, so overlapping notes keep separate state
and a repeated strike sounds the same.

A stereo operand splits the call into a left and a right node, as for
every operation. Each side has its own state and is charged its own work;
the trace shows the pair as one stereo stage. Within one voice, two calls
of the same component on identical operands become one shared node with
one state, as two oscillators with the same inputs do: they would evolve
identically from note start.

### Cost

A component node is charged one node plus `componentWork()`, a quarter node
for each instruction and state field, rounded up:
`(instructionCount() + fields.size() + 3) / 4`. The node's `y` carries that
extra work. The largest possible component (128 instructions, 16 fields)
costs 37 nodes per frame per side. The charge counts toward the voice's
work like any other node's.

### Trace

`music.trace` shows a component node as a stage with `op` `component` and
the struct name as its label. Its inputs are named after the `process()`
parameters, in order. It may carry sound, like an oscillator, so it can be
heard with `tap`; it offers no alternatives and no bypass. Only component
stages carry `component` (`TraceComponent` in
`libs/music/include/supple/music/trace.h`):

| Field | Value |
|---|---|
| `name` | struct name |
| `inputs` | `process()` parameter names |
| `states` | number of fields |
| `instructions` | `instructionCount()` |
| `cost` | the node's charge per side, `1 + componentWork()` |
| `source` | canonical text |

The JSON form is described in
[Read a component](music-code.md#read-a-component).

### Live instrument

`music::instrument` writes each component node `i` of the voice into the
Script Player script with `writeBody`, using only generated names:

- inputs are the operand values `n<operand>`;
- each field `k` is a voice state member `c<i>_<k>`, declared with its
  initial value and set back to it in `startVoice`, so every strike starts
  from the declared state;
- temporaries use the prefix `u<i>_` and the output is `u<i>_out`.

Since no name from the component reaches the script, components that
differ only in names write the same script. The instrument's identity
therefore adds a digest of the components themselves: for each component
node in the voice's node order (reachable nodes only, after sharing, each
operand before its users), the canonical text's byte length, `:` and the
text are concatenated, and the script's ID input gains the line
`// Components <sha256 of that>`. The instrument ID is the first 32 hex
digits of the SHA-256 of the whole ID input, as for every generated
instrument. Consequences, each covered by a test:

- comments, spacing and unused components keep the same ID, CLAP plug-in
  and installed definition;
- a renamed struct or input, or any changed number, makes another ID and
  installs beside the first; `music.check` with `include_source` returns
  each player's own names;
- a voice that runs no component keeps the ID and script it had before
  components existed, even when the program declares components.

### Portable voice

`music::voiceSource` (an instrument file, `music.check` with
`include_source`, and a collected song) declares each component the voice
runs once, in order of first use and before any signal:

```lua
local processor = component "struct OnePole : Processor {\n..."
```

The value is `luaLiteral()` of the canonical text, and later components are
named `processor2`, `processor3` and so on. Calls are written as
`processor(a, b)`. Components the voice does not run, Lua comments and
comments inside the component are not written. Compiling the portable
voice gives the same instrument ID and script, and writing it again gives
the same text. This includes a canonical definition of exactly 4096 bytes.
Lua charges the string header and terminating byte against the total heap
budget separately from the 4096-byte content limit.

### Offline and live agreement

Per step, the tests check:

- `Component::step` equals a hand-written C++ one-pole exactly, sample for
  sample, state included (`libs/music/tests/test_component.cpp`);
- the one-pole component rendered offline stays within 1e-6 of the built-in
  `lowpass` (`libs/music/tests/test_component_voice.cpp`);
- a component run over buffers equals `Component::step` from `reset()` at
  the buffers' rate exactly, and a running sum equals `cumsum`
  (`libs/music/tests/test_component_voice.cpp`).

Over whole voices, `host/engine/tests/test_music_component.cpp` compares the
offline score with the generated instrument played by Script Player:

- the score and the keys agree within 1e-4 at 44.1, 48 and 96 kHz, with
  velocity and a knob reaching the component;
- Script Player run in the engine's callback equals its offline mix
  exactly;
- three rotated fields are heard in turn in both, so every new value is
  read before any field is stored.

These comparisons stay clear of a voice's end tapers, which belong to the
voice, not to the component. In particular `oneshot` fades over its last
2 ms (96 frames at 48 kHz) one frame apart: at frame `j` of a strike of
length `L`, the keys scale by `(L - j) / 96` and the score by
`(L - j - 1) / 96`. The score is silent on the last frame, where the keys
still hold 1/96 of the signal; both are silent one frame later. With each
gain undone the two agree within 1e-4 up to the last frame. The test pins this
difference rather than hiding it.

## C++ interface

```cpp
namespace supple::music::detail {
inline constexpr const char* kComponentCode = "music.component";

struct Component {
    static constexpr std::size_t kMaxSource = 4096;
    static constexpr int kMaxInputs = 4, kMaxState = 16, kMaxInstructions = 128, kMaxDepth = 32;
    static constexpr std::size_t kMaxName = 63;
    static constexpr double kTiny = 1e-30;
    // Registers: inputs 0..3, state 4..19, rate 20, instruction i writes 21 + i.
    static constexpr int kInputBase, kStateBase, kRate, kTempBase, kRegisters;

    static constexpr int kMaxDelays = 8;
    static constexpr double kMaxDelaySeconds = 0.25;
    static constexpr double kMaxFeedback = 0.999;

    enum class Fn : std::uint8_t { Const, Add, Sub, Mul, Div, Neg, Sin, ..., Mtof, Ftom, Delay };
    // Delay: a = input register, b = seconds register, c = lane, value = maxSeconds,
    // feedback = feedback register or -1 for the three-argument form.
    struct Instruction { Fn fn; std::uint8_t a, b, c; double value; int feedback = -1; };

    std::string name;                 // struct name
    std::vector<std::string> inputs;  // process() parameters
    std::vector<std::string> fields;  // state field names
    std::vector<double> init;         // initial value per field
    std::string canonical;
    std::vector<Instruction> code;    // verified, straight-line
    std::vector<std::uint8_t> next;   // register with each field's new value
    std::uint8_t result;              // register returned
    std::vector<double> delays;       // maxSeconds per lane, in order of occurrence

    bool operator==(const Component&) const;  // canonical text equality
    std::size_t instructionCount() const;
    void reset(std::span<double> state) const noexcept;
    struct DelayLanes {
        void* context = nullptr;
        double (*read)(void* context, std::size_t lane, double samples) noexcept = nullptr;
        void (*push)(void* context, std::size_t lane, double value) noexcept = nullptr;
        std::size_t base = 0;
    };
    double step(std::span<double> state, std::span<const double> in, double rate,
                const DelayLanes* lanes = nullptr) const noexcept;

    struct Names {
        std::vector<std::string> inputs;  // one expression per input
        std::vector<std::string> state;   // one lvalue per field: ident(.ident)*
        std::string rate = "rate";        // expression
        std::string prefix;               // identifier for generated temporaries
        std::string output;               // identifier the body declares
        std::string delays;               // delay memory: ident(.ident)*, needed with delays
        std::string voice = "v";          // first argument of read and push: ident(.ident)*
        std::size_t delayBase = 0;        // lane of this use's first delay
    };
    Result<std::string> writeBody(const Names&, std::string_view indent = "") const;
    std::string luaLiteral() const;
};

Result<Component> parseComponent(std::string_view source);
}
```

- `step` allocates nothing (a fixed register array on the stack) and is
  `noexcept`. At each delay call it calls `lanes->read(context, base + k,
  samples)` and then `lanes->push(context, base + k, x)`, with `k` the
  call's lane and the bounded `samples` and finite `x` (with feedback
  when the call has it) of
  [Meaning of one sample](#meaning-of-one-sample). Both are plain function
  pointers with a context so the caller can reach its memory without
  allocating; they must not allocate, block or throw either. A component
  without delays never calls them. `state` holds `fields.size()` values and `in` holds
  `inputs.size()` values; extra entries are ignored, missing ones read as 0.
- `writeBody` returns one statement per line, each prefixed with `indent`
  (spaces and tabs only). It declares `<prefix>in<k>` for each input,
  `<prefix>rate`, `<prefix><i>` for each non-constant instruction,
  `const bool <prefix>ok`, `const double <output>` and `<prefix>s<k>` with
  each field's new value (or its initial value when not ok), then stores
  and settles each state lvalue. Every new value is read before any field
  is stored, because one field's new value may be another's value from
  before the sample (`const double t = a; a = b; b = t;`). Constants appear inline as literals. No text
  from the component appears in the body: only the caller's names, the
  generated temporaries, Script Player function names and numbers printed
  from parsed doubles. Inputs and `rate` must be generated expressions:
  identifiers, numbers, spaces, `. , + - * /` and matched `()` and `[]`, no
  comments, at most 512 bytes. State lvalues are dotted identifiers;
  `prefix` and `output` are identifiers. Anything else is refused.
- For delay lane `k`, at the call's place among the instructions, the body
  writes

  ```cpp
  const double <prefix>d<k> = max(min(<seconds> * <prefix>rate, <maxSeconds> * <prefix>rate), 0.0);
  const double <prefix><i> = <delays>.read(<voice>, <lane>, isFinite(<prefix>d<k>) ? <prefix>d<k> : 0.0);
  <delays>.push(<voice>, <lane>, isFinite(<in>) ? <in> : 0.0);
  ```

  and with a fourth argument, between the read and the push,

  ```cpp
  const double <prefix>w<k> = <in> + clamp(<feedback>, -0.999, 0.999) * <prefix><i>;
  <delays>.push(<voice>, <lane>, isFinite(<prefix>w<k>) ? <prefix>w<k> : 0.0);
  ```

  where `<lane>` is `delayBase + k` printed as a decimal number, the same
  arithmetic and order as `step`. A component with delays is refused
  unless `delays` names the memory (a dotted identifier, as is `voice`)
  and `delayBase` is at most 2^30. A component without delays ignores the
  delay names and writes exactly the body it wrote before delays existed.

The caller chooses a `prefix` unique per use so several components (or
several uses of one) do not collide, and keeps each use's state in its own
lvalues, reset with the field initial values at note start. Likewise it
gives each use its own `delayBase`, so its lanes `delayBase ..
delayBase + delays.size() - 1` belong to no other use, and sizes each lane
for `delays[k] * rate` samples back.

### Delay integration status

The component core above checks, runs and writes `delay`. Its callers do
not yet supply delay memory: the offline renderer, components over
buffers and the live instrument call `step` and `writeBody` without lanes
or delay names. Until they do, a component with `delay` renders silence
offline and over buffers, and the live instrument cannot write it. The
plan cost (`componentWork()`) charges a delay call as one instruction.
